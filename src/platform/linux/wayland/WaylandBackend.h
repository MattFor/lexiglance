#ifndef LEXIGLANCE_PLATFORM_LINUX_WAYLAND_WAYLANDBACKEND_H
#define LEXIGLANCE_PLATFORM_LINUX_WAYLAND_WAYLANDBACKEND_H

#include <lexiglance/platform/Platform.h>

namespace lexiglance::platform
{

	// Native Wayland on Hyprland: keys through Hyprland binds to its global shortcuts, the pointer and windows from its
	// request socket, popups on the layer shell.
	[[nodiscard]] Result<std::unique_ptr<Backend>> createWaylandBackend();

} // namespace lexiglance::platform

#endif // LEXIGLANCE_PLATFORM_LINUX_WAYLAND_WAYLANDBACKEND_H
