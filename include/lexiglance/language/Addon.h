#ifndef LEXIGLANCE_LANGUAGE_ADDON_H
#define LEXIGLANCE_LANGUAGE_ADDON_H

#include <lexiglance/core/Error.h>
#include <lexiglance/core/Text.h>
#include <lexiglance/language/Language.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Languages as files to install and share (docs/languages.md): a zip with language.json, at the top or in one folder, and
// beside it what the language may need: recogniser.onnx, translation/ (a Marian model) and dictionaries/*.zip. The language
// file alone, a .json, is one too.
namespace lexiglance::lang::addon
{

	// Whether a file holds a language, and not a dictionary: a zip by what is in it.
	[[nodiscard]] bool holdsLanguage( const std::filesystem::path& file );

	// What an add-on holds and does, for whoever is to decide about it.
	struct Contents
	{
		std::string code;
		std::string name;
		std::string author;
		std::string version;
		std::string homepage;
		// In bytes; 0: none in it.
		std::uint64_t recogniser  = 0;
		std::uint64_t translation = 0;
		// The titles of the dictionaries in it.
		std::vector<std::string> dictionaries;
		// What of this computer's it takes the place of.
		std::vector<text::Both> replaces;
		// What it has Lexiglance offer to download, and from where.
		std::vector<std::pair<text::Both, std::string>> downloads;
		// Files in it that are none of the above, and are left out.
		std::size_t ignored = 0;

		[[nodiscard]] bool hasModels() const noexcept
		{
			return recogniser + translation > 0;
		}
	};

	// The same as text: a heading and what goes under it, each.
	[[nodiscard]] std::vector<std::pair<text::Both, text::Both>> describe( const Contents& contents );

	// To be read before an add-on with models is installed.
	inline constexpr std::string_view trust_models = text::mark( "It has models, which run inside Lexiglance. Install it only if it comes from someone trusted." );

	// An add-on unpacked beside the languages and checked, with nothing changed yet. What was unpacked goes with it.
	class Addon
	{
	public:
		// Takes as long as unpacking does: seconds for one with models.
		[[nodiscard]] static Result<Addon> open( const std::filesystem::path& file );

		Addon( Addon&& ) noexcept;
		Addon& operator=( Addon&& ) noexcept;
		Addon( const Addon& )            = delete;
		Addon& operator=( const Addon& ) = delete;
		~Addon();

		[[nodiscard]] const Contents& contents() const noexcept
		{
			return contents_;
		}

		// Puts the language and its models in place of what was there and reads the languages again; after a failure
		// everything is as before. The files returned are its dictionaries, for the caller to import and delete.
		[[nodiscard]] Result<std::vector<std::filesystem::path>> install();

	private:
		struct Folder;

		explicit Addon( std::unique_ptr<Folder> folder ) noexcept;

		std::unique_ptr<Folder> folder_;
		Contents                contents_;
	};

	// The bytes of a language's models on this computer; 0: none.
	struct Models
	{
		std::uint64_t recogniser  = 0;
		std::uint64_t translation = 0;
	};

	[[nodiscard]] Models installedModels( const Language& language );

	// Writes the add-on of one of the user's languages, with the models asked for of those installed. Its dictionaries
	// are not in it: only their compiled form is kept.
	[[nodiscard]] Result<> share( const OwnLanguage& own, const std::filesystem::path& zip, bool recogniser, bool translation );

	// Deletes a language of the user's (a built-in one it replaced is back) with the models no other language uses, and
	// reads the languages again.
	[[nodiscard]] Result<> remove( const OwnLanguage& own );

	// Whether models came with the added language, which go when another takes its place.
	[[nodiscard]] bool bringsModels( std::string_view code );

	// An alphabet to make a language with.
	struct Alphabet
	{
		// ISO 15924 ("Latn") and English name.
		std::string_view script;
		std::string_view name;
		// Its letters, as a language file's "script" gives them, with spaces between.
		std::string_view ranges;
		// Other characters inside words.
		std::string_view joiners;
		// PaddleOCR's recogniser for it: empty when the default one reads it, or none does.
		std::string_view paddle;
		// Marks that are often left out, so searched without.
		std::string_view marks;
		bool             right_to_left = false;
		// Whether PaddleOCR reads it.
		bool ocr = false;
	};

	[[nodiscard]] std::span<const Alphabet> alphabets();

	// A language as somebody who writes no JSON describes it.
	struct Draft
	{
		std::string code;
		std::string name;
		// One of alphabets().
		const Alphabet* alphabet = nullptr;
		// Letters the alphabet lacks.
		std::string letters;
		// A word or line in the language; its own name will do.
		std::string sample;
		// Tesseract's name for it, and whether wty has a dictionary of it.
		std::string tesseract;
		bool        dictionary = false;
	};

	// The language file for it.
	[[nodiscard]] std::string compose( const Draft& draft );

	// Tesseract's name for a language by its ISO 639-2 code ("spa"); empty when it has no model of it.
	[[nodiscard]] std::string_view tesseractName( std::string_view iso639 );

	// Where wty's dictionary of a language is, when there is one.
	[[nodiscard]] std::string dictionaryAddress( std::string_view code );

	// A code for a language that has none: "Toki Pona" as "toki-pona"; empty when the name has no Latin letters.
	[[nodiscard]] std::string codeFor( std::string_view name );

} // namespace lexiglance::lang::addon

#endif // LEXIGLANCE_LANGUAGE_ADDON_H
