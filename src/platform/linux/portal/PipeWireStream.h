#ifndef LEXIGLANCE_PLATFORM_LINUX_PORTAL_PIPEWIRESTREAM_H
#define LEXIGLANCE_PLATFORM_LINUX_PORTAL_PIPEWIRESTREAM_H

#include <lexiglance/platform/Platform.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lexiglance::platform
{

	// A screen cast's frames and pointer position, from the PipeWire node the ScreenCast portal hands out. libpipewire is
	// loaded only when a cast starts, from the system: a desktop without PipeWire simply has no cast. Frames are kept in
	// memory, the newest one only.
	class PipeWireStream
	{
	public:
		virtual ~PipeWireStream() = default;

		// The pointer in the stream's pixels; nullopt until the first position arrived.
		[[nodiscard]] virtual std::optional<Point> cursor() const = 0;

		// The stream's size in pixels; empty until its format is agreed.
		[[nodiscard]] virtual Rect size() const = 0;

		// Waits up to `timeout` for the first frame.
		[[nodiscard]] virtual bool waitFrame( std::chrono::milliseconds timeout ) const = 0;

		// `region` of the newest frame (stream pixels), resampled to width x height, RGB row by row; empty without one.
		[[nodiscard]] virtual std::vector<std::uint8_t> read( const Rect& region, int width, int height ) const = 0;
	};

	// Whether libpipewire can be loaded; empty when it can, else why not.
	[[nodiscard]] std::string pipeWireProblem();

	// Takes `fd`, the PipeWire connection the portal opened. `changed` runs on PipeWire's thread on the first frame and on
	// every move of the pointer.
	[[nodiscard]] Result<std::unique_ptr<PipeWireStream>> openPipeWireStream( int fd, std::uint32_t node, std::function<void()> changed );

} // namespace lexiglance::platform

#endif // LEXIGLANCE_PLATFORM_LINUX_PORTAL_PIPEWIRESTREAM_H
