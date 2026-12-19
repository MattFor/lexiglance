#ifndef LEXIGLANCE_PLATFORM_LINUX_WAYLAND_HYPRLANDIPC_H
#define LEXIGLANCE_PLATFORM_LINUX_WAYLAND_HYPRLANDIPC_H

#include <lexiglance/platform/Platform.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Hyprland's two sockets: requests (hyprctl's) and events. Every request opens a connection of its own, so any thread
// may make one.
namespace lexiglance::platform::hyprland
{

	struct Client
	{
		std::uint64_t address = 0;
		std::uint32_t pid     = 0;
		std::string   klass;
		// Logical pixels, as the pointer.
		Rect rect;
		int  workspace  = 0;
		bool floating   = false;
		bool fullscreen = false;
		bool xwayland   = false;
		// 0 for the window with the keyboard, then in the order the others had it.
		int focus = 0;
	};

	struct Monitor
	{
		std::string name;
		// Logical pixels.
		Rect   rect;
		double scale     = 1.0;
		int    workspace = 0;
		int    special   = 0;
		bool   focused   = false;
	};

	// One request ("cursorpos", "j/clients", "eval ..."); nullopt when Hyprland does not answer.
	[[nodiscard]] std::optional<std::string> request( std::string_view command );

	// The event socket, non-blocking; -1 when it cannot be opened.
	[[nodiscard]] int connectEvents();

	[[nodiscard]] std::optional<Point> cursor();
	[[nodiscard]] std::vector<Client>  clients();
	[[nodiscard]] std::vector<Monitor> monitors();

} // namespace lexiglance::platform::hyprland

#endif // LEXIGLANCE_PLATFORM_LINUX_WAYLAND_HYPRLANDIPC_H
