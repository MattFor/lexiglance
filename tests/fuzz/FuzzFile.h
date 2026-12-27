#ifndef LEXIGLANCE_TESTS_FUZZ_FUZZFILE_H
#define LEXIGLANCE_TESTS_FUZZ_FUZZFILE_H

#include <lexiglance/core/Zip.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>

#include <unistd.h>

namespace lexiglance::fuzz
{

	inline std::filesystem::path file( const char* extension )
	{
		return std::filesystem::temp_directory_path() / ( "lexiglance-fuzz-" + std::to_string( ::getpid() ) + extension );
	}

	// Writes the input to a per-process file, for the readers that take a path (memory mapped files).
	inline std::filesystem::path write( const std::uint8_t* data, std::size_t size, const char* extension )
	{
		const auto    path = file( extension );
		std::ofstream out( path, std::ios::binary | std::ios::trunc );
		out.write( reinterpret_cast<const char*>( data ), static_cast<std::streamsize>( size ) );
		return path;
	}

	// The input as a zip: itself, or a zip of the files it lists, each a line "FILE name" and what is in it. The checksums of
	// a zip stop a mutated one before anything reads its files.
	inline std::filesystem::path writeZip( const std::uint8_t* data, std::size_t size )
	{
		constexpr std::string_view mark = "FILE ";
		std::string_view           rest( reinterpret_cast<const char*>( data ), size );
		if ( !rest.starts_with( mark ) )
		{
			return write( data, size, ".zip" );
		}
		const auto path = file( ".zip" );
		ZipWriter  writer( path );
		const auto next = [&rest]( std::string_view until ) {
			const auto piece = rest.substr( 0, rest.find( until ) );
			rest.remove_prefix( std::min( piece.size() + 1, rest.size() ) );
			return piece;
		};
		while ( rest.starts_with( mark ) )
		{
			rest.remove_prefix( mark.size() );
			const auto name = next( "\n" );
			( void )writer.add( name, std::as_bytes( std::span( next( "\nFILE " ) ) ) );
		}
		( void )writer.close();
		return path;
	}

} // namespace lexiglance::fuzz

#endif // LEXIGLANCE_TESTS_FUZZ_FUZZFILE_H
