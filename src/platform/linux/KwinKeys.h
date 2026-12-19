#ifndef LEXIGLANCE_PLATFORM_LINUX_KWINKEYS_H
#define LEXIGLANCE_PLATFORM_LINUX_KWINKEYS_H

#include <lexiglance/config/Keys.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace lexiglance::platform
{

	// What KWin passes on to X11 programs while a native Wayland window has the keyboard: System Settings, Legacy X11 App
	// Support ("XwaylandEavesdrops" and "XwaylandEavesdropsMouse" in kwinrc's [Xwayland] group).
	struct KwinEavesdrop
	{
		// None, Modifiers (every key but characters), Combinations (also characters with Ctrl, Alt or Meta held), All.
		std::string mode  = "Combinations";
		bool        mouse = false;
	};

	[[nodiscard]] inline KwinEavesdrop parseKwinrc( std::string_view text )
	{
		KwinEavesdrop result;
		bool          group = false;
		while ( !text.empty() )
		{
			const auto       end  = text.find( '\n' );
			std::string_view line = text.substr( 0, end );
			text.remove_prefix( end == std::string_view::npos ? text.size() : end + 1 );
			if ( line.ends_with( '\r' ) )
			{
				line.remove_suffix( 1 );
			}
			if ( line.starts_with( '[' ) )
			{
				group = line == "[Xwayland]";
				continue;
			}
			const auto equals = line.find( '=' );
			if ( !group || equals == std::string_view::npos )
			{
				continue;
			}
			const std::string_view key   = line.substr( 0, equals );
			const std::string_view value = line.substr( equals + 1 );
			if ( key == "XwaylandEavesdrops" )
			{
				result.mode = value;
			}
			else if ( key == "XwaylandEavesdropsMouse" )
			{
				result.mouse = value == "true";
			}
		}
		return result;
	}

	// The groups of the chord, and `extra`, of which KWin passes no key to X11 programs over native windows: there the
	// trigger (or the sentence key) can't be seen. KWin never passes the left, middle and right buttons.
	[[nodiscard]] inline std::vector<config::KeyGroup> withheldKeys( const KwinEavesdrop& kwin, const config::KeyChord& chord, const config::KeyGroup& extra )
	{
		using config::Key;
		const bool modifier = std::ranges::any_of( chord, []( const config::KeyGroup& group ) {
			return std::ranges::any_of( group, []( Key key ) { return key >= Key::ControlL && key <= Key::SuperR; } );
		} );
		// ponytail: Combinations passes Space only once Ctrl, Alt or Super is down; the order the chord is pressed in isn't checked.
		const bool space = kwin.mode == "All" || ( kwin.mode != "Modifiers" && modifier );
		const auto kept  = [&]( Key key ) {
			return kwin.mode == "None" || key == Key::MouseLeft || key == Key::MouseMiddle || key == Key::MouseRight || ( ( key == Key::MouseBack || key == Key::MouseForward ) && !kwin.mouse ) ||
			       ( key == Key::Space && !space );
		};
		std::vector<config::KeyGroup> withheld;
		for ( const config::KeyGroup& group : chord )
		{
			if ( !group.empty() && std::ranges::all_of( group, kept ) )
			{
				withheld.push_back( group );
			}
		}
		if ( !extra.empty() && std::ranges::all_of( extra, kept ) )
		{
			withheld.push_back( extra );
		}
		return withheld;
	}

	// KWin switches the virtual desktop with the wheel while Meta and Alt, and no other modifier, are held, and gives the
	// turn to nobody else: a trigger of these keys can't change the length with the wheel.
	[[nodiscard]] inline bool kwinTakesWheel( const config::KeyChord& chord )
	{
		using config::Key;
		const auto holds = [&]( Key left, Key right ) {
			return std::ranges::any_of( chord, [&]( const config::KeyGroup& group ) { return std::ranges::any_of( group, [&]( Key key ) { return key == left || key == right; } ); } );
		};
		return holds( Key::SuperL, Key::SuperR ) && holds( Key::AltL, Key::AltR ) && !holds( Key::ControlL, Key::ControlR ) && !holds( Key::ShiftL, Key::ShiftR );
	}

} // namespace lexiglance::platform

#endif // LEXIGLANCE_PLATFORM_LINUX_KWINKEYS_H
