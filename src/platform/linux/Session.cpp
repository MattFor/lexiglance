#include "Session.h"

#include <cstdlib>
#include <mutex>
#include <string_view>
#include <utility>

namespace lexiglance::platform
{

	namespace
	{

		std::string_view environment( const char* name )
		{
			const char* value = std::getenv( name );
			return value != nullptr ? std::string_view( value ) : std::string_view();
		}

		std::mutex  problem_mutex;
		std::string native_problem;

	} // namespace

	Session currentSession()
	{
		Session session;
		session.forced_x11 = environment( "LEXIGLANCE_BACKEND" ) == "x11";
		if ( environment( "WAYLAND_DISPLAY" ).empty() )
		{
			return session;
		}
		session.hyprland = !environment( "HYPRLAND_INSTANCE_SIGNATURE" ).empty();
		// XDG_CURRENT_DESKTOP is a list ("ubuntu:GNOME"); its last entry names the desktop.
		std::string_view desktop = environment( "XDG_CURRENT_DESKTOP" );
		if ( const auto colon = desktop.rfind( ':' ); colon != std::string_view::npos )
		{
			desktop.remove_prefix( colon + 1 );
		}
		session.wayland = session.hyprland ? "Hyprland" : !environment( "SWAYSOCK" ).empty() ? "sway"
		                                        : desktop.empty()                            ? "an unknown desktop"
		                                                                                     : std::string( desktop );
		const std::scoped_lock lock( problem_mutex );
		session.native_problem = native_problem;
		return session;
	}

	void noteNativeProblem( std::string problem )
	{
		const std::scoped_lock lock( problem_mutex );
		native_problem = std::move( problem );
	}

} // namespace lexiglance::platform
