#ifndef LEXIGLANCE_TRANSLATE_LOCAL_H
#define LEXIGLANCE_TRANSLATE_LOCAL_H

#include <lexiglance/translate/Chat.h>

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

// Language models that run on this computer: GGUF files, run by llama.cpp's server.
namespace lexiglance::translate
{

	// One Lexiglance downloads and knows how to talk to.
	struct LocalModel
	{
		// "Hy-MT3 1.8B".
		std::string_view name;
		// The file's name, also what the settings call it.
		std::string_view file;
		std::string_view url;
		std::string_view sha256;
		std::uint64_t    bytes = 0;
		// What it holds in memory while loaded, its working space counted.
		std::uint64_t memory = 0;
		// Codes of the languages it translates from, apart by spaces.
		std::string_view languages;
		// What its prompt calls each of them, in the same order; empty: their English names.
		std::string_view names;
		std::string_view homepage;
		std::string_view licence;
		// What it was trained to be asked with.
		std::string_view system;
		std::string_view user;
		// Reads a line without an end mark better with one.
		bool full_stop = false;

		[[nodiscard]] bool translates( std::string_view language ) const;

		// What its prompt calls the language with this code and English name.
		[[nodiscard]] std::string_view calls( std::string_view language, std::string_view english ) const;

		// The text as it reads it best.
		[[nodiscard]] std::string input( std::string_view text ) const;
	};

	[[nodiscard]] std::span<const LocalModel> localModels();

	// The one kept under this name, or none (a file of the user's own).
	[[nodiscard]] const LocalModel* localModel( std::string_view file );

	// Where the settings' file is: a full path as it is, a bare name among the downloaded ones. Empty when none is set.
	[[nodiscard]] std::filesystem::path localModelPath( std::string_view file );

	// llama.cpp's release for this system: its archive and the archive's checksum, empty where there is none.
	struct Runner
	{
		std::string_view archive;
		std::string_view sha256;
		std::uint64_t    bytes = 0;
	};

	inline constexpr std::string_view runner_release = "b13723";

	[[nodiscard]] Runner runner();

	// Where it is unpacked (a folder for each release), and its server.
	[[nodiscard]] std::filesystem::path runnerDirectory();
	[[nodiscard]] std::filesystem::path runnerProgram();

} // namespace lexiglance::translate

#endif // LEXIGLANCE_TRANSLATE_LOCAL_H
