#include "FuzzFile.h"

#include <lexiglance/core/Log.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/language/Addon.h>
#include <lexiglance/language/Language.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <vector>

namespace addon = lexiglance::lang::addon;
namespace fs    = std::filesystem;
namespace paths = lexiglance::paths;

namespace
{

	void require( bool held )
	{
		if ( !held )
		{
			__builtin_trap();
		}
	}

	// Passes for an OCR model.
	constexpr std::string_view content = "\x08\x07\x0A\x09"
										 "character";

	// A home of its own, with files in it that no add-on may delete or replace.
	std::vector<fs::path> prepare()
	{
		const auto home = lexiglance::fuzz::file( "-home" );
		fs::remove_all( home );
		::setenv( "LEXIGLANCE_HOME", home.c_str(), 1 );
		lexiglance::log::setLevel( lexiglance::log::Level::Off );
		std::vector<fs::path> files{
			paths::dictionariesDir() / "mine.lgd",
			paths::ocrDir() / "paddle" / "det.onnx",
			paths::ocrDir() / "paddle" / "rec.onnx",
			paths::ocrDir() / "paddle" / lexiglance::lang::findLanguage( "ko" )->ocrModels().paddleFile(),
			paths::ocrDir() / "best" / "jpn.traineddata",
			paths::translationDir() / lexiglance::lang::findLanguage( "ja" )->translationModel().directory() / "mine.txt",
			paths::translationDir() / "llm" / "mine.gguf",
			paths::translationDir() / "llama.cpp" / "server",
		};
		for ( const fs::path& file : files )
		{
			fs::create_directories( file.parent_path() );
			std::ofstream( file ) << content;
		}
		return files;
	}

} // namespace

// A language add-on that somebody shares: read, installed, shared, installed again from that, and removed.
extern "C" int LLVMFuzzerTestOneInput( const std::uint8_t* data, std::size_t size )
{
	static const auto kept   = prepare();
	const auto        source = lexiglance::fuzz::writeZip( data, size );
	const auto        shared = lexiglance::fuzz::file( ".shared.zip" );
	bool              ready  = false;
	for ( const fs::path& file : { source, shared } )
	{
		if ( file == shared && !ready )
		{
			break;
		}
		auto opened = addon::Addon::open( file );
		require( opened.has_value() || file == source );
		if ( !opened )
		{
			( void )addon::holdsLanguage( file );
			break;
		}
		( void )addon::describe( opened->contents() );
		require( opened->install().has_value() );
		// Nothing is installed that is not used then.
		const auto own = lexiglance::lang::ownLanguages();
		require( own.size() == 1 && own.front().problem.empty() );
		ready = addon::share( own.front(), shared, true, true ).has_value();
		require( ready );
	}
	fs::remove_all( paths::addonDictionariesDir() );
	while ( !lexiglance::lang::ownLanguages().empty() )
	{
		require( addon::remove( lexiglance::lang::ownLanguages().front() ).has_value() );
	}
	require( std::ranges::all_of( kept, []( const fs::path& file ) { return fs::file_size( file ) == content.size(); } ) );
	return 0;
}
