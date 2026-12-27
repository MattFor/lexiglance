#include "Test.h"

#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Process.h>
#include <lexiglance/ocr/Onnx.h>

#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

// What the daemon of Run as administrator does not do for the user's other programs (process::guard()).
namespace
{

	namespace fs   = std::filesystem;
	namespace lg   = lexiglance;
	namespace test = lexiglance::test;

	struct Guarded
	{
		Guarded()
		{
			lg::process::guard();
		}
		~Guarded()
		{
			lg::process::guard( false );
		}

		Guarded( const Guarded& )            = delete;
		Guarded& operator=( const Guarded& ) = delete;
		Guarded( Guarded&& )                 = delete;
		Guarded& operator=( Guarded&& )      = delete;
	};

	void setVariable( const char* name, const std::string& value )
	{
#ifdef _WIN32
		( void )_putenv_s( name, value.c_str() );
#else
		( void )( value.empty() ? ::unsetenv( name ) : ::setenv( name, value.c_str(), 1 ) );
#endif
	}

	// A home of the test's own, for as long as it lasts.
	struct Home
	{
		explicit Home( const fs::path& path )
		{
			setVariable( "LEXIGLANCE_HOME", path.string() );
		}
		~Home()
		{
			setVariable( "LEXIGLANCE_HOME", before );
		}

		Home( const Home& )            = delete;
		Home& operator=( const Home& ) = delete;
		Home( Home&& )                 = delete;
		Home& operator=( Home&& )      = delete;

		std::string before = std::getenv( "LEXIGLANCE_HOME" ) != nullptr ? std::getenv( "LEXIGLANCE_HOME" ) : "";
	};

	void touch( const fs::path& path )
	{
		fs::create_directories( path.parent_path() );
		std::ofstream( path ) << "x";
	}

	const test::Registrar starts_nothing( "guarded: no program is started", [] {
#ifdef _WIN32
		const fs::path                 program = fs::path( std::getenv( "SystemRoot" ) ) / "System32/hostname.exe";
		const std::vector<std::string> arguments;
#else
		const fs::path                 program = "/bin/sh";
		const std::vector<std::string> arguments{ "-c", "exit 0" };
#endif
		test::expectEqual( lg::process::run( program, arguments, true ), 0 );
		const Guarded guarded;
		test::expect( lg::process::run( program, arguments, true ) != 0 );
		test::expect( !lg::process::startDetached( program, arguments ) );
		test::expect( !lg::process::Child( program, arguments, {} ).running() );
	} );

	const test::Registrar runtime_folder( "guarded: ONNX Runtime loads from the program's own folder only", [] {
		const fs::path home = test::scratch( "guard-home" );
		const Home     own( home );
#ifdef _WIN32
		touch( lg::paths::ocrDir() / "runtime/onnxruntime.dll" );
#elifdef __APPLE__
		touch( lg::paths::ocrDir() / "runtime/libonnxruntime.dylib" );
#else
		touch( lg::paths::ocrDir() / "runtime/libonnxruntime.so" );
#endif
		test::expect( lg::paths::onnxRuntimeDir() == lg::paths::ocrDir() / "runtime" );
		const Guarded guarded;
		test::expect( lg::paths::onnxRuntimeDir() == lg::process::executable().parent_path() / "runtime" );
		// Downloaded, but not where it is loaded from: said so, instead of "not downloaded".
		// (Linux and macOS also look for one that the system has.)
		const auto loaded = lg::ocr::OnnxModel::load( home / "model.onnx", lg::paths::onnxRuntimeDir(), 1 );
		test::expect( !loaded );
#ifdef _WIN32
		test::expect( loaded.error().message.english.contains( lg::ocr::runtime_not_approved ) );
#endif
	} );

	const test::Registrar downloads( "only downloads are deleted after an import", [] {
		const fs::path root = test::scratch( "guard-downloads" );
		const Home     own( root / "home" );
		const fs::path folder = lg::paths::downloadsDir();
		touch( folder / "dictionary.zip" );
		touch( folder / "deeper/dictionary.zip" );
		touch( root / "document.txt" );
		test::expect( lg::paths::isDownload( folder / "dictionary.zip" ) );
		touch( lg::paths::addonDictionariesDir() / "be-1.zip" );
		test::expect( lg::paths::isDownload( lg::paths::addonDictionariesDir() / "be-1.zip" ) );
		test::expect( !lg::paths::isDownload( root / "document.txt" ) );
		test::expect( !lg::paths::isDownload( folder / "../../../document.txt" ) );
		test::expect( !lg::paths::isDownload( folder / "deeper/dictionary.zip" ) );
		test::expect( !lg::paths::isDownload( folder ) );
		test::expect( !lg::paths::isDownload( folder / "missing.zip" ) );
		std::error_code ec;
		fs::create_symlink( root / "document.txt", folder / "link.zip", ec );
		test::expect( ec || !lg::paths::isDownload( folder / "link.zip" ) );
	} );

} // namespace
