#include <lexiglance/language/Language.h>

#include "Defined.h"
#include "Latin.h"
#include "Variants.h"
#include "ja/Japanese.h"
#include "ru/Russian.h"

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Log.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Utf8.h>
#include <lexiglance/dictionary/SearchKey.h>
#include <lexiglance/language/BuiltinLanguages.h>
#include <lexiglance/language/Case.h>
#include <lexiglance/language/Deinflector.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <format>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <ranges>
#include <sstream>
#include <tuple>
#include <utility>

namespace lexiglance::lang
{

	namespace
	{

		struct Entry
		{
			std::shared_ptr<Language> language;
			// The file it comes from, to tell whether it changed.
			std::string text;
		};

		struct Registry
		{
			std::vector<Entry> entries;
			// How many come as code (Japanese and Russian): their files only add dictionaries.
			std::size_t coded = 0;
			// How many come with Lexiglance, those included; a file of the user's keeps the place of the one it replaces.
			std::size_t                  builtin = 0;
			std::vector<const Language*> all;
			std::vector<OwnLanguage>     own;

			[[nodiscard]] auto find( std::string_view code )
			{
				return std::ranges::find_if( entries, [&]( const Entry& entry ) { return entry.language->code() == code; } );
			}
		};

		// A language file: the definition of a language, or the dictionaries of one that comes as code. A file for a
		// language already there replaces it, so the user's files can change the built-in ones.
		Result<> addFile( Registry& registry, const json::Value& root, std::string text )
		{
			const auto it = registry.find( root["code"].asString() );
			if ( it != registry.entries.end() && std::cmp_less( it - registry.entries.begin(), registry.coded ) )
			{
				it->language->recommend( recommendationsOf( root ) );
				it->language->setTranslationModel( translationModelOf( root ) );
				it->language->setDistinctiveLetters( distinctiveLettersOf( root ) );
				it->language->setDistinctiveWords( distinctiveWordsOf( root ) );
				it->text = std::move( text );
				return {};
			}
			auto defined = defineLanguage( root );
			if ( !defined )
			{
				return std::unexpected( defined.error() );
			}
			Entry entry{ .language = std::move( *defined ), .text = std::move( text ) };
			if ( it != registry.entries.end() )
			{
				*it = std::move( entry );
			}
			else
			{
				registry.entries.push_back( std::move( entry ) );
			}
			return {};
		}

		// A file of the user's: used, or kept with what is wrong with it.
		void addOwnFile( Registry& registry, const std::filesystem::path& file )
		{
			OwnLanguage own{ .file = file };
			// A language file is a few KB; one of megabytes is something else.
			std::error_code ec;
			std::string     text;
			if ( std::filesystem::file_size( file, ec ) <= max_language_file )
			{
				const std::ifstream in( file, std::ios::binary );
				std::ostringstream  read;
				read << in.rdbuf();
				text = read.str();
			}
			else
			{
				own.problem = ec ? std::format( "it cannot be read ({})", ec.message() ) : std::string( "it is too large for a language file" );
			}
			if ( own.problem.empty() )
			{
				if ( const auto document = json::Document::parse( text ) )
				{
					const json::Value& root = document->root();
					own.code                = root["code"].asString();
					own.name                = root["name"].asString( own.code );
					own.author              = root["author"].asString();
					own.version             = root["version"].asString();
					own.homepage            = root["homepage"].asString();
					if ( const auto added = addFile( registry, root, std::move( text ) ); added )
					{
						// Adding it was choosing it.
						registry.find( own.code )->language->setOffUntilChosen( false );
					}
					else
					{
						own.problem = added.error().message;
					}
				}
				else
				{
					own.problem = document.error().message;
				}
			}
			// Of two files for one language the later is used.
			for ( OwnLanguage& earlier : registry.own )
			{
				if ( own.problem.empty() && earlier.problem.empty() && earlier.code == own.code )
				{
					earlier.problem = std::format( "{} is for the same language and is used instead", file.filename().string() );
				}
			}
			registry.own.push_back( std::move( own ) );
		}

		std::unique_ptr<Registry> load()
		{
			auto registry = std::make_unique<Registry>();
			registry->entries.push_back( { .language = std::make_shared<ja::Japanese>(), .text = {} } );
			registry->entries.push_back( { .language = std::make_shared<ru::Russian>(), .text = {} } );
			registry->coded = registry->entries.size();
			for ( const std::string_view text : builtin_languages )
			{
				const auto document = json::Document::parse( std::string( text ) );
				if ( const auto added = document ? addFile( *registry, document->root(), std::string( text ) ) : std::unexpected( document.error() ); !added )
				{
					log::warn( "built-in language file: {}", added.error().message );
				}
			}
			registry->builtin = registry->entries.size();

			std::vector<std::filesystem::path> files;
			std::error_code                    ec;
			for ( const auto& entry : std::filesystem::directory_iterator( languagesDirectory(), ec ) )
			{
				if ( entry.path().extension() == ".json" )
				{
					files.push_back( entry.path() );
				}
			}
			std::ranges::sort( files );
			for ( const auto& file : files )
			{
				addOwnFile( *registry, file );
			}
			return registry;
		}

		// The languages as last read; every earlier reading stays until the program ends, as pointers into them are held
		// all over it.
		constinit std::atomic<const Registry*> current = nullptr;

		const Registry& registry()
		{
			if ( const Registry* read = current.load( std::memory_order_acquire ) )
			{
				return *read;
			}
			reload();
			return *current.load( std::memory_order_acquire );
		}

	} // namespace

	bool reload()
	{
		static std::mutex                                   mutex;
		static std::vector<std::unique_ptr<const Registry>> kept;

		const std::scoped_lock lock( mutex );
		auto                   read = load();
		const Registry*        last = current.load( std::memory_order_acquire );
		const Registry         none;
		const Registry&        before = last != nullptr ? *last : none;
		for ( Entry& entry : read->entries )
		{
			if ( const auto same = std::ranges::find_if( before.entries, [&]( const Entry& was ) { return was.language->code() == entry.language->code() && was.text == entry.text; } ); same != before.entries.end() )
			{
				entry.language = same->language;
			}
			read->all.push_back( entry.language.get() );
		}
		if ( last != nullptr && read->all == last->all && read->own == last->own )
		{
			return false;
		}
		// Each mistake once, not at every reading.
		for ( const OwnLanguage& own : read->own )
		{
			if ( !own.problem.empty() && !std::ranges::contains( before.own, own ) )
			{
				log::warn( "language file {}: {}", own.file.string(), own.problem );
			}
		}
		kept.push_back( std::move( read ) );
		current.store( kept.back().get(), std::memory_order_release );
		return true;
	}

	std::span<const Language* const> languages()
	{
		return registry().all;
	}

	std::span<const OwnLanguage> ownLanguages()
	{
		return registry().own;
	}

	bool builtIn( std::string_view code )
	{
		return std::ranges::contains( registry().entries | std::views::take( registry().builtin ), code, []( const Entry& entry ) { return entry.language->code(); } );
	}

	bool writtenInCode( std::string_view code )
	{
		return std::ranges::contains( registry().entries | std::views::take( registry().coded ), code, []( const Entry& entry ) { return entry.language->code(); } );
	}

	std::filesystem::path languagesDirectory()
	{
		return paths::dataDir() / "languages";
	}

	Result<std::unique_ptr<Language>> parseLanguage( std::string_view json )
	{
		auto document = json::Document::parse( std::string( json ) );
		if ( !document )
		{
			return std::unexpected( document.error() );
		}
		return defineLanguage( document->root() );
	}

	const Language* findLanguage( std::string_view code )
	{
		for ( const Language* language : languages() )
		{
			if ( language->code() == code )
			{
				return language;
			}
		}
		return nullptr;
	}

	PaddleSource paddleSource( std::string_view model )
	{
		// Those from outside RapidOCR's release, at the commit they were measured at.
		if ( model == "Kellenok/manga_PP-OCRv6_rec_small.onnx" )
		{
			const std::string repository = "https://huggingface.co/Kellenok/PP-OCRv6_manga/resolve/d65838996a00ef6b1c73ca3a700d7a8c5fbbef8a/";
			return { .url = repository + "rec/manga_rec.onnx", .characters = repository + "ppocrv6_dict.txt" };
		}
		if ( model == "metrika-labs/cyrillic_PP-OCRv6_rec_small.onnx" )
		{
			return { .url = "https://huggingface.co/metrika-labs/PP-OCRv6_small_rec_cyrillic_onnx/resolve/38d4ce346f2308f392bda631ace4046ad977fb67/inference.onnx", .characters = {} };
		}
		return { .url = std::string( "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.9.2/onnx/" ).append( model ), .characters = {} };
	}

	std::vector<std::string> languagesOffUntilChosen()
	{
		std::vector<std::string> codes;
		for ( const Language* language : languages() )
		{
			if ( language->offUntilChosen() )
			{
				codes.emplace_back( language->code() );
			}
		}
		return codes;
	}

	std::vector<const Language*> enabledLanguages( std::span<const std::string> disabled )
	{
		std::vector<const Language*> enabled;
		const auto                   all = languages();
		std::ranges::copy_if( all, std::back_inserter( enabled ), [&]( const Language* language ) { return !std::ranges::contains( disabled, language->code() ); } );
		if ( enabled.empty() )
		{
			std::ranges::copy( all, std::back_inserter( enabled ) );
		}
		return enabled;
	}

	std::vector<const Language*> languagesWithWords( std::vector<const Language*> enabled, std::span<const std::string> codes )
	{
		const auto known = [&]( const Language* language ) { return std::ranges::contains( codes, language->code() ); };
		if ( std::ranges::any_of( enabled, known ) )
		{
			const bool untold = std::ranges::contains( codes, std::string_view() );
			std::erase_if( enabled, [&]( const Language* language ) { return !known( language ) && !( untold && language->latin() ); } );
		}
		return enabled;
	}

	const Language& languageOf( std::string_view text, const Language* preferred, std::span<const Language* const> among )
	{
		if ( among.empty() )
		{
			among = languages();
		}
		if ( !std::ranges::contains( among, preferred ) )
		{
			preferred = nullptr;
		}
		const Language* found = nullptr;
		if ( !text.empty() )
		{
			const char32_t c = utf8::first( text );
			for ( const Language* language : among )
			{
				if ( language->isScriptCharacter( c ) )
				{
					if ( language == preferred )
					{
						return *language;
					}
					found = found != nullptr ? found : language;
				}
			}
		}
		if ( found != nullptr )
		{
			return *found;
		}
		return preferred != nullptr ? *preferred : *among.front();
	}

	bool startsInKnownScript( std::string_view text, std::span<const Language* const> among, std::string_view sentence )
	{
		if ( text.empty() )
		{
			return false;
		}
		const char32_t c = utf8::first( text );
		return std::ranges::any_of( among.empty() ? languages() : among, [&]( const Language* language ) { return language->isScriptCharacter( c ) && !foreignTo( sentence.empty() ? text : sentence, *language ); } );
	}

	void keepSentenceLanguage( std::string_view sentence, std::vector<const Language*>& among )
	{
		if ( std::ranges::count_if( among, &Language::latin ) < 2 )
		{
			return;
		}
		if ( const Language* language = translationLanguage( sentence, nullptr, among ); language != nullptr && language->latin() )
		{
			std::erase_if( among, [language]( const Language* other ) { return other != language && other->latin(); } );
		}
	}

	const Language* translationLanguage( std::string_view text, const Language* preferred, std::span<const Language* const> among )
	{
		if ( among.empty() )
		{
			among = languages();
		}
		std::vector<const Language*> candidates;
		std::ranges::copy_if( among, std::back_inserter( candidates ), []( const Language* language ) { return !language->translationModel().empty(); } );

		// Letters: what is neither a space nor punctuation, digits or symbols of ASCII and general punctuation.
		const auto               letter  = []( char32_t c ) { return ( c >= U'A' && c <= U'Z' ) || ( c >= U'a' && c <= U'z' ) || ( c >= 0xC0 && ( c < 0x2000 || c > 0x2BFF ) && ( c < 0x3000 || c > 0x303F ) && ( c < 0xFF00 || c > 0xFF0F ) ); };
		std::size_t              letters = 0;
		std::vector<std::size_t> written( candidates.size(), 0 );
		std::vector<std::size_t> distinctive( candidates.size(), 0 );
		// A word only one of them has counts like a letter only it has.
		std::u32string word( 1, U' ' );
		const auto     ended = [&] {
			word.push_back( U' ' );
			for ( std::size_t i = 0; word.size() > 2 && i < candidates.size(); ++i )
			{
				distinctive[i] += candidates[i]->distinctiveWords().contains( word ) ? 1 : 0;
			}
			word.assign( 1, U' ' );
		};
		for ( const char32_t c : utf8::codepoints( text ) )
		{
			if ( !letter( c ) )
			{
				ended();
				continue;
			}
			++letters;
			word.push_back( lowercase( c ) );
			for ( std::size_t i = 0; i < candidates.size(); ++i )
			{
				written[i] += candidates[i]->isScriptCharacter( c ) ? 1 : 0;
				distinctive[i] += candidates[i]->distinctiveLetters().contains( c ) ? 1 : 0;
			}
		}
		ended();
		const Language* best = nullptr;
		for ( std::size_t i = 0; i < candidates.size(); ++i )
		{
			// Half the letters at least (gg wp всем), then the most letters of its own, then the one preferred.
			if ( written[i] == 0 || written[i] * 2 < letters )
			{
				continue;
			}
			// Latin letters are English until its words say otherwise.
			if ( candidates[i]->latin() && !readsAs( text, *candidates[i] ) )
			{
				continue;
			}
			if ( best == nullptr )
			{
				best = candidates[i];
				continue;
			}
			const auto j = static_cast<std::size_t>( std::ranges::find( candidates, best ) - candidates.begin() );
			if ( std::tuple( distinctive[i], written[i], candidates[i] == preferred ) > std::tuple( distinctive[j], written[j], best == preferred ) )
			{
				best = candidates[i];
			}
		}
		return best;
	}

	std::size_t wordStart( std::string_view text, std::size_t offset, const Language& language, std::size_t limit )
	{
		const auto boundary = [&]( std::size_t at ) { return at == text.size() || ( static_cast<unsigned char>( text[at] ) & 0xC0U ) != 0x80U; };
		if ( !language.separatesWords() || offset >= text.size() || !boundary( offset ) || !language.isLookupCharacter( utf8::first( text.substr( offset ) ) ) )
		{
			return offset;
		}
		std::size_t start = offset;
		for ( std::size_t steps = 0; start > 0 && steps < limit; ++steps )
		{
			std::size_t previous = start - 1;
			while ( previous > 0 && !boundary( previous ) )
			{
				--previous;
			}
			if ( !language.isLookupCharacter( utf8::first( text.substr( previous, start - previous ) ) ) )
			{
				break;
			}
			start = previous;
		}
		// A word starts with a letter, not with the hyphen or apostrophe before it ('слово).
		for ( std::size_t next = start; start < offset && !language.isScriptCharacter( utf8::decode( text, next ) ); )
		{
			start = next;
		}
		return std::min( start, offset );
	}

	std::size_t speakerLabel( std::string_view line, bool noise_only )
	{
		// Longer than a channel, the longest name a game allows and a place together; a name alone is shorter.
		constexpr std::size_t longest = 72;
		constexpr std::size_t name    = 20;
		if ( line.empty() )
		{
			return 0;
		}
		// Several words are a label only behind a channel's mark ([ALL], (Team), *DEAD*): a name alone is one word.
		constexpr std::u32string_view opening = U"[(<【（［";
		constexpr std::u32string_view closing = U"])>】）］";
		const auto                    bracket = opening.find( utf8::first( line ) );
		// So is a team's line that names a place on the map (Nick @ Long A: ), where its mark was boxed on its own.
		const auto colon  = std::min( line.find( ':' ), line.find( "：" ) );
		const bool placed = colon != std::string_view::npos && line.substr( 0, colon ).contains( '@' );
		const bool marked = bracket != std::u32string_view::npos || line.front() == '*' || placed;
		// A colon within the mark is a clock's ([12:30] nick: ...).
		bool        within = bracket != std::u32string_view::npos;
		bool        noise  = marked;
		std::size_t at     = 0;
		for ( std::size_t count = 0; at < line.size() && count < ( marked ? longest : name ); ++count )
		{
			const std::size_t here = at;
			const char32_t    c    = utf8::decode( line, at );
			if ( within )
			{
				within = c != closing[bracket];
				continue;
			}
			if ( c != U':' && c != U'：' )
			{
				if ( !marked && ( c == U' ' || c == 0x3000 ) )
				{
					return 0;
				}
				noise = noise || c < 0x80;
				continue;
			}
			std::size_t after = at;
			while ( after < line.size() && line[after] == ' ' )
			{
				++after;
			}
			if ( here == 0 || after >= line.size() || ( noise_only && !noise ) )
			{
				return 0;
			}
			// Text read as Japanese or Korean has lost the space after the colon; elsewhere a colon without one is a
			// clock, a smiley.
			const char32_t next   = utf8::first( line.substr( at ) );
			const bool     grid   = ( next >= 0x3040 && next <= 0x30FF ) || ( next >= 0x3400 && next <= 0x4DBF ) || ( next >= 0x4E00 && next <= 0x9FFF );
			const bool     hangul = ( next >= 0xAC00 && next <= 0xD7A3 ) || ( next >= 0x3130 && next <= 0x318F );
			return after > at || grid || hangul ? after : 0;
		}
		return 0;
	}

	bool channelMark( std::string_view text )
	{
		// A short mark, then at most a space and one character more.
		const auto close = text.find_first_of( "])*", 1 );
		return text.size() <= 12 && text.find_first_of( "[(*" ) == 0 && close != std::string_view::npos && text.size() - close <= 5;
	}

	bool endsInTime( std::string_view line )
	{
		const auto trimmed = [&]( std::string_view of ) { return of.substr( 0, of.find_last_not_of( " \t" ) + 1 ); };
		const auto digit   = []( char c ) { return c >= '0' && c <= '9'; };
		// Without its last letter if that is one of these, which a Cyrillic or Greek recogniser reads as its own.
		const auto without = []( std::string_view of, std::initializer_list<std::string_view> letters ) {
			const auto* const last = std::ranges::find_if( letters, [&]( std::string_view letter ) { return of.ends_with( letter ); } );
			return last != letters.end() ? of.substr( 0, of.size() - last->size() ) : of;
		};
		line = trimmed( without( trimmed( line ), { "Uhr" } ) );
		if ( const auto half = without( line, { "M", "m", "М", "м", "Μ" } ); half.size() < line.size() )
		{
			line = trimmed( without( half, { "A", "a", "P", "p", "А", "а", "Р", "р", "Α", "Ρ", "ρ" } ) );
		}
		if ( line.size() < 4 || !digit( line.back() ) || !digit( line[line.size() - 2] ) || line[line.size() - 2] > '5' )
		{
			return false;
		}
		line.remove_suffix( 2 );
		constexpr std::string_view wide  = "：";
		const std::size_t          colon = line.ends_with( ':' ) ? 1 : ( line.ends_with( wide ) ? wide.size() : 0 );
		return colon > 0 && line.size() > colon && digit( line[line.size() - colon - 1] );
	}

	bool Language::isLookupCharacter( char32_t c ) const noexcept
	{
		return isScriptCharacter( c );
	}

	void Language::variants( std::u32string_view source, std::vector<TextVariant>& out ) const
	{
		Units units;
		units.reserve( source.size() );
		for ( std::size_t i = 0; i < source.size(); ++i )
		{
			units.emplace_back( source[i], static_cast<std::uint32_t>( i + 1 ) );
		}
		addVariant( out, units );
	}

	const Deinflector& Language::deinflector() const noexcept
	{
		static const Deinflector none;
		return none;
	}

	std::vector<RubySegment> Language::headword( std::string_view expression, std::string_view reading ) const
	{
		if ( dict::onlyAddsStress( reading, expression ) )
		{
			return { { .text = std::string( reading ) } };
		}
		if ( reading.empty() || reading == expression )
		{
			return { { .text = std::string( expression ) } };
		}
		return { { .text = std::string( expression ), .reading = std::string( reading ) } };
	}

	TextVariant toVariant( const Units& units )
	{
		TextVariant variant;
		variant.text.reserve( units.size() * 3 );
		variant.offsets.reserve( units.size() + 1 );
		variant.source_length.reserve( units.size() + 1 );
		variant.source_length.push_back( 0 );
		for ( const auto& [c, end] : units )
		{
			variant.offsets.push_back( static_cast<std::uint32_t>( variant.text.size() ) );
			utf8::append( variant.text, c );
			variant.source_length.push_back( end );
		}
		variant.offsets.push_back( static_cast<std::uint32_t>( variant.text.size() ) );
		return variant;
	}

	Units toUnits( const TextVariant& variant )
	{
		Units units;
		for ( const char32_t c : utf8::codepoints( variant.text ) )
		{
			units.emplace_back( c, variant.source_length[units.size() + 1] );
		}
		return units;
	}

	void addVariant( std::vector<TextVariant>& out, const Units& units, bool folded )
	{
		if ( TextVariant variant = toVariant( units ); std::ranges::none_of( out, [&]( const TextVariant& v ) { return v.text == variant.text; } ) )
		{
			variant.folded = folded;
			out.push_back( std::move( variant ) );
		}
	}

} // namespace lexiglance::lang
