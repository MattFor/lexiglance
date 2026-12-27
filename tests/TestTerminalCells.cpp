#include "../src/platform/linux/TerminalCells.h"
#include "Test.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace
{

	namespace test = lexiglance::test;
	namespace utf8 = lexiglance::utf8;
	using lexiglance::platform::cellStarts;
	using lexiglance::platform::characterAt;

	// What a pointer on each cell of a row reads: the character there, a dot for each further cell it fills.
	std::string read( std::string_view row )
	{
		const auto  starts = cellStarts( row );
		const auto  text   = utf8::toUtf32( row );
		std::string out;
		int         before = -1;
		for ( int cell = 0; cell < starts.back(); ++cell )
		{
			const int at = characterAt( starts, cell );
			if ( at == before )
			{
				out += '.';
			}
			else
			{
				utf8::append( out, text.at( static_cast<std::size_t>( at ) ) );
			}
			before = at;
		}
		return out;
	}

	const test::Registrar terminal_wide( "a pointer in a terminal reads the character drawn there, not the one that many characters in", [] {
		test::expectEqual( read( "어제 친구와 함께" ), std::string( "어.제. 친.구.와. 함.께." ) );
		test::expectEqual( read( "the 食べた 😀 ｱ" ), std::string( "the 食.べ.た. 😀. ｱ" ) );
		test::expectEqual( read( "Вчера мы" ), std::string( "Вчера мы" ) );
		// 친구 is on cells 5 to 8.
		test::expect( cellStarts( "어제 친구와 함께" ) == std::vector<int>{ 0, 2, 4, 5, 7, 9, 11, 12, 14, 16 } );
	} );

	const test::Registrar terminal_marks( "combining marks fill no cell of a terminal, and a tab runs to the next stop", [] {
		test::expectEqual( read( "re\u0301sume\u0301 友" ), std::string( "resume 友." ) );
		test::expectEqual( read( "\u1112\u1161\u11ab x" ), std::string( "\u1112. x" ) );
		test::expect( cellStarts( "ab\t日\tc" ) == std::vector<int>{ 0, 1, 2, 8, 10, 16, 17 } );
	} );

	const test::Registrar terminal_ends( "cells outside a terminal's row give its first and last character", [] {
		const auto starts = cellStarts( "日本\n" );
		test::expectEqual( characterAt( starts, -1 ), 0 );
		test::expectEqual( characterAt( starts, 4 ), 2 );
		test::expectEqual( characterAt( starts, 40 ), 2 );
	} );

} // namespace
