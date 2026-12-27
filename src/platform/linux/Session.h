#ifndef LEXIGLANCE_PLATFORM_LINUX_SESSION_H
#define LEXIGLANCE_PLATFORM_LINUX_SESSION_H

#include <lexiglance/core/Text.h>

#include <string>

namespace lexiglance::platform
{

	// The desktop session the daemon runs in, from the environment the session manager sets.
	struct Session
	{
		// The Wayland desktop ("Hyprland", "GNOME", "KDE", "sway", ...); empty on an X11 session.
		std::string wayland;
		bool        hyprland = false;
		// LEXIGLANCE_BACKEND=x11: the X11 backend through XWayland even where a native one exists.
		bool forced_x11 = false;
		// Why the native Wayland backend is not running, when it was tried and failed.
		text::Both native_problem;
	};

	[[nodiscard]] Session currentSession();

	// Remembers why the native Wayland backend could not start, for the health check of the X11 one.
	void noteNativeProblem( text::Both problem );

} // namespace lexiglance::platform

#endif // LEXIGLANCE_PLATFORM_LINUX_SESSION_H
