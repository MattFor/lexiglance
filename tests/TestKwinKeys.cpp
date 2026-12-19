#include "../src/platform/linux/KwinKeys.h"
#include "Test.h"

#include <cstddef>
#include <string>

namespace
{

	namespace test = lexiglance::test;
	using lexiglance::config::Key;
	using lexiglance::config::KeyChord;
	using lexiglance::platform::KwinEavesdrop;
	using lexiglance::platform::kwinTakesWheel;
	using lexiglance::platform::parseKwinrc;
	using lexiglance::platform::withheldKeys;

	const KeyChord super_alt{ { Key::SuperL, Key::SuperR }, { Key::AltL } };

	const test::Registrar kwinrc_default( "kwinrc without the setting is KWin's default", [] {
		const KwinEavesdrop kwin = parseKwinrc( "[Desktops]\nNumber=1\n\n[Xwayland]\nScale=1.5\n" );
		test::expectEqual( kwin.mode, std::string( "Combinations" ) );
		test::expect( !kwin.mouse );
	} );

	const test::Registrar kwinrc_set( "kwinrc's Xwayland group is read, other groups are not", [] {
		const KwinEavesdrop kwin = parseKwinrc( "[Other]\nXwaylandEavesdrops=All\r\n[Xwayland]\r\nXwaylandEavesdrops=None\r\nXwaylandEavesdropsMouse=true\r\n[Next]\nXwaylandEavesdropsMouse=false" );
		test::expectEqual( kwin.mode, std::string( "None" ) );
		test::expect( kwin.mouse );
	} );

	const test::Registrar kwin_default_chord( "the default trigger and sentence key pass KWin's default", [] {
		test::expect( withheldKeys( {}, super_alt, { Key::ShiftL } ).empty() );
		test::expect( withheldKeys( { .mode = "Modifiers", .mouse = false }, super_alt, { Key::ShiftL } ).empty() );
	} );

	const test::Registrar kwin_none( "KWin set to pass nothing withholds every group", [] {
		test::expectEqual( withheldKeys( { .mode = "None", .mouse = true }, super_alt, { Key::ShiftL } ).size(), std::size_t{ 3 } );
	} );

	const test::Registrar kwin_buttons( "KWin passes side buttons only when asked, the others never", [] {
		const KeyChord chord{ { Key::SuperL }, { Key::MouseMiddle } };
		test::expectEqual( withheldKeys( { .mode = "All", .mouse = true }, chord, {} ).size(), std::size_t{ 1 } );
		const KeyChord side{ { Key::AltL }, { Key::MouseBack } };
		test::expectEqual( withheldKeys( {}, side, {} ).size(), std::size_t{ 1 } );
		test::expect( withheldKeys( { .mode = "Combinations", .mouse = true }, side, {} ).empty() );
	} );

	const test::Registrar kwin_space( "Space passes with a modifier in the chord, except in Modifiers mode", [] {
		test::expect( withheldKeys( {}, { { Key::AltL }, { Key::Space } }, {} ).empty() );
		test::expectEqual( withheldKeys( {}, { { Key::ShiftL }, { Key::Space } }, {} ).size(), std::size_t{ 1 } );
		test::expectEqual( withheldKeys( { .mode = "Modifiers", .mouse = false }, { { Key::AltL }, { Key::Space } }, {} ).size(), std::size_t{ 1 } );
		// One key of a group is enough.
		test::expect( withheldKeys( {}, { { Key::SuperL }, { Key::MouseMiddle, Key::F9 } }, {} ).empty() );
	} );

	const test::Registrar kwin_wheel( "KWin takes the wheel while Meta and Alt alone are held", [] {
		test::expect( kwinTakesWheel( super_alt ) );
		test::expect( kwinTakesWheel( { { Key::AltR }, { Key::SuperR } } ) );
		test::expect( !kwinTakesWheel( { { Key::ControlL }, { Key::AltL } } ) );
		test::expect( !kwinTakesWheel( { { Key::SuperL }, { Key::AltL }, { Key::ShiftL } } ) );
		test::expect( !kwinTakesWheel( { { Key::SuperL } } ) );
	} );

} // namespace
