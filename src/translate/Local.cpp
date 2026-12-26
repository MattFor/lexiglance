#include <lexiglance/translate/Local.h>

#include <lexiglance/core/Paths.h>

#include <algorithm>
#include <array>
#include <string>

namespace lexiglance::translate
{

	namespace fs = std::filesystem;

	namespace
	{

		// Pinned to a commit and a checksum. The first one is suggested.
		constexpr std::array<LocalModel, 1> models{ {
				{ .name      = "Hy-MT3 1.8B",
				  .file      = "Hy-MT3-1.8B-Q4_K_M.gguf",
				  .url       = "https://huggingface.co/tencent/Hy-MT3-1.8B-GGUF/resolve/02969629/Hy-MT3-1.8B-Q4_K_M.gguf",
				  .sha256    = "",
				  .bytes     = 1348432160,
				  .memory    = 2100000000,
				  .languages = "ja ko ru uk el",
				  .homepage  = "https://huggingface.co/tencent/Hy-MT3-1.8B",
				  .licence   = "Apache 2.0",
				  .system    = "",
				  .user      = "{text}" },
		} };

	} // namespace

	bool LocalModel::translates( std::string_view language ) const
	{
		return !language.empty() && ( " " + std::string( languages ) + " " ).contains( " " + std::string( language ) + " " );
	}

	std::span<const LocalModel> localModels()
	{
		return models;
	}

	const LocalModel* localModel( std::string_view file )
	{
		const auto it = std::ranges::find( models, file, &LocalModel::file );
		return it != models.end() ? &*it : nullptr;
	}

	fs::path localModelPath( std::string_view file )
	{
		if ( file.empty() )
		{
			return {};
		}
		const fs::path path{ std::u8string( file.begin(), file.end() ) };
		if ( path.is_absolute() )
		{
			return path;
		}
		// Only a bare name: a settings file from elsewhere does not lead out of the folder.
		return path.has_parent_path() ? fs::path() : paths::translationDir() / "llm" / path;
	}

	Runner runner()
	{
#if defined( _WIN32 ) && ( defined( __x86_64__ ) || defined( _M_X64 ) )
		return { .archive = "llama-b13723-bin-win-cpu-x64.zip", .sha256 = "79af08e3ce39df2de79030790e33036a82304c25cabcf662e769d38e23b8b2b2", .bytes = 27791715 };
#elif defined( _WIN32 ) && defined( __aarch64__ )
		return { .archive = "llama-b13723-bin-win-cpu-arm64.zip", .sha256 = "40e3019c211d8b07ffbd52aca1476ef9c6e9da045c292cbae55193c8a1ba52f8", .bytes = 15610834 };
#elif defined( __APPLE__ ) && defined( __aarch64__ )
		return { .archive = "llama-b13723-bin-macos-arm64.tar.gz", .sha256 = "41af26b56ca9db03d9576e5f77adb13d20e6ab70be7d6634591b8f088d05fdb6", .bytes = 17924307 };
#elif defined( __linux__ ) && defined( __x86_64__ )
		return { .archive = "llama-b13723-bin-ubuntu-x64.tar.gz", .sha256 = "4a2064cac615891310966cfe621f3c6a81b22a37536c92b88ea513dd6e9bf54b", .bytes = 24831765 };
#elif defined( __linux__ ) && defined( __aarch64__ )
		return { .archive = "llama-b13723-bin-ubuntu-arm64.tar.gz", .sha256 = "b5ae3b5f1a6ad09be7302db6059b28a8c29ff90a6cf13a16ed64ba04da524b87", .bytes = 20266468 };
#else
		return {};
#endif
	}

	fs::path runnerDirectory()
	{
		return paths::translationDir() / "llama.cpp" / runner_release;
	}

	fs::path runnerProgram()
	{
#ifdef _WIN32
		return runnerDirectory() / "llama-server.exe";
#else
		return runnerDirectory() / "llama-server";
#endif
	}

} // namespace lexiglance::translate
