#include "../src/platform/PopupPlacement.h"
#include "Test.h"

namespace
{

	namespace test = lexiglance::test;
	using lexiglance::config::PopupPlacement;
	using lexiglance::platform::placePopup;
	using lexiglance::platform::Rect;

	constexpr Rect screen{ .x = 0, .y = 0, .width = 1280, .height = 720 };

	bool covers( const Rect& popup, const Rect& text )
	{
		return popup.x < text.x + text.width && text.x < popup.x + popup.width && popup.y < text.y + text.height && text.y < popup.y + popup.height;
	}

	bool inside( const Rect& popup )
	{
		return popup.x >= 0 && popup.y >= 0 && popup.x + popup.width <= screen.width && popup.y + popup.height <= screen.height;
	}

	const test::Registrar placement_sides( "the popup goes on the side of the word asked for, else on the other", [] {
		const auto at = []( int y, PopupPlacement side ) { return placePopup( { .x = 600, .y = y, .width = 80, .height = 30 }, screen, { .width = 400, .height = 250 }, { .x = 0, .y = 10 }, side ); };
		test::expectEqual( at( 100, PopupPlacement::BelowText ).y, 140 );
		test::expectEqual( at( 600, PopupPlacement::BelowText ).y, 340 );
		test::expectEqual( at( 600, PopupPlacement::AboveText ).y, 340 );
		test::expectEqual( at( 100, PopupPlacement::AboveText ).y, 140 );
		test::expectEqual( at( 600, PopupPlacement::AboveText ).height, 250 );
	} );

	const test::Registrar placement_uncovered( "the popup never covers the word where neither side has room for all of it", [] {
		// 250 px high at 150 % on a screen of 720: words in the middle have less above and below them.
		for ( const auto side : { PopupPlacement::BelowText, PopupPlacement::AboveText } )
		{
			for ( int y = 0; y <= 690; y += 10 )
			{
				const Rect word{ .x = 1200, .y = y, .width = 80, .height = 30 };
				const Rect popup = placePopup( word, screen, { .width = 600, .height = 375 }, { .x = 0, .y = 15 }, side );
				test::expect( !covers( popup, word ) && inside( popup ) && popup.height >= 300 );
			}
		}
	} );

	const test::Registrar placement_beside( "the popup goes beside a line of vertical text as high as the screen", [] {
		for ( const int x : { 20, 1200 } )
		{
			const Rect line{ .x = x, .y = 10, .width = 40, .height = 700 };
			const Rect popup = placePopup( line, screen, { .width = 400, .height = 250 }, { .x = 0, .y = 10 }, PopupPlacement::BelowText );
			test::expect( !covers( popup, line ) && inside( popup ) );
			test::expectEqual( popup.height, 250 );
		}
	} );

} // namespace
