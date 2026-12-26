#include "Elevation.h"
#include "Test.h"

#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Process.h>

#include <cstdlib>
#include <fstream>
#include <string>

// Run as administrator on Windows, as far as it goes without administrator rights.
namespace
{

	namespace fs        = std::filesystem;
	namespace test      = lexiglance::test;
	namespace elevation = lexiglance::daemon::elevation;

	// A variable of the environment, as another program of the user could have set it.
	struct Variable
	{
		Variable( const char* name, const std::string& value ) :
			name( name ),
			before( std::getenv( name ) != nullptr ? std::getenv( name ) : "" )
		{
			( void )_putenv_s( name, value.c_str() );
		}
		~Variable()
		{
			( void )_putenv_s( name, before.c_str() );
		}

		Variable( const Variable& )            = delete;
		Variable& operator=( const Variable& ) = delete;
		Variable( Variable&& )                 = delete;
		Variable& operator=( Variable&& )      = delete;

		const char* name;
		std::string before;
	};

	const test::Registrar places( "run as administrator: no path comes from the environment", [] {
		const auto     copy = elevation::copy();
		const Variable files( "ProgramFiles", "C:\\planted" );
		const Variable data( "APPDATA", "C:\\planted" );
		const Variable local( "LOCALAPPDATA", "C:\\planted" );
		const Variable path( "PATH", "C:\\planted" );
		const Variable home( "LEXIGLANCE_HOME", "C:\\planted" );
		const Variable tesseract( "TESSDATA_PREFIX", "C:\\planted" );
		test::expect( elevation::copy() == copy );
		test::expect( copy.filename() == "lexiglanced.exe" );
		test::expect( copy.parent_path().filename() == elevation::userSid() );

		const std::wstring block = elevation::environment();
		test::expect( !block.contains( L"planted" ) );
		test::expect( !block.contains( L"LEXIGLANCE_HOME" ) );
		test::expect( !block.contains( L"TESSDATA_PREFIX" ) );
		test::expect( block.contains( std::wstring( L"\0LOCALAPPDATA=", 14 ) ) );
		// OpenSSL reads the file this names: one below the protected folder, which nobody makes.
		test::expect( block.contains( L"OPENSSL_CONF=" + ( copy.parent_path() / "openssl.cnf" ).wstring() ) );
		test::expect( block.ends_with( L'\0' ) );
	} );

	const test::Registrar copied( "run as administrator: the copy has the program and its libraries, not Windows' own", [] {
		const Variable home( "LEXIGLANCE_HOME", test::scratch( "elevation-home" ).string() );
		const fs::path folder  = test::scratch( "elevation-copy" );
		const fs::path program = lexiglance::process::executable();
		const auto     done    = elevation::copyProgram( folder );
		if ( !test::expect( done.has_value() ) )
		{
			return;
		}
		test::expect( fs::file_size( folder / program.filename() ) == fs::file_size( program ) );
		test::expect( fs::last_write_time( folder / program.filename() ) == fs::last_write_time( program ) );
		test::expect( !fs::exists( folder / "kernel32.dll" ) );
		test::expect( !fs::exists( folder / "ntdll.dll" ) );
		test::expect( !fs::exists( folder / "runtime" ) );

		// ONNX Runtime goes along once it is downloaded, and nothing else that lies there.
		fs::create_directories( lexiglance::paths::onnxRuntimeDir() );
		std::ofstream( lexiglance::paths::onnxRuntimeDir() / "onnxruntime.dll" ) << "x";
		std::ofstream( lexiglance::paths::onnxRuntimeDir() / "notes.txt" ) << "x";
		test::expect( elevation::copyProgram( folder ).has_value() );
		test::expect( fs::exists( folder / "runtime/onnxruntime.dll" ) );
		test::expect( !fs::exists( folder / "runtime/notes.txt" ) );
	} );

	const test::Registrar rights( "run as administrator: a copy nobody approved is not current", [] {
		// Of the program that runs the tests there is no copy.
		test::expect( !elevation::copyIsCurrent() );
	} );

} // namespace
