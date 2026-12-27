#ifndef LEXIGLANCE_LANGUAGE_LANGUAGE_H
#define LEXIGLANCE_LANGUAGE_LANGUAGE_H

#include <lexiglance/core/Error.h>
#include <lexiglance/core/Text.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A language is a file in data/languages (or in the user's languagesDirectory()) and, when it needs code, a class
// derived from Language. docs/languages.md explains how to add one.
namespace lexiglance::lang
{

	class Deinflector;

	// A normalised spelling of the scanned text. The first k code points of `text` end at byte `offsets[k]` and cover
	// `source_length[k]` code points of the original text, so matches map back onto what is on screen.
	struct TextVariant
	{
		std::string                text;
		std::vector<std::uint32_t> offsets;
		std::vector<std::uint32_t> source_length;
		// Spelled otherwise than written (emphasis left out): what it finds ranks after what the text as written does.
		bool folded = false;
		// As source_length, how much of the text each length of it counts for when ranked, without what it left out or
		// spelled out; empty: source_length.
		std::vector<std::uint32_t> ranked_length;
	};

	// A piece of a headword and the reading shown above it (empty: none), e.g. 食(た) べ 物(もの).
	struct RubySegment
	{
		std::string text;
		std::string reading;
	};

	// A letter also searched as another (ё as е); 0 leaves it out.
	using Fold = std::pair<char32_t, char32_t>;

	// Models that read the language from pixels. Empty names: the default models read it.
	struct OcrModels
	{
		// A PaddleOCR recognition model, as a path in RapidOCR's model release ("PP-OCRv5/rec/el_PP-OCRv5_rec_mobile.onnx") or
		// one of the few from elsewhere (paddleSource), or a name without a folder: a model that came with the language's add-on.
		std::string_view paddle;
		// The file of the model that one replaces, which reads until the new one is downloaded; empty without one.
		std::string_view replaces;
		// Tesseract's names for the language's horizontal and (if it has any) vertical text: "jpn", "jpn_vert".
		std::string_view tesseract;
		std::string_view tesseract_vertical;

		// Where the PaddleOCR recogniser is kept, next to the default det.onnx and rec.onnx; languages sharing a model
		// (Russian and Ukrainian) share the file.
		[[nodiscard]] std::string paddleFile() const
		{
			const auto slash = paddle.rfind( '/' );
			return std::string( "rec-" ).append( paddle.substr( slash == std::string_view::npos ? 0 : slash + 1 ) );
		}

		// Came with an add-on: there is nowhere to download it from.
		[[nodiscard]] bool bundled() const noexcept
		{
			return !paddle.empty() && !paddle.contains( '/' );
		}
	};

	// Where a recognition model (OcrModels::paddle) is downloaded, and the list of its characters if it holds none.
	struct PaddleSource
	{
		std::string url;
		std::string characters;
	};
	[[nodiscard]] PaddleSource paddleSource( std::string_view model );

	// An offline model that translates the language into English (a Marian model, from Hugging Face). Languages sharing
	// one share its download.
	struct TranslationModel
	{
		// "Kadonox/fugumt-ja-en-onnx"; without an owner a model that came with the language's add-on.
		std::string repository;
		// The commit the files are taken from, so every download gets the same ones.
		std::string revision;
		// All its files together, in bytes (for the download button): compact, and with its full weights; no full size
		// when it comes compact only.
		std::uint64_t bytes      = 0;
		std::uint64_t full_bytes = 0;
		// Where source.spm comes from when the repository has none (another repository, at its own commit).
		std::string vocabulary_repository;
		std::string vocabulary_revision;
		// The SHA-256 each file must have, by file name. One without is taken as it comes.
		std::map<std::string, std::string, std::less<>> sha256;
		// Who made it, with its licence, and its home page, as the settings application credits it.
		std::string credit;
		std::string homepage;
		// The models the language had before, newest first: one that is downloaded translates until this one is.
		std::vector<TranslationModel> replaces;

		[[nodiscard]] bool empty() const noexcept
		{
			return repository.empty();
		}

		// Came with an add-on: there is nowhere to download it from.
		[[nodiscard]] bool bundled() const noexcept
		{
			return !repository.empty() && !repository.contains( '/' );
		}

		[[nodiscard]] bool compactOnly() const noexcept
		{
			return full_bytes == 0;
		}

		// Its directory below paths::translationDir(): the repository's own name ("fugumt-ja-en-onnx").
		[[nodiscard]] std::string directory() const
		{
			const auto slash = repository.rfind( '/' );
			return repository.substr( slash == std::string::npos ? 0 : slash + 1 );
		}
	};

	// A dictionary the settings application offers for a language.
	struct Recommendation
	{
		std::string name;
		std::string category;
		// Installed under exactly this title, or a title starting with the prefix.
		std::string title;
		std::string title_prefix;
		std::string description;
		std::string homepage;
		std::string download;

		// Whether the dictionary installed as `installed` is this one.
		[[nodiscard]] bool matches( std::string_view installed ) const noexcept
		{
			return ( !title.empty() && installed == title ) || ( !title_prefix.empty() && installed.starts_with( title_prefix ) );
		}
	};

	class Language
	{
	public:
		Language()                             = default;
		Language( const Language& )            = delete;
		Language& operator=( const Language& ) = delete;
		Language( Language&& )                 = delete;
		Language& operator=( Language&& )      = delete;
		virtual ~Language()                    = default;

		// ISO 639-1 code ("ja") and English name ("Japanese").
		[[nodiscard]] virtual std::string_view code() const noexcept = 0;
		[[nodiscard]] virtual std::string_view name() const noexcept = 0;

		// Characters of the language's own script. Text starting with one is looked up in this language, so a language
		// written in a script of its own needs no setting at all.
		[[nodiscard]] virtual bool isScriptCharacter( char32_t c ) const noexcept = 0;

		// Scanning stops at the first character for which this is false. By default: the script's characters.
		[[nodiscard]] virtual bool isLookupCharacter( char32_t c ) const noexcept;

		// Whether spaces separate the words (Russian, Korean): pointing anywhere in a word then looks up the whole word.
		// Languages written without them (Japanese) are looked up from the character under the pointer.
		[[nodiscard]] virtual bool separatesWords() const noexcept
		{
			return true;
		}

		// Appends the spellings to search, the (width normalised) source first. By default: the text as written.
		virtual void variants( std::u32string_view source, std::vector<TextVariant>& out ) const;

		// Rules turning inflected words into dictionary forms. By default none: dictionaries that list inflected forms
		// (Wiktionary's, from wty) still find them.
		[[nodiscard]] virtual const Deinflector& deinflector() const noexcept;

		// How a headword is shown: its pieces, each with the reading above it. By default a reading that only adds stress
		// marks (кни́га for книга) is shown instead of the expression, and any other reading above the whole expression.
		[[nodiscard]] virtual std::vector<RubySegment> headword( std::string_view expression, std::string_view reading ) const;

		// Letters also searched as another (ё as е, ά as α). Dictionaries index their terms that way too.
		[[nodiscard]] virtual std::span<const Fold> folds() const noexcept
		{
			return {};
		}

		// A line in the language, to check fonts with.
		[[nodiscard]] virtual std::string_view sampleText() const noexcept = 0;

		// An everyday sentence in the language, to try translation and the popup on (the health check, the first-run
		// setup): a font's sample line is often a pangram or a list, which translates badly. The sample line when there
		// is none.
		[[nodiscard]] virtual std::string_view exampleSentence() const noexcept
		{
			return sampleText();
		}

		// Everyday words (inflected ones welcome) that every general dictionary has, to test lookups and OCR with.
		[[nodiscard]] virtual std::span<const std::string_view> sampleWords() const noexcept = 0;

		// Pronunciations on Wikimedia Commons are named "<prefix>-<word>.ogg" ("Ru-книга.ogg"); empty if there are none.
		[[nodiscard]] virtual std::string_view commonsPrefix() const noexcept
		{
			return {};
		}

		[[nodiscard]] virtual OcrModels ocrModels() const noexcept
		{
			return {};
		}

		// The dictionaries offered for the language, from its file.
		[[nodiscard]] std::span<const Recommendation> recommendedDictionaries() const noexcept
		{
			return recommended_;
		}

		void recommend( std::vector<Recommendation> dictionaries )
		{
			recommended_ = std::move( dictionaries );
		}

		// The model that translates sentences of the language, from its file (empty: none).
		[[nodiscard]] const TranslationModel& translationModel() const noexcept
		{
			return translation_;
		}

		void setTranslationModel( TranslationModel model )
		{
			translation_ = std::move( model );
		}

		// Letters of the language that others of its script lack (Ukrainian і, ї, є, ґ), from its file: they tell its text
		// apart where the script alone cannot.
		[[nodiscard]] std::u32string_view distinctiveLetters() const noexcept
		{
			return distinctive_;
		}

		void setDistinctiveLetters( std::u32string letters )
		{
			distinctive_ = std::move( letters );
		}

		// Common words of the language that others of its script lack (Ukrainian що, це), from its file, with a space
		// before and after each: a short text often has none of the distinctive letters.
		[[nodiscard]] std::u32string_view distinctiveWords() const noexcept
		{
			return distinctive_words_;
		}

		void setDistinctiveWords( std::u32string words )
		{
			distinctive_words_ = std::move( words );
		}

		// Whether the language stays off until it is chosen, from its file: one in Latin letters has something to say of
		// every English screen, which who does not read it has no use for.
		[[nodiscard]] bool offUntilChosen() const noexcept
		{
			return off_until_chosen_;
		}

		void setOffUntilChosen( bool off )
		{
			off_until_chosen_ = off;
		}

		// Whether it is written in the letters of English, which its script alone then does not tell it from.
		[[nodiscard]] bool latin() const noexcept
		{
			return isScriptCharacter( U'a' );
		}

	private:
		std::vector<Recommendation> recommended_;
		TranslationModel            translation_;
		std::u32string              distinctive_;
		std::u32string              distinctive_words_;
		bool                        off_until_chosen_ = false;
	};

	// Every supported language: Japanese and Russian (which come as code), then the files built in from data/languages,
	// then the user's files in languagesDirectory(). A file for a language already there replaces it. They are read once,
	// and again by reload(): what was given out before stays valid until the program ends, so hold on to one span while
	// going through it.
	[[nodiscard]] std::span<const Language* const> languages();

	// A file in languagesDirectory(), and what became of it.
	struct OwnLanguage
	{
		std::filesystem::path file;
		// Empty when the file cannot be read; the name is the code when it gives none.
		std::string code;
		std::string name;
		std::string author;
		std::string version;
		std::string homepage;
		// Why it is not used; empty when it is.
		text::Both problem;

		bool operator==( const OwnLanguage& ) const = default;
	};

	// The user's own languages, those with a mistake included.
	[[nodiscard]] std::span<const OwnLanguage> ownLanguages();

	// Whether a language with this code comes with Lexiglance, and whether it does as code, which a file only adds
	// dictionaries and models to.
	[[nodiscard]] bool builtIn( std::string_view code );
	[[nodiscard]] bool writtenInCode( std::string_view code );

	// Reads the language files again. True when a language came, changed or went, or a file's mistake did; a language
	// that did not change is the same object as before.
	bool reload();

	[[nodiscard]] const Language* findLanguage( std::string_view code );

	// Where the user's own language files are read from (<data directory>/languages).
	[[nodiscard]] std::filesystem::path languagesDirectory();

	// A language defined by a file (docs/languages.md), or what is wrong with it.
	[[nodiscard]] Result<std::unique_ptr<Language>> parseLanguage( std::string_view json );

	// The codes of the languages that stay off until they are chosen (Language::offUntilChosen).
	[[nodiscard]] std::vector<std::string> languagesOffUntilChosen();

	// The supported languages but those whose codes are in `disabled` (every one, if that would leave none). Fewer
	// languages to tell apart make detection and OCR faster.
	[[nodiscard]] std::vector<const Language*> enabledLanguages( std::span<const std::string> disabled );

	// Those of `enabled` that dictionaries with headwords in the languages `codes` are for, or every one if there is none.
	// An empty code is a dictionary whose language is not known, which may be any written in Latin letters.
	[[nodiscard]] std::vector<const Language*> languagesWithWords( std::vector<const Language*> enabled, std::span<const std::string> codes );

	// The language to look `text` up in, among `among` (empty: every language): the one whose script its first character
	// belongs to (`preferred` when several share the script), otherwise `preferred`, otherwise the first one.
	[[nodiscard]] const Language& languageOf( std::string_view text, const Language* preferred = nullptr, std::span<const Language* const> among = {} );

	// Whether `text` starts in the script of one of `among` (empty: every language), and not, say, in English interface
	// text: for a language in Latin letters, the `sentence` around it (empty: `text`) must not be foreignTo it.
	[[nodiscard]] bool startsInKnownScript( std::string_view text, std::span<const Language* const> among = {}, std::string_view sentence = {} );

	// Whether `text` has more words of English, or with letters `language` lacks, than words of `language`. Only for a
	// language in Latin letters.
	[[nodiscard]] bool foreignTo( std::string_view text, const Language& language );

	// Leaves the one language in Latin letters that `sentence` is in, when it tells, so a word that German shares with
	// Polish (Dom, dom) is looked up in one of them.
	void keepSentenceLanguage( std::string_view sentence, std::vector<const Language*>& among );

	// The language to translate `text` from, among `among` (empty: every language) that have a translation model: the
	// one most of its letters are written in, told apart from others of the same script by the letters only it has
	// (Ukrainian і, Russian ы) and otherwise by `preferred`. None when fewer than half its letters are in their scripts
	// (English text is not translated as Japanese), nor for a language in Latin letters unless its words outnumber the
	// English ones.
	[[nodiscard]] const Language* translationLanguage( std::string_view text, const Language* preferred = nullptr, std::span<const Language* const> among = {} );

	// The byte offset in `text` where the word holding the character at byte `offset` starts, when `language` separates
	// its words: the first letter of книгу when pointing at its у. `offset` itself when the language writes no spaces or
	// that character is not part of a word. Goes back at most `limit` characters.
	[[nodiscard]] std::size_t wordStart( std::string_view text, std::size_t offset, const Language& language, std::size_t limit = 32 );

	// How many bytes at the start of a line of chat name who wrote it ("[ALL] nick: ", "nick @ place: ", "nick: "), the
	// spaces after the colon included: what was said follows. 0 when the line begins with no such label: a clause before
	// a colon (Он понял: это конец) is part of its sentence, and a clock (12:30) or a smiley (:D) is no label either.
	// With `noise_only`, 0 also for one word in the line's own letters (Статус: отравлен, 注意：危険): it reads as part
	// of the sentence, while a channel's mark, Latin letters or digits make nonsense of a translation model.
	[[nodiscard]] std::size_t speakerLabel( std::string_view line, bool noise_only = false );

	// Whether `text` is a chat channel's mark alone ([ALL], [T], *DEAD*), with the dot of a player's colour read after it
	// ([CT] ●): what a game draws before the name, boxed apart from it by OCR.
	[[nodiscard]] bool channelMark( std::string_view text );

	// Whether a line ends in a time of day (23/12/2026, 00:39; 오후 3:12; Yesterday at 12:39 AM), as the line over a chat
	// message does that names its writer.
	[[nodiscard]] bool endsInTime( std::string_view line );

} // namespace lexiglance::lang

#endif // LEXIGLANCE_LANGUAGE_LANGUAGE_H
