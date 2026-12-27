#include "../src/platform/linux/AskAgain.h"
#include "../src/platform/linux/LinkedText.h"
#include "Test.h"

#include <chrono>
#include <format>
#include <optional>
#include <string>

namespace
{

	namespace test = lexiglance::test;
	using Text     = lexiglance::platform::LinkedText<char>;

	// Which characters of which elements a part of the text comes from: "p5+2" for two of p from the fifth on.
	std::string from( const Text& text, int first, int length )
	{
		std::string out;
		for ( const auto& piece : cut( text.pieces(), first, length ) )
		{
			out += std::format( "{}{}{}+{}", out.empty() ? "" : " ", piece.element, piece.start, piece.length );
		}
		return out;
	}

	// Firefox gives its window for the first hit tests in a new page.
	const test::Registrar asked_again( "an application that has no answer yet is asked again, for a while", [] {
		using namespace std::chrono_literals;
		const auto now   = std::chrono::steady_clock::now();
		int        asked = 0;
		const auto ask   = [&] { return ++asked < 3 ? std::string( "window" ) : std::string( "paragraph" ); };
		const auto real  = []( const std::string& answer ) { return answer != "window"; };
		test::expectEqual( lexiglance::platform::askAgain( ask, real, now + 1h ), std::string( "paragraph" ) );
		test::expectEqual( asked, 3 );
		test::expectEqual( lexiglance::platform::askAgain( ask, real, now + 1h ), std::string( "paragraph" ) );
		test::expectEqual( asked, 4 );
		asked = 0;
		test::expectEqual( lexiglance::platform::askAgain( ask, real, now ), std::string( "window" ) );
		test::expectEqual( asked, 1 );
	} );

	const test::Registrar linked_text( "a sentence from accessibility has the text of its links, and knows where each character is", [] {
		Text text( []( char, int at ) { return std::optional<Text::Link>( at == 6 ? Text::Link{ .element = 'a', .text = "콩나물" } : Text::Link{ .element = 'b', .text = "소고기" } ); }, 8 );
		text.addOpened( 'p', "지은 밥에 \uFFFC와 \uFFFC를 넣어", 0 );
		test::expectEqual( text.text(), std::string( "지은 밥에 콩나물와 소고기를 넣어" ) );
		test::expectEqual( from( text, 0, 5 ), std::string( "p0+5" ) );
		// 콩나물와 is the link and the character after its U+FFFC.
		test::expectEqual( from( text, 6, 4 ), std::string( "a0+3 p7+1" ) );
		test::expectEqual( from( text, 12, 2 ), std::string( "b1+2" ) );
		test::expectEqual( from( text, 14, 1 ), std::string( "p10+1" ) );
	} );

	const test::Registrar linked_text_bounds( "links in links are read to a depth, a number of them, and images stay", [] {
		int  asked = 0;
		Text nested( [&]( char element, int ) { ++asked; return std::optional<Text::Link>( { .element = static_cast<char>( element + 1 ), .text = "x\uFFFC" } ); }, 100 );
		nested.addOpened( 'a', "\uFFFC", 0 );
		test::expectEqual( nested.text(), std::string( "xxxx\uFFFC" ) );
		test::expectEqual( asked, 4 );

		Text many( []( char, int ) { return std::optional<Text::Link>( { .element = 'l', .text = "x" } ); }, 2 );
		many.addOpened( 'p', "\uFFFC\uFFFC\uFFFC.", 3 );
		test::expectEqual( many.text(), std::string( "xx\uFFFC." ) );
		test::expectEqual( from( many, 0, 4 ), std::string( "l0+1 l0+1 p5+2" ) );

		Text image( []( char, int ) { return std::optional<Text::Link>(); }, 2 );
		image.addOpened( 'p', "그림 \uFFFC 뒤", 0 );
		test::expectEqual( image.text(), std::string( "그림 \uFFFC 뒤" ) );
		test::expectEqual( from( image, 0, 9 ), std::string( "p0+6" ) );
	} );

} // namespace
