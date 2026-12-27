#include "Test.h"

#include <lexiglance/core/Interface.h>
#include <lexiglance/core/Json.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Text.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <source_location>
#include <string>
#include <string_view>
#include <vector>

// The interface in other languages.
namespace
{

	namespace lg   = lexiglance;
	namespace test = lexiglance::test;
	namespace text = lexiglance::text;

	void setHome( const std::string& value )
	{
#ifdef _WIN32
		( void )_putenv_s( "LEXIGLANCE_HOME", value.c_str() );
#else
		( void )( value.empty() ? ::unsetenv( "LEXIGLANCE_HOME" ) : ::setenv( "LEXIGLANCE_HOME", value.c_str(), 1 ) );
#endif
	}

	// A home of its own, for the files a user adds; the interface is English again afterwards.
	class OwnFiles
	{
	public:
		explicit OwnFiles( std::string_view name )
		{
			if ( const char* was = std::getenv( "LEXIGLANCE_HOME" ) )
			{
				was_ = was;
			}
			setHome( test::scratch( name ).string() );
			std::filesystem::create_directories( folder() );
		}

		OwnFiles( const OwnFiles& )            = delete;
		OwnFiles& operator=( const OwnFiles& ) = delete;
		OwnFiles( OwnFiles&& )                 = delete;
		OwnFiles& operator=( OwnFiles&& )      = delete;

		~OwnFiles()
		{
			text::setTexts( {} );
			setHome( was_ );
		}

		static std::filesystem::path folder()
		{
			return lg::paths::configDir() / "interface";
		}

	private:
		std::string was_;
	};

	const test::Registrar placeholders( "interface: a translation keeps the placeholders and tags of its English text", [] {
		test::expect( text::fits( "{} of {}", "{1}/{0}" ) );
		test::expect( text::fits( "%1 of %2", "%2: %1" ) );
		test::expect( text::fits( "{:.1f} s", "{0:.1f} Sek." ) );
		test::expect( text::fits( "Hold <b>%1</b>", "<b>%1</b> halten" ) );
		test::expect( !text::fits( "{} of {}", "{}" ) );
		test::expect( !text::fits( "{} of {}", "{0} {2}" ) );
		test::expect( !text::fits( "{}", "{:x}" ) );
		test::expect( !text::fits( "%1 of %2", "%1 von" ) );
		test::expect( !text::fits( "Hold <b>%1</b>", "%1 halten" ) );
		test::expect( !text::fits( "Hold %1", "<a href=\"http://example.com\">%1</a>" ) );
		test::expect( !text::fits( "Close", "" ) );
		test::expect( !text::fits( "Close", "{" ) );
	} );

	const test::Registrar filling( "interface: a text is filled in, in both languages, and in English where the translation does not take it", [] {
		text::setTexts( { { "{} of {}", "{1}: {0}" }, { "one", "eins" }, { "bad {}", "{0:d}" } } );
		const auto both = text::both( "{} of {}", text::both( "one" ), 7 );
		test::expectEqual( both.english, "one of 7" );
		test::expectEqual( both.shown(), "7: eins" );
		test::expectEqual( std::format( "{}", both ), "one of 7" );
		test::expectEqual( text::tr( "bad {}", "text" ), "bad text" );
		test::expectEqual( text::tr( "not translated {}", 1 ), "not translated 1" );
		test::expectEqual( text::known( "one" ).shown(), "eins" );
		// A message between the programs has both, and a report leaves the shown one out.
		lg::json::Writer out;
		out.beginObject().field( "problem", both ).field( "plain", text::both( "same" ) ).endObject();
		const auto document = lg::json::Document::parse( out.take() );
		if ( test::expect( document.has_value() ) )
		{
			test::expectEqual( lg::json::bothIn( document->root(), "problem" ).shown(), "7: eins" );
			test::expectEqual( lg::json::bothIn( document->root(), "plain" ).shown(), "same" );
			test::expectEqual( lg::json::serialize( document->root(), lg::json::shown_prefix ), R"({"problem":"one of 7","plain":"same"})" );
		}
		text::setTexts( {} );
		test::expectEqual( text::both( "one" ).shown(), "one" );
	} );

	const test::Registrar back( "interface: the log has the English of a text that is shown", [] {
		text::setTexts( { { "The download failed: %1", "Der Download ist fehlgeschlagen: %1" }, { "%1 lacks %2 (100 %)", "%2 fehlt %1 (100 %)" }, { "a file", "eine Datei" }, { "The download failed: the disk is full", "Der Download ist fehlgeschlagen: Platte voll" }, { "%1: %2", "%1: %2" } } );
		test::expectEqual( text::english( "Der Download ist fehlgeschlagen: eine Datei fehlt ocr (100 %)" ), "The download failed: ocr lacks a file (100 %)" );
		test::expectEqual( text::english( "Der Download ist fehlgeschlagen: Platte voll" ), "The download failed: the disk is full" );
		test::expectEqual( text::english( "eine Datei: 5 %" ), "a file: 5 %" );
		test::expectEqual( text::english( "Host x not found" ), "Host x not found" );
		test::expectEqual( text::english( "" ), "" );
		text::setTexts( {} );
		test::expectEqual( text::english( "eine Datei" ), "eine Datei" );
	} );

	const test::Registrar matching( "interface: the system's language finds its translation", [] {
		std::vector<text::Language> available;
		for ( const char* code : { "en", "de", "no", "pt", "pt-BR", "zh-Hans", "zh-Hant" } )
		{
			available.push_back( { .code = code, .name = {}, .english = {} } );
		}
		const auto match = [&]( const std::vector<std::string>& wanted ) { return text::match( wanted, available ); };
		test::expectEqual( match( { "pt_BR.UTF-8" } ), "pt-BR" );
		test::expectEqual( match( { "pt_PT@euro" } ), "pt" );
		test::expectEqual( match( { "de-AT" } ), "de" );
		test::expectEqual( match( { "nb-NO" } ), "no" );
		test::expectEqual( match( { "zh_TW" } ), "zh-Hant" );
		test::expectEqual( match( { "zh-Hans-HK" } ), "zh-Hans" );
		test::expectEqual( match( { "zh" } ), "zh-Hans" );
		test::expectEqual( match( { "tlh", "de" } ), "de" );
		test::expectEqual( match( { "en-GB", "de" } ), "en" );
		test::expectEqual( match( {} ), "en" );
	} );

	const test::Registrar own_files( "interface: a file of the user's adds a language, and only what fits is taken", [] {
		const OwnFiles home( "interface" );
		std::ofstream( OwnFiles::folder() / "tlh.json" ) << R"({"name":"tlhIngan Hol","english":"Klingon","texts":{"Close":"SoQmoH","Hold {}":"{} yI'uch {}","Lookups":"<img src=x>"}})";
		std::ofstream( OwnFiles::folder() / "xx.json" ) << "not JSON";
		std::ofstream( OwnFiles::folder() / "en.json" ) << R"({"texts":{"Close":"Shut"}})";
		const auto all = text::languages();
		test::expect( all.front().code == "en" && all.front().name == "English" );
		const auto klingon = std::ranges::find( all, std::string_view( "tlh" ), &text::Language::code );
		test::expect( klingon != all.end() && klingon->name == "tlhIngan Hol" );
		test::expect( std::ranges::find( all, std::string_view( "xx" ), &text::Language::code ) == all.end() );
		test::expectEqual( text::use( "tlh" ), "tlh" );
		test::expectEqual( text::tr( "Close" ), "SoQmoH" );
		test::expectEqual( text::tr( "Hold {}", 1 ), "Hold 1" );
		test::expectEqual( text::known( "Lookups" ).shown(), "Lookups" );
		// A language that is gone, and a way out of the folder.
		test::expectEqual( text::use( "xx" ), "en" );
		test::expectEqual( text::use( "../interface/tlh" ), "en" );
		test::expectEqual( text::tr( "Close" ), "Close" );
	} );

	// tools/interface.py checks more; this is what the programs make of the files.
	const test::Registrar built_in( "interface: every translation built in is a whole file whose texts fit", [] {
		const OwnFiles home( "interface-builtin" );
		const auto     all = text::languages();
		test::expect( all.size() > 1 );
		for ( const text::Language& language : all )
		{
			if ( language.code == "en" )
			{
				continue;
			}
			std::ifstream in( std::filesystem::path( LEXIGLANCE_INTERFACE ) / ( language.code + ".json" ), std::ios::binary );
			const auto    document = lg::json::Document::parse( std::string( std::istreambuf_iterator<char>( in ), {} ) );
			if ( !document )
			{
				test::report( std::format( "{}: {}", language.code, document.error().message ), std::source_location::current() );
				continue;
			}
			test::expectEqual( document->root()["name"].asString(), language.name );
			test::expectEqual( text::use( language.code ), language.code );
			for ( const lg::json::Member& entry : document->root()["texts"].members() )
			{
				if ( !text::fits( entry.key, entry.value.asString() ) || text::known( entry.key ).shown() != entry.value.asString() )
				{
					test::report( std::format( "{}: \"{}\" is \"{}\"", language.code, entry.key, entry.value.asString() ), std::source_location::current() );
				}
			}
		}
	} );

} // namespace
