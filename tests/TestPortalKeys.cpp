#include "../src/platform/linux/portal/PortalKeys.h"
#include "Test.h"

#include <cstdint>
#include <vector>

namespace
{

	namespace test = lexiglance::test;
	using lexiglance::platform::PortalKey;

	// Presses (state went true) and releases (false) over a run of steps.
	struct Count
	{
		int presses  = 0;
		int releases = 0;

		void add( const std::vector<bool>& steps )
		{
			for ( const bool held : steps )
			{
				( held ? presses : releases ) += 1;
			}
		}
	};

	const test::Registrar portal_x11_rapid( "portal key over an X11 window, 20 rapid presses", [] {
		// Activated comes about 20 ms after the press over D-Bus, the XI2 release at once: some releases overtake it.
		for ( const std::uint32_t lag : { 10U, 20U, 40U } )
		{
			PortalKey key( true );
			Count     count;
			for ( std::uint32_t i = 0; i < 20; ++i )
			{
				const std::uint32_t down = 1000 + ( i * 60 );
				const std::uint32_t up   = down + 30;
				if ( down + lag < up )
				{
					count.add( key.press( down, true, false ) );
					count.add( key.keyReleased( up ) );
				}
				else
				{
					count.add( key.keyReleased( up ) );
					count.add( key.press( down, true, false ) );
				}
			}
			test::expectEqual( count.presses, 20 );
			test::expectEqual( count.releases, 20 );
			test::expect( !key.held() );
		}
	} );

	const test::Registrar portal_x11_queued( "portal key: both presses before the first release", [] {
		// A busy loop takes the portal's signals before the X events that came in between.
		PortalKey key( true );
		Count     count;
		count.add( key.press( 100, true, false ) );
		count.add( key.press( 160, true, false ) );
		count.add( key.keyReleased( 130 ) );
		test::expect( key.held() );
		count.add( key.keyReleased( 190 ) );
		test::expectEqual( count.presses, 2 );
		test::expectEqual( count.releases, 2 );
		test::expect( !key.held() );
	} );

	const test::Registrar portal_x11_overtaken( "portal key: four releases before four presses", [] {
		// Seen on GNOME: the desktop's signals came in a bunch, after the X server's releases of all four presses.
		PortalKey key( true );
		Count     count;
		for ( const std::uint32_t up : { 1780U, 1850U, 1920U, 1996U } )
		{
			count.add( key.keyReleased( up ) );
		}
		for ( const std::uint32_t down : { 1754U, 1825U, 1898U, 1970U } )
		{
			count.add( key.press( down, true, false ) );
		}
		test::expectEqual( count.presses, 4 );
		test::expectEqual( count.releases, 4 );
		test::expect( !key.held() );
		// The next press is held until its own release.
		count.add( key.press( 2042, true, false ) );
		test::expect( key.held() );
		count.add( key.keyReleased( 2066 ) );
		test::expect( !key.held() );
	} );

	const test::Registrar portal_native_switch( "portal key over a native window switches", [] {
		PortalKey key( true );
		Count     count;
		for ( std::uint32_t i = 0; i < 20; ++i )
		{
			count.add( key.press( 1000 + ( i * 60 ), false, false ) );
			test::expectEqual( key.held(), i % 2 == 0 );
		}
		test::expectEqual( count.presses, 10 );
		test::expectEqual( count.releases, 10 );
		test::expect( !key.held() );
		count.add( key.press( 3000, false, false ) );
		test::expect( key.held() );
	} );

	const test::Registrar portal_native_pulse( "portal sentence key over a native window is a whole press", [] {
		PortalKey key( false );
		Count     count;
		for ( std::uint32_t i = 0; i < 20; ++i )
		{
			count.add( key.press( 1000 + ( i * 60 ), false, false ) );
		}
		test::expectEqual( count.presses, 20 );
		test::expectEqual( count.releases, 20 );
		test::expect( !key.held() );
	} );

	const test::Registrar portal_released_chord( "portal chord with an ordinary key: repeats dropped", [] {
		PortalKey key( true );
		Count     count;
		count.add( key.press( 100, false, true ) );
		for ( std::uint32_t t = 600; t < 900; t += 30 )
		{
			count.add( key.press( t, false, true ) );
		}
		count.add( key.deactivate() );
		// Over an X11 window XI2 and Deactivated both end it.
		count.add( key.press( 1000, true, true ) );
		count.add( key.keyReleased( 1030 ) );
		count.add( key.deactivate() );
		test::expectEqual( count.presses, 2 );
		test::expectEqual( count.releases, 2 );
	} );

	const test::Registrar portal_time_wrap( "portal key across the X server's time wrap", [] {
		PortalKey key( true );
		Count     count;
		count.add( key.keyReleased( 5 ) );
		count.add( key.press( 0xFFFFFFF0U, true, false ) );
		test::expectEqual( count.presses, 1 );
		test::expectEqual( count.releases, 1 );
		// A release older than the press it would end is someone else's.
		count.add( key.press( 100, true, false ) );
		count.add( key.keyReleased( 90 ) );
		test::expect( key.held() );
	} );

	const test::Registrar portal_keyboard_left( "portal key: a native window takes the keyboard while it is held", [] {
		PortalKey key( true );
		Count     count;
		// Held over an X11 window, waiting for XI2: it ends.
		count.add( key.press( 1000, true, false ) );
		count.add( key.keyboardLeft() );
		test::expect( !key.held() );
		// Switched on over a native window, or waiting for Deactivated: it stays.
		count.add( key.press( 2000, false, false ) );
		count.add( key.keyboardLeft() );
		test::expect( key.held() );
		count.add( key.press( 3000, false, false ) );
		count.add( key.press( 4000, true, true ) );
		count.add( key.keyboardLeft() );
		test::expect( key.held() );
		count.add( key.deactivate() );
		test::expectEqual( count.presses, 3 );
		test::expectEqual( count.releases, 3 );
		// The next press over the native window switches it on, as with no press before.
		count.add( key.press( 5000, false, false ) );
		test::expect( key.held() );
	} );

} // namespace
