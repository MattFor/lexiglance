#include <lexiglance/platform/Platform.h>

#ifdef LEXIGLANCE_PLATFORM_X11
	#include "linux/Session.h"
	#include "linux/X11Backend.h"
#endif
#ifdef LEXIGLANCE_HAVE_WAYLAND
	#include "linux/wayland/WaylandBackend.h"

	#include <lexiglance/core/Log.h>
#endif
#ifdef LEXIGLANCE_PLATFORM_WINDOWS
	#include "windows/WindowsBackend.h"
#endif
#ifdef LEXIGLANCE_PLATFORM_MACOS
	#include "macos/MacBackend.h"
#endif

namespace lexiglance::platform
{

	Result<std::unique_ptr<Backend>> createBackend()
	{
#ifdef LEXIGLANCE_PLATFORM_X11
		const Session session = currentSession();
	#ifdef LEXIGLANCE_HAVE_WAYLAND
		if ( session.hyprland && !session.forced_x11 )
		{
			auto native = createWaylandBackend();
			if ( native )
			{
				return native;
			}
			log::warn( "the native Wayland backend can't start ({}); using X11 through XWayland", native.error().message );
			noteNativeProblem( native.error().message );
		}
	#else
		if ( session.hyprland )
		{
			noteNativeProblem( text::both( "this build has none (it was made without wayland-client)" ) );
		}
	#endif
		return createX11Backend();
#elifdef LEXIGLANCE_PLATFORM_WINDOWS
		return createWindowsBackend();
#elifdef LEXIGLANCE_PLATFORM_MACOS
		return createMacBackend();
#else
		return fail( "this platform has no desktop integration yet (see docs/porting.md)" );
#endif
	}

	render::HighlightLook lookFor( const config::PopupSettings& popup ) noexcept
	{
		render::HighlightShape shape = render::HighlightShape::Underline;
		switch ( popup.highlight_style )
		{
			case config::HighlightStyle::Underline:
				shape = render::HighlightShape::Underline;
				break;
			case config::HighlightStyle::Outline:
				shape = render::HighlightShape::Outline;
				break;
			case config::HighlightStyle::Fill:
				shape = render::HighlightShape::Fill;
				break;
			case config::HighlightStyle::DoubleUnderline:
				shape = render::HighlightShape::DoubleUnderline;
				break;
			case config::HighlightStyle::DottedUnderline:
				shape = render::HighlightShape::DottedUnderline;
				break;
			case config::HighlightStyle::WavyUnderline:
				shape = render::HighlightShape::WavyUnderline;
				break;
			case config::HighlightStyle::Brackets:
				shape = render::HighlightShape::Brackets;
				break;
		}
		return { .shape = shape, .thickness = popup.highlight_thickness, .radius = popup.highlight_radius, .padding_x = popup.highlight_padding_x, .padding_y = popup.highlight_padding_y };
	}

} // namespace lexiglance::platform
