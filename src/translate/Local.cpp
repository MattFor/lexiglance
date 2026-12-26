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

		// Pinned to a commit and a checksum. The first one is suggested. Compared in docs/translation.md.
		constexpr std::array<LocalModel, 2> models{ {
				{ .name      = "Rikai 0.8B",
				  .file      = "Rikai-Japanese-English-Translation-0.8B-Q4_K_M.gguf",
				  .url       = "https://huggingface.co/rikai-translate/Rikai-Japanese-English-Translation-0.8B-GGUF/resolve/69d3b464521cc5d56fed2335b53dcdd60a3d88e0/Rikai-Japanese-English-Translation-0.8B-Q4_K_M.gguf",
				  .sha256    = "5942906c819fd6656d07549bc03954240ce825952ea88b9b9ce03efc4c9d86ec",
				  .bytes     = 528202464,
				  .memory    = 950000000,
				  .languages = "ja",
				  .names     = "",
				  .homepage  = "https://huggingface.co/rikai-translate/Rikai-Japanese-English-Translation-0.8B-GGUF",
				  .licence   = "MIT",
				  .system    = "",
				  .user      = "Translate the following Japanese text into English.\n\n{text}",
				  .full_stop = true },
				{ .name   = "Hy-MT3 1.8B",
				  .file   = "Hy-MT3-1.8B-Q4_K_M.gguf",
				  .url    = "https://huggingface.co/tencent/Hy-MT3-1.8B-GGUF/resolve/02969629feae5b30a9c084179517a5de188f8862/Hy-MT3-1.8B-Q4_K_M.gguf",
				  .sha256 = "bae6e591103654ff43ef0de7d1492f6e6df1f955505f6bb2cc52e86fc399a942",
				  .bytes  = 1348432160,
				  .memory = 2000000000,
				  // Polish too, but the small model of its own gets fewer lines wrong.
				  .languages = "ja ko ru uk el de",
				  .names     = "日语 韩语 俄语 乌克兰语 希腊语 德语",
				  .homepage  = "https://huggingface.co/tencent/Hy-MT3-1.8B-GGUF",
				  .licence   = "Apache 2.0",
				  .system    = "",
				  .user      = "将以下{language}文本翻译为英语，注意只需要输出翻译后的结果，不要额外解释：\n\n{text}",
				  .full_stop = false },
		} };

	} // namespace

	bool LocalModel::translates( std::string_view language ) const
	{
		return !language.empty() && ( " " + std::string( languages ) + " " ).contains( " " + std::string( language ) + " " );
	}

	std::string_view LocalModel::calls( std::string_view language, std::string_view english ) const
	{
		const auto next = []( std::string_view& list ) {
			const auto word = list.substr( 0, list.find( ' ' ) );
			list.remove_prefix( std::min( list.size(), word.size() + 1 ) );
			return word;
		};
		std::string_view codes = languages;
		std::string_view words = names;
		while ( !words.empty() )
		{
			const auto code   = next( codes );
			const auto called = next( words );
			if ( code == language )
			{
				return called;
			}
		}
		return english;
	}

	std::string LocalModel::input( std::string_view text ) const
	{
		constexpr std::array<std::string_view, 15> marks{ "。", "！", "？", "!", "?", "…", "」", "』", "）", ")", "、", "ー", "〜", "～", "." };
		std::string                                out( text );
		if ( full_stop && std::ranges::none_of( marks, [&]( std::string_view mark ) { return text.ends_with( mark ); } ) )
		{
			out += "。";
		}
		return out;
	}

	std::span<const LocalModel> localModels()
	{
		return models;
	}

	const LocalModel* localModel( std::string_view file )
	{
		for ( const LocalModel& model : models )
		{
			if ( model.file == file )
			{
				return &model;
			}
		}
		return nullptr;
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
