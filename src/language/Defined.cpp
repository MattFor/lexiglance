#include "Defined.h"

#include "Variants.h"

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Utf8.h>
#include <lexiglance/dictionary/WordRules.h>
#include <lexiglance/language/Alphabetic.h>
#include <lexiglance/language/Case.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace lexiglance::lang
{

	namespace
	{

		// Rules for the text as written (bits 24-31 are the deinflector's), unless they name the class they follow.
		constexpr std::uint32_t surface = 1U << 31U;

		// Every lookup spells its text once for each of them, going through all of them each time.
		constexpr std::size_t max_spellings = 32;

		// "0400-04FF" or "3005", in hexadecimal.
		std::optional<std::pair<char32_t, char32_t>> codeRange( std::string_view text )
		{
			const auto number = []( std::string_view digits ) -> std::optional<char32_t> {
				std::uint32_t value      = 0;
				const auto [end, failed] = std::from_chars( digits.data(), digits.data() + digits.size(), value, 16 );
				if ( digits.empty() || failed != std::errc{} || end != digits.data() + digits.size() || value > 0x10FFFF )
				{
					return std::nullopt;
				}
				return static_cast<char32_t>( value );
			};
			const auto dash  = text.find( '-' );
			const auto first = number( text.substr( 0, dash ) );
			const auto last  = dash == std::string_view::npos ? first : number( text.substr( dash + 1 ) );
			if ( !first || !last || *last < *first )
			{
				return std::nullopt;
			}
			return std::pair{ *first, *last };
		}

		// Names a file or a repository below a fixed address and folder, such as "PP-OCRv5/rec/x.onnx": parts of plain
		// letters, digits, '.', '_' and '-', none of which starts with a dot, or ends with one, which Windows drops. So no
		// "..", no absolute path, no scheme.
		bool plainPath( std::string_view path )
		{
			return !path.empty() && std::ranges::all_of( path | std::views::split( '/' ), []( const auto& piece ) {
				const std::string_view part( piece );
				return !part.empty() && !part.starts_with( '.' ) && !part.ends_with( '.' ) && part.find_first_not_of( "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-" ) == std::string_view::npos;
			} );
		}

		// Letters typed for one that the keyboard lacks (ae for ä), in lower case.
		struct Spelling
		{
			std::u32string letters;
			char32_t       letter = 0;
		};

		// `units` with each of `spellings` but `skipped` as its letter (Aerzte: Ärzte).
		Units respelled( const Units& units, std::span<const Spelling> spellings, std::size_t skipped )
		{
			Units out;
			for ( std::size_t i = 0; i < units.size(); )
			{
				const auto it = std::ranges::find_if( spellings, [&]( const Spelling& spelling ) {
					const auto& letters = spelling.letters;
					return &spelling != spellings.data() + skipped && i + letters.size() <= units.size() && std::ranges::equal( letters, std::span( units ).subspan( i, letters.size() ), {}, {}, []( const auto& unit ) { return lowercase( unit.first ); } );
				} );
				if ( it == spellings.end() )
				{
					out.push_back( units[i++] );
					continue;
				}
				const std::size_t end = i + it->letters.size();
				out.emplace_back( isUppercase( units[i].first ) ? uppercase( it->letter ) : it->letter, units[end - 1].second );
				i = end;
			}
			return out;
		}

		// A language defined by its file: its script, spellings, samples, models and suffix rules.
		class DefinedLanguage final : public AlphabeticLanguage
		{
		public:
			static Result<std::unique_ptr<Language>> define( const json::Value& root );

			[[nodiscard]] std::string_view code() const noexcept override
			{
				return code_;
			}

			[[nodiscard]] std::string_view name() const noexcept override
			{
				return name_;
			}

			[[nodiscard]] bool isScriptCharacter( char32_t c ) const noexcept override
			{
				return std::ranges::any_of( script_, [c]( const auto& range ) { return c >= range.first && c <= range.second; } );
			}

			[[nodiscard]] bool isLookupCharacter( char32_t c ) const noexcept override
			{
				return isScriptCharacter( c ) || isStressMark( c ) || word_characters_.contains( c );
			}

			[[nodiscard]] bool separatesWords() const noexcept override
			{
				return spaces_;
			}

			[[nodiscard]] std::span<const Fold> folds() const noexcept override
			{
				return folds_;
			}

			void variants( std::u32string_view source, std::vector<TextVariant>& out ) const override;

			[[nodiscard]] std::string_view sampleText() const noexcept override
			{
				return sample_text_;
			}

			[[nodiscard]] std::span<const std::string_view> sampleWords() const noexcept override
			{
				return sample_words_;
			}

			[[nodiscard]] std::string_view exampleSentence() const noexcept override
			{
				return example_sentence_.empty() ? std::string_view( sample_text_ ) : std::string_view( example_sentence_ );
			}

			[[nodiscard]] std::string_view commonsPrefix() const noexcept override
			{
				return commons_prefix_;
			}

			[[nodiscard]] OcrModels ocrModels() const noexcept override
			{
				return { .paddle = paddle_, .replaces = paddle_replaces_, .tesseract = tesseract_, .tesseract_vertical = tesseract_vertical_ };
			}

		private:
			std::string                                code_;
			std::string                                name_;
			std::vector<std::pair<char32_t, char32_t>> script_;
			std::u32string                             word_characters_;
			bool                                       spaces_ = true;
			std::vector<Fold>                          folds_;
			std::vector<Spelling>                      spellings_;
			std::string                                sample_text_;
			std::string                                example_sentence_;
			std::vector<std::string>                   sample_storage_;
			std::vector<std::string_view>              sample_words_;
			std::string                                commons_prefix_;
			std::string                                paddle_;
			std::string                                paddle_replaces_;
			std::string                                tesseract_;
			std::string                                tesseract_vertical_;
		};

		Result<std::unique_ptr<Language>> DefinedLanguage::define( const json::Value& root )
		{
			auto language   = std::make_unique<DefinedLanguage>();
			language->code_ = root["code"].asString();
			if ( language->code_.empty() )
			{
				return fail( R"(a language file needs a "code")" );
			}
			const std::string& code = language->code_;
			language->name_         = root["name"].asString( code );

			for ( const json::Value& item : root["script"].items() )
			{
				const auto range = codeRange( item.asString() );
				if ( !range )
				{
					return fail( R"({}: "{}" is not a range of code points such as "0400-04FF")", code, item.asString() );
				}
				language->script_.push_back( *range );
			}
			if ( language->script_.empty() )
			{
				return fail( R"({}: a language file needs its "script")", code );
			}

			language->word_characters_ = utf8::toUtf32( root["word_characters"].asString() );
			// Scripts written without spaces between words: Chinese characters, kana, Thai, Lao, Tibetan, Myanmar, Khmer.
			constexpr std::array<std::pair<char32_t, char32_t>, 9> unspaced{
				{ { 0x0E00, 0x0EFF }, { 0x0F00, 0x0FFF }, { 0x1000, 0x109F }, { 0x1780, 0x17FF }, { 0x3040, 0x30FF }, { 0x3400, 0x4DBF }, { 0x4E00, 0x9FFF }, { 0xF900, 0xFAFF }, { 0x20000, 0x3FFFF } }
			};
			const bool written_unspaced = std::ranges::any_of( language->script_, [&]( const auto& range ) {
				return std::ranges::any_of( unspaced, [&]( const auto& other ) { return range.first <= other.second && other.first <= range.second; } );
			} );

			language->spaces_ = root["spaces"].asBool( !written_unspaced );
			for ( const json::Member& fold : root["folds"].members() )
			{
				const auto from = utf8::toUtf32( fold.key );
				const auto to   = utf8::toUtf32( fold.value.asString() );
				if ( from.size() != 1 || to.size() > 1 )
				{
					return fail( R"({}: a fold turns one letter into one letter (or none), not "{}" into "{}")", code, fold.key, fold.value.asString() );
				}
				language->folds_.emplace_back( from.front(), to.empty() ? 0 : to.front() );
			}
			for ( const json::Member& spelling : root["spellings"].members() )
			{
				auto       letters = utf8::toUtf32( spelling.key );
				const auto letter  = utf8::toUtf32( spelling.value.asString() );
				if ( letters.size() < 2 || letter.size() != 1 )
				{
					return fail( R"({}: a spelling turns several letters into one, not "{}" into "{}")", code, spelling.key, spelling.value.asString() );
				}
				language->spellings_.push_back( { .letters = std::move( letters ), .letter = letter.front() } );
			}
			if ( language->spellings_.size() > max_spellings )
			{
				return fail( R"({}: it has {} "spellings", and {} at most are allowed)", code, language->spellings_.size(), max_spellings );
			}

			for ( const json::Value& word : root["sample_words"].items() )
			{
				language->sample_storage_.emplace_back( word.asString() );
			}
			for ( const std::string& word : language->sample_storage_ )
			{
				language->sample_words_.emplace_back( word );
			}
			language->sample_text_ = root["sample_text"].asString();
			if ( language->sample_text_.empty() )
			{
				for ( const std::string& word : language->sample_storage_ )
				{
					language->sample_text_.append( language->sample_text_.empty() ? "" : " " ).append( word );
				}
			}
			language->example_sentence_   = root["example_sentence"].asString();
			language->commons_prefix_     = root["commons_prefix"].asString();
			language->paddle_             = root["ocr"]["paddle"].asString();
			language->paddle_replaces_    = root["ocr"]["replaces"].asString();
			language->tesseract_          = root["ocr"]["tesseract"].asString();
			language->tesseract_vertical_ = root["ocr"]["tesseract_vertical"].asString();
			// Each becomes part of a download's address and of the name it is saved under.
			for ( const std::string_view model : { language->paddle_, language->paddle_replaces_, language->tesseract_, language->tesseract_vertical_ } )
			{
				if ( !model.empty() && !plainPath( model ) )
				{
					return fail( R"({}: "{}" is not the name of an OCR model)", code, model );
				}
			}

			// Suffix rules: an ending and the one of the dictionary form, with the word classes the result must have.
			std::unordered_map<std::string, std::uint16_t> forms;
			for ( const json::Value& rule : root["rules"].items() )
			{
				const auto inflected  = rule["inflected"].asString();
				const auto word_class = rule["class"].asString();
				const auto after      = rule["after"].asString();
				const auto classes    = word_class.empty() ? dict::rule::dictionary_mask : dict::rule::parse( word_class );
				const auto previous   = after.empty() ? 0U : dict::rule::parse( after );
				if ( inflected.empty() || classes == 0 || ( !after.empty() && previous == 0 ) )
				{
					return fail( R"({}: the rule for "{}" needs an ending and known word classes (n, v, adj, ...))", code, inflected );
				}
				const std::string form( rule["form"].asString( "inflected form" ) );
				auto [it, added] = forms.try_emplace( form, std::uint16_t{ 0 } );
				if ( added )
				{
					it->second = language->deinflector_.addTransform( form, form );
				}
				language->deinflector_.addRule( inflected, rule["dictionary"].asString(), surface | previous, classes, it->second );
			}
			language->deinflector_.setMinimumStem( static_cast<std::size_t>( std::max<std::int64_t>( 0, root["minimum_stem"].asInt( 0 ) ) ) );
			language->deinflector_.finalize();
			language->recommend( recommendationsOf( root ) );
			language->setTranslationModel( translationModelOf( root ) );
			language->setDistinctiveLetters( distinctiveLettersOf( root ) );
			language->setDistinctiveWords( distinctiveWordsOf( root ) );
			language->setOffUntilChosen( root["off_until_chosen"].asBool( false ) );
			return language;
		}

		void DefinedLanguage::variants( std::u32string_view source, std::vector<TextVariant>& out ) const
		{
			AlphabeticLanguage::variants( source, out );
			// With every pair as its letter (gruessen: grüßen), then with all but one (muessen: müssen).
			for ( std::size_t i = 0, written = spellings_.empty() ? 0 : out.size(); i < written; ++i )
			{
				const Units units = toUnits( out[i] );
				for ( std::size_t skipped = spellings_.size() + 1; skipped-- > 0; )
				{
					addVariant( out, respelled( units, spellings_, skipped ), true );
				}
			}
		}

	} // namespace

	Result<std::unique_ptr<Language>> defineLanguage( const json::Value& root )
	{
		return DefinedLanguage::define( root );
	}

	std::u32string distinctiveLettersOf( const json::Value& root )
	{
		return utf8::toUtf32( root["distinctive_letters"].asString() );
	}

	std::u32string distinctiveWordsOf( const json::Value& root )
	{
		std::u32string words( 1, U' ' );
		for ( const char32_t c : utf8::codepoints( root["distinctive_words"].asString() ) )
		{
			if ( c != U' ' || words.back() != U' ' )
			{
				words.push_back( c );
			}
		}
		if ( words.back() != U' ' )
		{
			words.push_back( U' ' );
		}
		return words.size() > 1 ? words : std::u32string();
	}

	namespace
	{

		// A repository is "owner/name" and a revision a commit: nothing that could leave the models' directory, which a
		// model's directory is deleted from.
		bool safe( std::string_view repository, std::string_view revision )
		{
			return plainPath( repository ) && plainPath( revision ) && !revision.contains( '/' );
		}

		// The folders of the language models, beside those of the languages' own (translate/Local.h).
		bool reserved( std::string_view directory )
		{
			const auto same = [directory]( std::string_view folder ) {
				return std::ranges::equal( directory, folder, {}, []( char c ) { return c >= 'A' && c <= 'Z' ? static_cast<char>( c - 'A' + 'a' ) : c; } );
			};
			return same( "llm" ) || same( "llama.cpp" );
		}

		TranslationModel modelOf( const json::Value& model )
		{
			TranslationModel out;
			out.repository = std::string( model["model"].asString() );
			out.revision   = std::string( model["revision"].asString( "main" ) );
			out.bytes      = static_cast<std::uint64_t>( std::max<std::int64_t>( 0, model["size"].asInt( 0 ) ) );
			out.full_bytes = static_cast<std::uint64_t>( std::max<std::int64_t>( 0, model["full_size"].asInt( 0 ) ) );
			if ( !safe( out.repository, out.revision ) || reserved( out.directory() ) )
			{
				return {};
			}
			const json::Value& vocabulary = model["vocabulary"];
			out.vocabulary_repository     = std::string( vocabulary["model"].asString() );
			out.vocabulary_revision       = std::string( vocabulary["revision"].asString( "main" ) );
			if ( !safe( out.vocabulary_repository, out.vocabulary_revision ) )
			{
				out.vocabulary_repository.clear();
				out.vocabulary_revision.clear();
			}
			for ( const auto& [file, sum] : model["sha256"].members() )
			{
				out.sha256.emplace( file, sum.asString() );
			}
			out.credit   = std::string( model["credit"].asString( "OPUS-MT, by Helsinki-NLP at the University of Helsinki (CC BY 4.0)" ) );
			out.homepage = std::string( model["homepage"].asString( "https://github.com/Helsinki-NLP/Opus-MT" ) );
			for ( const json::Value& older : model["replaces"].items() )
			{
				// One in the same directory would be the model itself.
				if ( auto replaced = modelOf( older ); !replaced.empty() && replaced.directory() != out.directory() )
				{
					out.replaces.push_back( std::move( replaced ) );
				}
			}
			return out;
		}

	} // namespace

	TranslationModel translationModelOf( const json::Value& root )
	{
		return modelOf( root["translation"] );
	}

	std::vector<Recommendation> recommendationsOf( const json::Value& root )
	{
		std::vector<Recommendation> out;
		for ( const json::Value& item : root["dictionaries"].items() )
		{
			out.push_back(
					{
							.name         = std::string( item["name"].asString() ),
							.category     = std::string( item["category"].asString() ),
							.title        = std::string( item["title"].asString() ),
							.title_prefix = std::string( item["title_prefix"].asString() ),
							.description  = std::string( item["description"].asString() ),
							.homepage     = std::string( item["homepage"].asString() ),
							.download     = std::string( item["download"].asString() ),
					}
			);
		}
		return out;
	}

} // namespace lexiglance::lang
