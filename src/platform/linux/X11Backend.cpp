#include "X11Backend.h"

#ifdef LEXIGLANCE_HAVE_ATSPI
	#include "AtspiCapture.h"
#endif
#include "../Capture.h"
#include "../ocr/OcrCapture.h"
#include "KwinKeys.h"
#include "Session.h"
#include "X11Pixel.h"
#include "X11Screen.h"
#include "portal/Portal.h"
#include "portal/PortalKeys.h"

#include <lexiglance/config/Keys.h>
#include <lexiglance/core/Glob.h>
#include <lexiglance/core/Log.h>
#include <lexiglance/core/Paths.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cairo-xlib.h>
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/shape.h>
#include <X11/keysym.h>

namespace lexiglance::platform
{

	namespace
	{

		using Clock = std::chrono::steady_clock;

		// Pointer speed (pixels per second at scale 1) above which nothing is looked up, and how long after slowing
		// down the pointer is looked at again.
		constexpr double fast_pointer = 1500.0;
		constexpr auto   settle_time  = std::chrono::milliseconds( 40 );
		// How long a press waits for the screen cast to show the pointer (GNOME asks the first time).
		constexpr auto cast_wait = std::chrono::seconds( 5 );
		// How often the pointer is looked at for an ignored X11 window while the trigger is held there, or while the cast
		// lingers.
		constexpr auto ignored_poll = std::chrono::milliseconds( 100 );

		int ignoreXErrors( Display* /*display*/, XErrorEvent* event )
		{
			// Windows vanish between queries all the time; the default handler would terminate the daemon.
			log::trace( "X error {} (request {}.{})", static_cast<int>( event->error_code ), static_cast<int>( event->request_code ), static_cast<int>( event->minor_code ) );
			return 0;
		}

		int fatalXError( Display* /*display*/ )
		{
			log::error( "lost the connection to the X server" );
			std::_Exit( 1 );
		}

		std::vector<KeySym> keysymsOf( config::Key key )
		{
			using config::Key;
			switch ( key )
			{
				case Key::ShiftL:
					return { XK_Shift_L };
				case Key::ShiftR:
					return { XK_Shift_R };
				case Key::ControlL:
					return { XK_Control_L };
				case Key::ControlR:
					return { XK_Control_R };
				case Key::AltL:
					return { XK_Alt_L, XK_Meta_L };
				case Key::AltR:
					return { XK_Alt_R, XK_Meta_R, XK_ISO_Level3_Shift };
				case Key::SuperL:
					return { XK_Super_L };
				case Key::SuperR:
					return { XK_Super_R };
				case Key::CapsLock:
					return { XK_Caps_Lock };
				case Key::Menu:
					return { XK_Menu };
				case Key::Space:
					return { XK_space };
				case Key::Tab:
					return { XK_Tab };
				case Key::Escape:
					return { XK_Escape };
				default:
					break;
			}
			if ( key >= Key::F1 && key <= Key::F12 )
			{
				return { static_cast<KeySym>( XK_F1 + ( static_cast<int>( key ) - static_cast<int>( Key::F1 ) ) ) };
			}
			return {};
		}

		// KWin's Legacy X11 App Support, as its settings page saved it.
		KwinEavesdrop readKwinrc()
		{
			const char*                 config = std::getenv( "XDG_CONFIG_HOME" );
			const std::filesystem::path base   = config != nullptr && *config == '/' ? std::filesystem::path( config ) : std::filesystem::path( std::getenv( "HOME" ) != nullptr ? std::getenv( "HOME" ) : "" ) / ".config";
			std::ifstream               file( base / "kwinrc" );
			return parseKwinrc( std::string( std::istreambuf_iterator<char>( file ), {} ) );
		}

		// A key as the portal's shortcut syntax names it: a modifier ("LOGO") or an XKB key name ("Alt_L").
		std::string portalName( config::Key key, bool modifier )
		{
			using config::Key;
			switch ( key )
			{
				case Key::ShiftL:
				case Key::ShiftR:
					return modifier ? "SHIFT" : key == Key::ShiftL ? "Shift_L"
					                                               : "Shift_R";
				case Key::ControlL:
				case Key::ControlR:
					return modifier ? "CTRL" : key == Key::ControlL ? "Control_L"
					                                                : "Control_R";
				case Key::AltL:
				case Key::AltR:
					return modifier ? "ALT" : key == Key::AltL ? "Alt_L"
					                                           : "Alt_R";
				case Key::SuperL:
				case Key::SuperR:
					return modifier ? "LOGO" : key == Key::SuperL ? "Super_L"
					                                              : "Super_R";
				default:
					break;
			}
			if ( modifier || config::isMouseButton( key ) )
			{
				return {};
			}
			const auto  symbols = keysymsOf( key );
			const char* name    = symbols.empty() ? nullptr : XKeysymToString( symbols.front() );
			return name != nullptr ? name : "";
		}

		// A chord (and `extra`, held with it) as one portal shortcut, e.g. "LOGO+Alt_L": every group but the last key is a
		// modifier. Empty when the portal can't express it: a mouse button, or an ordinary key before the last.
		std::string portalTrigger( const config::KeyChord& chord, const config::KeyGroup& extra )
		{
			std::vector<config::Key> keys;
			for ( const config::KeyGroup& group : chord )
			{
				if ( !group.empty() )
				{
					keys.push_back( group.front() );
				}
			}
			if ( !extra.empty() )
			{
				keys.push_back( extra.front() );
			}
			// The ordinary key, if any, goes last.
			std::ranges::stable_partition( keys, [&]( config::Key key ) { return !portalName( key, true ).empty(); } );
			std::string trigger;
			for ( std::size_t i = 0; i < keys.size(); ++i )
			{
				const std::string name = portalName( keys[i], i + 1 < keys.size() );
				if ( name.empty() )
				{
					return {};
				}
				trigger.append( trigger.empty() ? "" : "+" ).append( name );
			}
			return trigger;
		}

		bool modifierKey( KeySym key )
		{
			return IsModifierKey( key );
		}

		// The key a bound shortcut ends in, from the words the desktop gives it ("Press <Super>Alt_L") or the trigger asked
		// for ("LOGO+Alt_L"): the one the compositor keeps from X11 clients.
		KeySym lastKeyOf( std::string_view words )
		{
			const auto at = words.find_last_of( ">+ " );
			words.remove_prefix( at == std::string_view::npos ? 0 : at + 1 );
			return words.empty() ? NoSymbol : XStringToKeysym( std::string( words ).c_str() );
		}

		// Buttons 4 to 7 are the wheel.
		constexpr std::bitset<32> wheel_buttons{ 0xF0 };

		int buttonOf( config::Key key )
		{
			using config::Key;
			switch ( key )
			{
				case Key::MouseLeft:
					return 1;
				case Key::MouseMiddle:
					return 2;
				case Key::MouseRight:
					return 3;
				case Key::MouseBack:
					return 8;
				case Key::MouseForward:
					return 9;
				default:
					return 0;
			}
		}

		struct Atoms
		{
			explicit Atoms( Display* display, int screen ) :
				wm_state( XInternAtom( display, "WM_STATE", False ) ),
				net_wm_pid( XInternAtom( display, "_NET_WM_PID", False ) ),
				net_wm_state( XInternAtom( display, "_NET_WM_STATE", False ) ),
				net_wm_state_fullscreen( XInternAtom( display, "_NET_WM_STATE_FULLSCREEN", False ) ),
				net_wm_window_type( XInternAtom( display, "_NET_WM_WINDOW_TYPE", False ) ),
				net_wm_window_type_popup( XInternAtom( display, "_NET_WM_WINDOW_TYPE_POPUP_MENU", False ) ),
				net_wm_window_type_tooltip( XInternAtom( display, "_NET_WM_WINDOW_TYPE_TOOLTIP", False ) ),
				net_wm_name( XInternAtom( display, "_NET_WM_NAME", False ) ),
				net_active_window( XInternAtom( display, "_NET_ACTIVE_WINDOW", False ) ),
				utf8_string( XInternAtom( display, "UTF8_STRING", False ) ),
				selection_property( XInternAtom( display, "LEXIGLANCE_SELECTION", False ) ),
				xsettings_settings( XInternAtom( display, "_XSETTINGS_SETTINGS", False ) ),
				xsettings_selection( XInternAtom( display, ( "_XSETTINGS_S" + std::to_string( screen ) ).c_str(), False ) ),
				compositor_selection( XInternAtom( display, ( "_NET_WM_CM_S" + std::to_string( screen ) ).c_str(), False ) ),
				clipboard( XInternAtom( display, "CLIPBOARD", False ) ),
				targets( XInternAtom( display, "TARGETS", False ) )
			{
			}

			Atom wm_state;
			Atom net_wm_pid;
			Atom net_wm_state;
			Atom net_wm_state_fullscreen;
			Atom net_wm_window_type;
			Atom net_wm_window_type_popup;
			Atom net_wm_window_type_tooltip;
			Atom net_wm_name;
			Atom net_active_window;
			Atom utf8_string;
			Atom selection_property;
			Atom xsettings_settings;
			Atom xsettings_selection;
			Atom compositor_selection;
			Atom clipboard;
			Atom targets;
		};

		// Reads a window property as raw bytes; empty when absent.
		std::vector<unsigned char> readProperty( Display* display, Window window, Atom property, Atom type, int& format )
		{
			Atom           actual_type = None;
			unsigned long  count       = 0;
			unsigned long  remaining   = 0;
			unsigned char* data        = nullptr;
			format                     = 0;
			if ( XGetWindowProperty( display, window, property, 0, 1L << 20, False, type, &actual_type, &format, &count, &remaining, &data ) != Success || data == nullptr )
			{
				return {};
			}
			const std::size_t          unit = format == 32 ? sizeof( long ) : static_cast<std::size_t>( format / 8 );
			std::vector<unsigned char> bytes( data, data + ( count * unit ) );
			XFree( data );
			return bytes;
		}

		bool containsDark( std::string_view name )
		{
			std::string lower( name );
			std::ranges::transform( lower, lower.begin(), []( char c ) { return c >= 'A' && c <= 'Z' ? static_cast<char>( c - 'A' + 'a' ) : c; } );
			return lower.contains( "dark" );
		}

		struct CairoSurfaceDeleter
		{
			void operator()( cairo_surface_t* surface ) const noexcept
			{
				cairo_surface_destroy( surface );
			}
		};
		using SurfacePtr = std::unique_ptr<cairo_surface_t, CairoSurfaceDeleter>;

		// OCR's screen under GNOME on Wayland: XWayland knows the windows but gives no pixels, the screen cast does.
		class CastScreen final : public ScreenReader
		{
		public:
			CastScreen( std::unique_ptr<ScreenReader> x11, const Portal& portal ) :
				x11_( std::move( x11 ) ),
				portal_( &portal )
			{
			}

			Rect bounds() override
			{
				return x11_->bounds();
			}

			std::optional<Rect> windowRect( std::uint64_t id ) override
			{
				return x11_->windowRect( id );
			}

			std::vector<std::uint8_t> read( const Rect& region ) override
			{
				const std::shared_ptr<PipeWireStream> stream = portal_->stream();
				if ( !stream || !stream->waitFrame( std::chrono::seconds( 1 ) ) )
				{
					return {};
				}
				// One monitor fills the root window; frames are in its device pixels.
				const Rect   root  = x11_->bounds();
				const Rect   frame = stream->size();
				const double sx    = static_cast<double>( frame.width ) / std::max( 1, root.width );
				const double sy    = static_cast<double>( frame.height ) / std::max( 1, root.height );
				const Rect   in{ .x      = static_cast<int>( std::lround( region.x * sx ) ),
				                 .y      = static_cast<int>( std::lround( region.y * sy ) ),
				                 .width  = static_cast<int>( std::lround( region.width * sx ) ),
				                 .height = static_cast<int>( std::lround( region.height * sy ) ) };
				return stream->read( in, region.width, region.height );
			}

		private:
			std::unique_ptr<ScreenReader> x11_;
			const Portal*                 portal_;
		};

		class X11Backend final : public Backend
		{
		public:
			X11Backend() = default;

			~X11Backend() override
			{
				// Its threads hand events to this one: they stop first.
				portal_.reset();
				popup_surface_.reset();
				highlight_surface_.reset();
				if ( display_ != nullptr )
				{
					XCloseDisplay( display_ );
				}
				if ( wake_fd_ >= 0 )
				{
					::close( wake_fd_ );
				}
			}

			X11Backend( const X11Backend& )            = delete;
			X11Backend& operator=( const X11Backend& ) = delete;
			X11Backend( X11Backend&& )                 = delete;
			X11Backend& operator=( X11Backend&& )      = delete;

			[[nodiscard]] std::string_view name() const noexcept override
			{
				return "x11";
			}

			Result<> open()
			{
				const char* name = std::getenv( "DISPLAY" );
				if ( name == nullptr || *name == '\0' )
				{
					return std::getenv( "WAYLAND_DISPLAY" ) != nullptr ? fail( "DISPLAY is not set (native Wayland sessions are not supported yet)" ) : fail( "DISPLAY is not set" );
				}
				// The OCR reader uses a second connection from the capture thread.
				XInitThreads();
				display_ = XOpenDisplay( nullptr );
				if ( display_ == nullptr )
				{
					return fail( "cannot connect to X display {}", name );
				}
				XSetErrorHandler( &ignoreXErrors );
				XSetIOErrorHandler( &fatalXError );

				screen_ = DefaultScreen( display_ );
				root_   = RootWindow( display_, screen_ );
				atoms_  = std::make_unique<Atoms>( display_, screen_ );

				wake_fd_ = ::eventfd( 0, EFD_CLOEXEC | EFD_NONBLOCK );
				if ( wake_fd_ < 0 )
				{
					return fail( "eventfd failed" );
				}

				int event_base = 0;
				int error_base = 0;
				if ( XQueryExtension( display_, "XInputExtension", &xi_opcode_, &event_base, &error_base ) == False )
				{
					return fail( "the X server lacks the XInput extension" );
				}
				int major = 2;
				int minor = 2;
				if ( XIQueryVersion( display_, &major, &minor ) != Success )
				{
					return fail( "XInput 2.2 is required" );
				}
				if ( XFixesQueryExtension( display_, &xfixes_event_, &error_base ) == False )
				{
					return fail( "the X server lacks the XFixes extension" );
				}

				chooseVisual();
				loadDesktopSettings();

				// Helper window: selection transfers land here. Never mapped.
				selection_window_ = XCreateSimpleWindow( display_, root_, -10, -10, 1, 1, 0, 0, 0 );
				return {};
			}

			Result<> start( Events events ) override
			{
				events_ = std::move( events );

				startPortal();
				selectRawEvents();

				XFixesSelectSelectionInput( display_, root_, XA_PRIMARY, XFixesSetSelectionOwnerNotifyMask );
				// A compositor starting or stopping changes how our windows must be made.
				XFixesSelectSelectionInput( display_, root_, atoms_->compositor_selection, XFixesSetSelectionOwnerNotifyMask | XFixesSelectionWindowDestroyNotifyMask | XFixesSelectionClientCloseNotifyMask );
				// PropertyChangeMask: the window manager writes _NET_ACTIVE_WINDOW on the root when the focus moves.
				XSelectInput( display_, root_, StructureNotifyMask | PropertyChangeMask );

				rebuildKeymap();
				syncKeyboard();
				XFlush( display_ );
				return {};
			}

			void run() override
			{
				while ( !quit_.load( std::memory_order_acquire ) )
				{
					runTasks();
					while ( XPending( display_ ) > 0 )
					{
						XEvent event{};
						XNextEvent( display_, &event );
						handle( event );
					}
					XFlush( display_ );

					int timeout = -1;
					if ( scan_pending_ )
					{
						const auto wait = std::chrono::ceil<std::chrono::milliseconds>( scan_deadline_ - Clock::now() ).count();
						timeout         = static_cast<int>( std::max<long long>( 0, wait ) );
					}
					if ( badge_until_ != Clock::time_point{} )
					{
						const auto wait  = std::chrono::ceil<std::chrono::milliseconds>( badge_until_ - Clock::now() ).count();
						const int  badge = static_cast<int>( std::max<long long>( 0, wait ) );
						timeout          = timeout < 0 ? badge : std::min( timeout, badge );
					}
					if ( !deferred_.empty() )
					{
						const auto wait     = std::chrono::ceil<std::chrono::milliseconds>( deferred_until_ - Clock::now() ).count();
						const int  deferred = static_cast<int>( std::max<long long>( 0, wait ) );
						timeout             = timeout < 0 ? deferred : std::min( timeout, deferred );
					}
					if ( cast_until_ != Clock::time_point{} )
					{
						const auto wait   = std::chrono::ceil<std::chrono::milliseconds>( cast_until_ - Clock::now() ).count();
						const int  linger = static_cast<int>( std::max<long long>( 0, wait ) );
						timeout           = timeout < 0 ? linger : std::min( timeout, linger );
					}
					// Held over an ignored window, or lingering after a lookup: the pointer may have moved where XWayland sees
					// no motion, onto or off an ignored window.
					const bool recheck = portal_ && !ignored_.empty() && ( trigger_active_ ? !cast_wanted_ : cast_wanted_ && cast_until_ != Clock::time_point{} );
					if ( recheck )
					{
						const auto poll = static_cast<int>( ignored_poll.count() );
						timeout         = timeout < 0 ? poll : std::min( timeout, poll );
					}

					std::array<pollfd, 2> fds{ { { .fd = ConnectionNumber( display_ ), .events = POLLIN, .revents = 0 }, { .fd = wake_fd_, .events = POLLIN, .revents = 0 } } };
					( void )::poll( fds.data(), fds.size(), timeout );
					if ( ( fds[1].revents & POLLIN ) != 0 )
					{
						std::uint64_t               value   = 0;
						[[maybe_unused]] const auto drained = ::read( wake_fd_, &value, sizeof( value ) );
					}
					if ( scan_pending_ && Clock::now() >= scan_deadline_ )
					{
						scan( false );
					}
					if ( badge_until_ != Clock::time_point{} && Clock::now() >= badge_until_ )
					{
						badge_until_ = {};
						paintPopup();
					}
					if ( cast_until_ != Clock::time_point{} && Clock::now() >= cast_until_ )
					{
						cast_until_ = {};
						updateCast();
					}
					else if ( recheck )
					{
						updateCast();
					}
					if ( !deferred_.empty() && Clock::now() >= deferred_until_ )
					{
						// GNOME's dialog is still up: the wait for the pointer starts once it is answered.
						if ( portal_ && portal_->state().cast_consent == Portal::Consent::Asking )
						{
							deferred_until_ = Clock::now() + cast_wait;
						}
						else
						{
							flushDeferred();
						}
					}
				}
			}

			void quit() override
			{
				quit_.store( true, std::memory_order_release );
				wake();
			}

			void post( Task task ) override
			{
				{
					const std::scoped_lock lock( tasks_mutex_ );
					tasks_.push_back( std::move( task ) );
				}
				wake();
			}

			void configure( const config::Config& config ) override
			{
				if ( auto chord = config::parseChord( config.scan.trigger ) )
				{
					chord_ = std::move( *chord );
				}
				sentence_key_   = config.translation.enabled ? config::extraKey( config.translation.sentence_key, chord_ ) : config::KeyGroup{};
				length_keys_    = config::lengthKeys( config.scan.longer_key, config.scan.shorter_key, chord_, sentence_key_ );
				delay_          = std::chrono::milliseconds( config.scan.delay_ms );
				move_threshold_ = config.scan.move_threshold;
				selection_mode_ = config.scan.selection;
				popup_offset_x_ = config.popup.offset_x;
				popup_offset_y_ = config.popup.offset_y;
				select_button_  = config.popup.select_button == config::MouseButton::Middle ? Button2 : Button3;
				highlight_auto_ = config.popup.highlight_auto;
				wheel_length_   = config.scan.wheel_length;
				wheel_lock_     = config.scan.wheel_lock;
				cast_linger_    = std::chrono::milliseconds( config.scan.cast_linger_ms );
				ignored_        = config.scan.ignored_windows;
				if ( compositor_mode_ != config.popup.compositor )
				{
					compositor_mode_ = config.popup.compositor;
					refreshVisual();
				}
				if ( const auto look = lookFor( config.popup ); look != look_ )
				{
					look_ = look;
					hideHighlight();
				}
				placement_ = config.popup.placement;
				bindPortalShortcuts();
				syncKeyboard();
				// The new chord against the keys held now: a release or press it changes is reported as one.
				if ( !recording_ )
				{
					updateTrigger();
				}
				updateWheelGrab();
			}

			void showPopup( PopupContent content ) override
			{
				if ( !content.image )
				{
					return;
				}
				const Rect before = popup_mapped_ ? popup_rect_ : Rect{};
				watchSource( static_cast<Window>( content.source ), true );
				popup_     = std::move( content );
				scroll_    = 0;
				selecting_ = false;
				select_anchor_.reset();
				select_focus_.reset();
				popup_size_  = render::popupSize( *popup_.image, popup_.style );
				const int  w = popup_size_.width;
				const int  h = popup_size_.height;
				const Rect a = popup_.anchor;

				const Rect monitor = monitorAt( { .x = a.x + ( a.width / 2 ), .y = a.y + ( a.height / 2 ) } );
				const int  gap     = popup_.style.px( popup_offset_y_ );
				int        x       = a.x + popup_.style.px( popup_offset_x_ );
				// The preferred side, the other one when it does not fit there, or as much as fits at the bottom.
				const int  below      = a.y + a.height + gap;
				const int  above      = a.y - gap - h;
				const bool fits_below = below + h <= monitor.y + monitor.height;
				const bool fits_above = above >= monitor.y;
				const int  last       = std::max( monitor.y, monitor.y + monitor.height - h );
				int        y          = 0;
				// The side asked for when the popup fits there, else the other one, else as low as it goes.
				const bool above_first = placement_ == config::PopupPlacement::AboveText;
				if ( above_first ? fits_above : fits_below )
				{
					y = above_first ? above : below;
				}
				else if ( above_first ? fits_below : fits_above )
				{
					y = above_first ? below : above;
				}
				else
				{
					y = last;
				}
				x = std::clamp( x, monitor.x, std::max( monitor.x, monitor.x + monitor.width - w ) );

				ensurePopupWindow();
				XMoveResizeWindow( display_, popup_window_, x, y, static_cast<unsigned>( w ), static_cast<unsigned>( h ) );
				cairo_xlib_surface_set_size( popup_surface_.get(), w, h );
				popup_rect_ = { .x = x, .y = y, .width = w, .height = h };
				if ( !popup_mapped_ )
				{
					XMapRaised( display_, popup_window_ );
					popup_mapped_ = true;
				}
				else
				{
					XRaiseWindow( display_, popup_window_ );
				}
				updateWheelGrab();
				vacate( before );
				publishOverlays();
				paintPopup();
			}

			void hidePopup() override
			{
				watchSource( 0 );
				if ( popup_mapped_ )
				{
					XUnmapWindow( display_, popup_window_ );
					popup_mapped_ = false;
					updateWheelGrab();
					popup_.image.reset();
					vacate( popup_rect_ );
					publishOverlays();
				}
			}

			[[nodiscard]] bool popupVisible() const override
			{
				return popup_mapped_;
			}

			[[nodiscard]] bool pointerOnPopup() override
			{
				return popup_mapped_ && popup_rect_.contains( pointer() );
			}

			void showHighlight( std::span<const Rect> rects, const render::Color& color ) override
			{
				if ( rects.empty() || std::ranges::all_of( rects, &Rect::empty ) )
				{
					return;
				}
				const Rect before = highlight_mapped_ ? highlight_rect_ : Rect{};
				ensureHighlightWindow();
				highlight_color_ = color;
				setHighlightPieces( rects );
				// Underlines take the rows below the text (and the room around it).
				highlight_lines_ = render::highlightDepth( look_ );
				const bool fill  = look_.shape == render::HighlightShape::Fill;
				if ( highlight_auto_ || ( fill && !transparent_ ) )
				{
					captureUnderlay( highlight_rect_ );
				}
				if ( highlight_auto_ )
				{
					highlight_color_ = render::autoHighlight( underlay_, color.a, fill );
				}
				XMoveResizeWindow(
						display_,
						highlight_window_,
						highlight_rect_.x,
						highlight_rect_.y,
						static_cast<unsigned>( highlight_rect_.width ),
						static_cast<unsigned>( highlight_rect_.height )
				);
				cairo_xlib_surface_set_size( highlight_surface_.get(), highlight_rect_.width, highlight_rect_.height );
				shapeHighlight();
				if ( !highlight_mapped_ )
				{
					XMapRaised( display_, highlight_window_ );
					highlight_mapped_ = true;
				}
				if ( popup_mapped_ )
				{
					XRaiseWindow( display_, popup_window_ );
				}
				vacate( before );
				publishOverlays();
				paintHighlight();
			}

			void showBadge( std::string text, std::chrono::milliseconds duration ) override
			{
				badge_       = std::move( text );
				badge_until_ = Clock::now() + duration;
				paintPopup();
			}

			void hideHighlight() override
			{
				if ( highlight_mapped_ )
				{
					XUnmapWindow( display_, highlight_window_ );
					highlight_mapped_ = false;
					vacate( highlight_rect_ );
					underlay_.clear();
					underlay_gray_.reset();
					marker_ = false;
					publishOverlays();
				}
			}

			WindowInfo windowAt( Point point ) override
			{
				// Where the screen cast puts the pointer over a native window, the X server knows of none.
				if ( const Where at = where(); at.native && std::abs( at.point.x - point.x ) <= 2 && std::abs( at.point.y - point.y ) <= 2 )
				{
					return {};
				}
				int    x     = 0;
				int    y     = 0;
				Window child = 0;
				XTranslateCoordinates( display_, root_, root_, point.x, point.y, &x, &y, &child );
				if ( child != 0 && child == catcher_window_ )
				{
					return {};
				}
				WindowInfo window = windowInfo( child );
				window.own        = child != 0 && ( child == popup_window_ || child == highlight_window_ );
				window.active     = window.id != 0 && activeWindow() == window.id;
				return window;
			}

			Point pointer() override
			{
				return where().point;
			}

			void recordChord( std::function<void( std::vector<std::string> )> done ) override
			{
				recording_ = std::move( done );
				recorded_.clear();
				syncKeyboard();
			}

			void cancelRecording() override
			{
				recording_ = nullptr;
				recorded_.clear();
			}

			[[nodiscard]] double scaleFactor() const override
			{
				return scale_.load( std::memory_order_relaxed );
			}

			[[nodiscard]] bool prefersDarkTheme() const override
			{
				return dark_.load( std::memory_order_relaxed );
			}

			[[nodiscard]] bool supportsTransparency() const override
			{
				return transparent_.load( std::memory_order_relaxed );
			}

			[[nodiscard]] Clock::time_point lastInput() const override
			{
				return Clock::time_point( Clock::duration( last_input_.load( std::memory_order_relaxed ) ) );
			}

			void diagnose( std::vector<health::Check>& out, bool interactive ) override
			{
				// Events the server already sent count, the click that started this check among them.
				XSync( display_, False );
				while ( XPending( display_ ) > 0 )
				{
					XEvent event{};
					XNextEvent( display_, &event );
					handle( event );
				}

				// Each group of the chord needs a key the keyboard layout has (or a mouse button).
				std::vector<text::Both> missing;
				for ( const config::KeyGroup& group : chord_ )
				{
					const bool found = std::ranges::any_of( group, [this]( config::Key key ) {
						const unsigned bit = 1U << static_cast<unsigned>( key );
						return config::isMouseButton( key ) || std::ranges::any_of( key_masks_, [bit]( std::uint32_t mask ) { return ( mask & bit ) != 0; } );
					} );
					if ( !found )
					{
						missing.push_back( config::chordName( { group } ) );
					}
				}
				health::Check trigger{ .id = "trigger", .title = text::both( "Trigger" ) };
				if ( chord_.empty() )
				{
					trigger.status = health::Severity::Error;
					trigger.detail = text::both( "No trigger is set, so nothing can be looked up. Choose one on the Scanning page." );
					trigger.fix    = "open-scanning";
				}
				else if ( !missing.empty() )
				{
					trigger.status = health::Severity::Error;
					trigger.detail = text::both( "The keyboard layout lacks keys of the trigger ({}): {}. Choose other keys on the Scanning page.", config::chordName( chord_ ), text::joined( missing ) );
					trigger.fix    = "open-scanning";
				}
				else
				{
					trigger.detail = text::both( "Hold {} and point at a word.", config::chordName( chord_ ) );
					if ( chordHeld() )
					{
						trigger.detail.add( text::both( "It is held right now." ) );
					}
				}
				out.push_back( std::move( trigger ) );

				// Held keys follow the raw events; one release lost while the X server was busy would leave a key stuck.
				std::array<char, 32> keys{};
				XQueryKeymap( display_, keys.data() );
				std::bitset<256> actual;
				for ( std::size_t code = 0; code < 256; ++code )
				{
					actual.set( code, ( static_cast<unsigned char>( keys[code / 8] ) & ( 1U << ( code % 8 ) ) ) != 0 );
				}
				if ( actual != keys_down_ )
				{
					keys_down_ = actual;
					updateTrigger();
					out.push_back(
							{ .id     = "keyboard",
							  .title  = text::both( "Keyboard state" ),
							  .status = health::Severity::Info,
							  .detail = text::both( "Lexiglance thought a key was held when it wasn't (or the other way round). That's fixed now." ) }
					);
				}

				health::Check input{ .id = "input", .title = text::both( "Keyboard and mouse events" ) };
				if ( !rawEventsSelected() )
				{
					selectRawEvents();
					XFlush( display_ );
					input.status = health::Severity::Warning;
					input.detail = text::both( "Lexiglance had stopped receiving keyboard and mouse events, so it couldn't see the trigger. It's receiving them again." );
				}
				else
				{
					const auto last = lastInput();
					const auto age  = last == Clock::time_point{} ? -1 : std::chrono::duration_cast<std::chrono::seconds>( Clock::now() - last ).count();
					if ( age < 0 )
					{
						input.status = interactive ? health::Severity::Error : health::Severity::Info;
						input.detail = interactive ? text::both( "No keyboard or mouse events reached Lexiglance, not even the click that started this check. Restart Lexiglance." )
						                           : text::both( "None have arrived since Lexiglance started. Move the mouse or press a key, then check again." );
						input.fix    = interactive ? "restart" : "";
					}
					else if ( interactive && age > 10 )
					{
						input.status = health::Severity::Error;
						input.detail = text::both( "The click that started this check didn't reach Lexiglance (the last event arrived {} s ago). Restart Lexiglance.", age );
						input.fix    = "restart";
					}
					else
					{
						input.detail = age < 2 ? text::both( "Arriving from the X server." ) : text::both( "Arriving from the X server (the last one {} s ago).", age );
					}
				}
				out.push_back( std::move( input ) );

				// Under a Wayland compositor only X11 windows are within reach, through XWayland, unless the portal helps.
				const Session session = currentSession();
				if ( portal_ )
				{
					diagnosePortal( out, session );
				}
				else if ( !session.wayland.empty() )
				{
					text::Both detail = session.forced_x11 ? text::both( "{} runs on Wayland, and Lexiglance reaches it through XWayland (LEXIGLANCE_BACKEND=x11).", session.wayland )
					                                       : text::both( "{} runs on Wayland, and Lexiglance reaches it through XWayland.", session.wayland );
					if ( !session.native_problem.empty() )
					{
						detail.add( text::both( "The native Wayland backend couldn't start: {}.", session.native_problem ) );
					}
					detail.add( text::both( "Over native Wayland windows the trigger isn't seen and the pointer position is out of date, so nothing is looked up there. Lookups work over X11 "
					                        "applications only: games under Wine or Proton, and programs started with GDK_BACKEND=x11 or QT_QPA_PLATFORM=xcb." ) );
					out.push_back( { .id = "session", .title = text::both( "Wayland session" ), .status = health::Severity::Warning, .detail = std::move( detail ) } );
				}
				// XWayland refuses the screen's pixels (BadMatch) whatever the compositor; the portal's cast has them.
				if ( XImage* image = XGetImage( display_, root_, 0, 0, 1, 1, AllPlanes, ZPixmap ) )
				{
					XDestroyImage( image );
				}
				else if ( !portal_ )
				{
					out.push_back(
							{ .id     = "screen",
							  .title  = text::both( "Screen pixels" ),
							  .status = health::Severity::Warning,
							  .detail = text::both( "The X server won't give out the screen's pixels, so OCR can't read games, images or video. XWayland does this under every Wayland desktop." ) }
					);
				}

				out.push_back(
						{ .id     = "desktop",
						  .title  = text::both( "Desktop" ),
						  .detail = text::both(
								  "{}, {}x{} pixels, scale {}x, {}.",
								  session.wayland.empty() ? std::string( "X11" ) : std::format( "XWayland ({})", session.wayland ),
								  DisplayWidth( display_, screen_ ),
								  DisplayHeight( display_, screen_ ),
								  scaleFactor(),
								  transparent_ ? text::both( "translucent overlays" ) : text::both( "plain overlays (no compositor)" )
						  ) }
				);
			}

			std::unique_ptr<TextCapture> createTextCapture( const config::Config& config ) override
			{
				std::unique_ptr<TextCapture> accessibility;
#ifdef LEXIGLANCE_HAVE_ATSPI
				accessibility = createAtspiCapture( config.scan.accessibility, portal_ != nullptr );
#endif
				std::unique_ptr<TextCapture> ocr;
				text::Both                   ocr_state = text::both( "OCR off" );
				if ( config.scan.ocr != config::OcrMode::Off )
				{
					// XWayland gives no pixels: the screen cast has them.
					auto screen = [portal = portal_.get()]() -> Result<std::unique_ptr<ScreenReader>> {
						auto x11 = createX11Screen();
						if ( !x11 || portal == nullptr )
						{
							return x11;
						}
						return std::make_unique<CastScreen>( std::move( *x11 ), *portal );
					};
					auto created = createOcrCapture(
							{ .engine    = config.scan.ocr_engine,
							  .vertical  = config.scan.ocr_vertical,
							  .model     = config.scan.ocr_model,
							  .scale     = scaleFactor(),
							  .languages = lang::enabledLanguages( config.disabled_languages ),
							  .overlays  = [this] {
								  const std::scoped_lock lock( overlays_mutex_ );
								  return overlays_; },
							  .screen    = std::move( screen ) }
					);
					if ( created )
					{
						ocr = std::move( *created );
					}
					else
					{
						ocr_state = text::both( "OCR unavailable: {}", created.error().message );
					}
				}
				return std::make_unique<ChainCapture>( std::move( accessibility ), std::move( ocr ), config, std::move( ocr_state ) );
			}

		private:
			// Under a Wayland desktop with no native backend (GNOME) XWayland sees keys and the pointer only over X11
			// windows: the desktop portal brings the trigger, and a screen cast the pointer and the pixels.
			void startPortal()
			{
#ifdef LEXIGLANCE_HAVE_PORTAL
				// Only GNOME's and KDE's portals were tried; other desktops keep the X11 behaviour.
				const Session session = currentSession();
				if ( ( session.wayland != "GNOME" && session.wayland != "KDE" ) || session.forced_x11 )
				{
					return;
				}
				kde_ = session.wayland == "KDE";
				Portal::Callbacks callbacks;
				callbacks.shortcut = [this]( const std::string& id, bool activated, std::uint64_t time ) {
					post( [this, id, activated, time] { portalShortcut( id, activated, static_cast<std::uint32_t>( time ) ); } );
				};
				callbacks.changed = [this] {
					// The cast's pointer moves often: one task on its way is enough.
					if ( !portal_changed_.exchange( true ) )
					{
						post( [this] {
							portal_changed_ = false;
							portalChanged();
						} );
					}
				};
				portal_ = createPortal( "io.github.mattfor.lexiglance", paths::stateDir() / "screencast-token", std::move( callbacks ) );
#endif
			}

			// The trigger and the sentence key as shortcuts of the desktop. It keeps the keys it bound to an id, and the user
			// may change them in its settings: other keys asked for take another id (and the desktop asks the user again).
			void bindPortalShortcuts()
			{
				// KWin passes the keys to X11 programs itself (Legacy X11 App Support), with their releases; its shortcuts
				// report a chord of modifier keys only once it is let go.
				if ( !portal_ || kde_ )
				{
					return;
				}
				const std::string trigger = portalTrigger( chord_, {} );
				// The sentence key with the trigger's modifiers but not the key it ends in: pressing it never switches the
				// trigger, and with the whole trigger held (X11 windows) the desktop leaves the sentence key to XI2.
				config::KeyChord modifiers;
				std::ranges::copy_if( chord_, std::back_inserter( modifiers ), []( const config::KeyGroup& group ) { return !group.empty() && !portalName( group.front(), true ).empty(); } );
				if ( modifiers.size() == chord_.size() && !modifiers.empty() )
				{
					modifiers.pop_back();
				}
				const std::string sentence = trigger.empty() || sentence_key_.empty() || modifiers.empty() ? std::string() : portalTrigger( modifiers, sentence_key_ );
				const auto        id       = []( std::string_view kind, std::string keys ) {
					std::ranges::replace( keys, '+', '-' );
					return keys.empty() ? keys : std::string( kind ) + "-" + keys;
				};
				const std::string trigger_id  = id( "trigger", trigger );
				const std::string sentence_id = id( "sentence", sentence );
				if ( trigger_id == trigger_id_ && sentence_id == sentence_id_ )
				{
					return;
				}
				trigger_id_      = trigger_id;
				sentence_id_     = sentence_id;
				trigger_wanted_  = trigger;
				sentence_wanted_ = sentence;
				portal_trigger_.reset();
				portal_sentence_.reset();
				portal_trigger_held_  = false;
				portal_sentence_held_ = false;
				trigger_by_sentence_  = false;
				std::vector<Portal::Shortcut> shortcuts;
				if ( !trigger.empty() )
				{
					shortcuts.push_back( { .id = trigger_id_, .description = text::tr( "Look up the word under the pointer" ), .trigger = trigger } );
				}
				if ( !sentence.empty() )
				{
					shortcuts.push_back( { .id = sentence_id_, .description = text::tr( "Translate the sentence under the pointer" ), .trigger = sentence } );
				}
				portal_->bindShortcuts( std::move( shortcuts ) );
			}

			// The key a shortcut ends in as the desktop bound it, else as it was asked for.
			[[nodiscard]] KeySym boundKey( const std::string& id, const std::string& asked ) const
			{
				for ( const Portal::Bound& bound : portal_->state().bound )
				{
					if ( const KeySym key = bound.id == id ? lastKeyOf( bound.keys ) : NoSymbol; key != NoSymbol )
					{
						return key;
					}
				}
				return lastKeyOf( asked );
			}

			// An X11 window has the keyboard, so the releases of the shortcut's keys arrive through XI2.
			[[nodiscard]] bool x11Keyboard() const
			{
				const bool chord_key = std::ranges::any_of( chord_, [this]( const config::KeyGroup& group ) {
					return std::ranges::any_of( group, [this]( config::Key key ) { return !config::isMouseButton( key ) && isDown( key ); } );
				} );
				return chord_key || x11Active();
			}

			// While a native window has the keyboard, Mutter's own window has the X11 focus, and it carries no WM_STATE.
			[[nodiscard]] bool x11Active() const
			{
				int          format = 0;
				const Window active = activeWindow();
				return active != 0 && !readProperty( display_, active, atoms_->wm_state, AnyPropertyType, format ).empty();
			}

			// XI2 sees no release while a native window has the keyboard: what waits for one ends now.
			void keyboardLeftX11()
			{
				if ( portal_trigger_held_ || portal_sentence_held_ )
				{
					log::debug( "portal: a native window took the keyboard" );
				}
				keys_down_.reset();
				trigger_by_sentence_ = false;
				applyPortal( portal_sentence_held_, portal_sentence_.keyboardLeft() );
				applyPortal( portal_trigger_held_, portal_trigger_.keyboardLeft() );
				updateTrigger();
			}

			void activeWindowChanged()
			{
				// Another window took the keyboard while a popup was up: it was left behind, so it goes.
				if ( active_ != 0 && activeWindow() != active_ )
				{
					sourceClosed();
				}
				if ( portal_ && !kde_ && !x11Active() )
				{
					keyboardLeftX11();
				}
			}

			void portalShortcut( const std::string& id, bool activated, std::uint32_t time )
			{
				const bool trigger = !id.empty() && id == trigger_id_;
				if ( ( !trigger && ( id.empty() || id != sentence_id_ ) ) || recording_ )
				{
					return;
				}
				last_input_.store( Clock::now().time_since_epoch().count(), std::memory_order_relaxed );
				const bool x11 = activated && x11Keyboard();
				log::debug( "portal: {} {} at {}{}", id, activated ? "pressed" : "released", time, activated ? ( x11 ? " (X11 window)" : " (native window)" ) : "" );
				const auto press = [&]( PortalKey& key, bool& held, const std::string& bound_id, const std::string& asked ) {
					const KeySym last = boundKey( bound_id, asked );
					applyPortal( held, activated ? key.press( time, x11, last != NoSymbol && !modifierKey( last ) ) : key.deactivate() );
				};
				if ( trigger )
				{
					press( portal_trigger_, portal_trigger_held_, trigger_id_, trigger_wanted_ );
					return;
				}
				if ( activated && !chordHeld() )
				{
					// The sentence shortcut turns the trigger on too; held over an X11 window, both are let go together.
					press( portal_trigger_, portal_trigger_held_, trigger_id_, trigger_wanted_ );
					trigger_by_sentence_ = x11;
				}
				press( portal_sentence_, portal_sentence_held_, sentence_id_, sentence_wanted_ );
				// Let go already (its XI2 release overtook the desktop's message), or now.
				if ( ( !activated || !portal_sentence_.held() ) && std::exchange( trigger_by_sentence_, false ) )
				{
					applyPortal( portal_trigger_held_, portal_trigger_.deactivate() );
				}
			}

			// A key released without its press having been seen: the key the desktop keeps for a shortcut.
			void portalKeyReleased( std::size_t code, std::uint32_t time )
			{
				if ( !portal_ )
				{
					return;
				}
				const KeySym key     = XkbKeycodeToKeysym( display_, static_cast<KeyCode>( code ), 0, 0 );
				const bool   trigger = !trigger_id_.empty() && key == boundKey( trigger_id_, trigger_wanted_ );
				if ( !trigger && ( sentence_id_.empty() || key != boundKey( sentence_id_, sentence_wanted_ ) ) )
				{
					return;
				}
				log::debug( "portal: {} let go at {}", trigger ? trigger_id_ : sentence_id_, time );
				if ( trigger )
				{
					applyPortal( portal_trigger_held_, portal_trigger_.keyReleased( time ) );
				}
				else
				{
					applyPortal( portal_sentence_held_, portal_sentence_.keyReleased( time ) );
					if ( std::exchange( trigger_by_sentence_, false ) )
					{
						applyPortal( portal_trigger_held_, portal_trigger_.keyReleased( time ) );
					}
				}
			}

			// Goes through each state a portal shortcut passed: a whole press is a press and a release.
			void applyPortal( bool& held, const std::vector<bool>& steps )
			{
				for ( const bool step : steps )
				{
					held = step;
					updateTrigger();
				}
			}

			// The pointer as the screen cast shows it, in root window pixels: XWayland's is stale over native windows.
			[[nodiscard]] std::optional<Point> castPointer() const
			{
				const std::shared_ptr<PipeWireStream> stream = portal_ ? portal_->stream() : nullptr;
				const std::optional<Point>            cursor = stream ? stream->cursor() : std::nullopt;
				const Rect                            frame  = stream ? stream->size() : Rect{};
				if ( !cursor || frame.width <= 0 || frame.height <= 0 )
				{
					return std::nullopt;
				}
				// One monitor fills the root window, whose pixels XWayland may scale.
				const double x = static_cast<double>( cursor->x ) * DisplayWidth( display_, screen_ ) / frame.width;
				const double y = static_cast<double>( cursor->y ) * DisplayHeight( display_, screen_ ) / frame.height;
				return Point{ .x = static_cast<int>( std::lround( x ) ), .y = static_cast<int>( std::lround( y ) ) };
			}

			struct Where
			{
				Point  point;
				Window child  = 0;
				bool   native = false;
				// Where the X server last saw the pointer, which over native windows is stale.
				Point server;
			};

			// What waits for the screen cast's pointer, at most cast_wait: a press to look at, or a release.
			struct Deferred
			{
				bool scan             = false;
				bool sentence_held    = false;
				bool sentence_pressed = false;
				int  length           = 0; // a length step (wheel notch or key) that came while the press waited
			};

			// An unmanaged X11 window (override-redirect, as Wine games often are) has no WM_STATE but has a class; a native
			// surface has neither.
			[[nodiscard]] bool hasClass( Window window ) const
			{
				XClassHint hint{};
				if ( XGetClassHint( display_, window, &hint ) == 0 )
				{
					return false;
				}
				XFree( hint.res_name );
				XFree( hint.res_class );
				return true;
			}

			// The pointer, and the X11 window under it unless it is over a native one: the screen cast and the X server
			// agree only over X11 windows.
			[[nodiscard]] Where where() const
			{
				Window       root_return = 0;
				Window       child       = 0;
				int          x           = 0;
				int          y           = 0;
				int          win_x       = 0;
				int          win_y       = 0;
				unsigned int state       = 0;
				XQueryPointer( display_, root_, &root_return, &child, &x, &y, &win_x, &win_y, &state );
				const Point server{ .x = x, .y = y };
				const auto  cast = castPointer();
				// The wheel catcher goes up over native windows, and XWayland sees the pointer over it only once it moves.
				// Under KWin, XWayland names no X11 program's window there: none, or one of KWin's own, without WM_STATE.
				int        format      = 0;
				const bool kwin_native = kde_ && ( child == 0 || ( child != popup_window_ && child != highlight_window_ && readProperty( display_, child, atoms_->wm_state, AnyPropertyType, format ).empty() && !hasClass( child ) ) );
				if ( ( child != 0 && child == catcher_window_ ) || kwin_native || ( cast && ( std::abs( cast->x - x ) > 2 || std::abs( cast->y - y ) > 2 ) ) ||
				     ( native_at_ && native_at_->x == x && native_at_->y == y ) )
				{
					return { .point = cast.value_or( server ), .child = 0, .native = true, .server = server };
				}
				return { .point = server, .child = child, .native = false, .server = server };
			}

			// The screen cast was asked for and its pointer is still to come: scans and releases wait for it, in order.
			[[nodiscard]] bool castPending() const
			{
				if ( !cast_wanted_ || ( !deferred_.empty() && Clock::now() >= deferred_until_ ) )
				{
					return false;
				}
				const Portal::Cast cast = portal_->state().cast;
				if ( !kde_ )
				{
					return ( cast == Portal::Cast::Opening || cast == Portal::Cast::Live ) && !castPointer();
				}
				// KWin sends no position while the pointer is hidden: its first frame without one ends the wait. X11 presses
				// wait too, as XWayland keeps naming the X11 window the pointer left, and its pixels are only in the cast.
				const std::shared_ptr<PipeWireStream> stream = portal_->stream();
				const bool                            framed = cast == Portal::Cast::Live && stream && stream->waitFrame( std::chrono::milliseconds( 0 ) );
				return ( cast == Portal::Cast::Opening || ( cast == Portal::Cast::Live && !framed ) ) && !castPointer();
			}

			void defer( Deferred step )
			{
				if ( deferred_.empty() )
				{
					deferred_since_ = Clock::now();
					deferred_until_ = deferred_since_ + cast_wait;
				}
				deferred_.push_back( step );
			}

			// A length step goes behind a press that waits for the screen cast, so the daemon has the press first.
			void adjustLength( int step )
			{
				if ( deferred_.empty() )
				{
					events_.adjust_length( step );
				}
				else
				{
					defer( { .length = step } );
				}
			}

			void flushDeferred()
			{
				const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>( Clock::now() - deferred_since_ );
				log::debug( "portal: {} steps waited {} ms for the screen cast's pointer{}", deferred_.size(), waited.count(), castPointer() ? "" : " (none came)" );
				for ( const Deferred& step : std::exchange( deferred_, {} ) )
				{
					if ( step.length != 0 )
					{
						events_.adjust_length( step.length );
					}
					else if ( step.scan )
					{
						scanNow( step.sentence_held, step.sentence_pressed );
					}
					else if ( events_.trigger_released )
					{
						events_.trigger_released();
					}
				}
				updateCast();
			}

			[[nodiscard]] bool ignored( const std::string& wm_class ) const
			{
				return std::ranges::any_of( ignored_, [&]( const std::string& pattern ) { return globMatch( pattern, wm_class ); } );
			}

			// Over an X11 window "Ignored windows" names, Lexiglance does nothing, and the screen cast stays closed. Before
			// the cast is open, an X11 window is told from a native one by XQueryPointer alone.
			[[nodiscard]] bool overIgnored()
			{
				if ( ignored_.empty() )
				{
					return false;
				}
				const Where at = where();
				return !at.native && at.child != 0 && ignored( windowInfo( at.child ).wm_class );
			}

			// The cast is open while the trigger is on, and until what waits for it is done; never over an ignored window.
			void updateCast()
			{
				const bool wanted = portal_ && ( !deferred_.empty() || ( ( trigger_active_ || Clock::now() < cast_until_ ) && !overIgnored() ) );
				if ( wanted != cast_wanted_ )
				{
					cast_wanted_ = wanted;
					// Opened during a hold (the pointer left an ignored window): where the cast shows the pointer is looked at.
					if ( wanted )
					{
						cast_point_ = { .x = INT_MIN, .y = INT_MIN };
					}
					portal_->wantCast( wanted );
				}
			}

			void portalChanged()
			{
				if ( !portal_ )
				{
					return;
				}
				if ( !deferred_.empty() && !castPending() )
				{
					flushDeferred();
				}
				// Over native windows only the cast tells that the pointer moved.
				if ( trigger_active_ && deferred_.empty() )
				{
					updateCatcher();
					if ( const auto cast = castPointer(); cast && ( cast->x != cast_point_.x || cast->y != cast_point_.y ) )
					{
						cast_point_ = *cast;
						scheduleScan();
					}
				}
			}

			// KDE: the trigger comes through XI2 as far as KWin passes keys on to X11 programs.
			[[nodiscard]] health::Check kwinKeys() const
			{
				using config::Key;
				health::Check       check{ .id = "portal-keys", .title = text::both( "Trigger on Wayland" ) };
				const KwinEavesdrop kwin     = readKwinrc();
				const auto          withheld = withheldKeys( kwin, chord_, sentence_key_ );
				if ( withheld.empty() )
				{
					check.detail = text::both( "KWin passes the trigger and the sentence key on to Lexiglance over every window, and every key still reaches the program in front." );
					if ( wheel_length_ && kwinTakesWheel( chord_ ) )
					{
						check.status = health::Severity::Info;
						check.detail.add( text::both( "While Meta and Alt are held, KWin turns the wheel into a switch of virtual desktop, so the wheel doesn't change the length: "
						                              "for the wheel, choose another trigger, such as Ctrl + Alt." ) );
						check.fix = "open-scanning";
					}
					return check;
				}
				text::Both keys;
				bool       buttons = false;
				bool       side    = false;
				for ( const config::KeyGroup& group : withheld )
				{
					for ( const Key key : group )
					{
						buttons = buttons || key == Key::MouseLeft || key == Key::MouseMiddle || key == Key::MouseRight;
						side    = side || key == Key::MouseBack || key == Key::MouseForward;
					}
					keys.add( config::chordName( { group } ), keys.empty() ? "" : ", " );
				}
				check.status = health::Severity::Warning;
				check.detail = text::both( "KWin keeps these keys from Lexiglance while a native Wayland window has the keyboard, so the trigger isn't seen there: {}.", keys );
				check.detail.add(
						kwin.mode == "None" ? text::both( "In System Settings, Legacy X11 App Support, choose \"Only the Meta, Control, Alt, and Shift keys\"." )
						: buttons           ? text::both( "KWin never passes the left, middle and right buttons on: choose other keys on the Scanning page." )
						: side              ? text::both( "In System Settings, Legacy X11 App Support, allow listening for mouse buttons." )
						                    : text::both( "In System Settings, Legacy X11 App Support, choose \"As above, plus any key pressed while the Control, Alt, or Meta key is also pressed\"." )
				);
				check.fix = buttons ? "open-scanning" : "";
				return check;
			}

			void diagnosePortal( std::vector<health::Check>& out, const Session& session )
			{
				if ( kde_ )
				{
					health::Check native{ .id = "native-windows", .title = text::both( "Native Wayland windows" ), .status = health::Severity::Info };
					native.detail = text::both( "KWin tells no program where native Wayland windows are, so over them Lexiglance reads text with OCR only, and \"Ignored windows\" doesn't apply." );
					native.detail.add( wheel_lock_ ? text::both( "There the wheel changes the length because \"Stop the window underneath from scrolling too\" is on." ) : text::both( "There the wheel changes the length only with \"Stop the window underneath from scrolling too\", which is off." ) );
					native.detail.add( text::both( "A window that hides the pointer during typing (Kate, KWrite) is read once the pointer moves. Text selected there reaches Lexiglance only once an X11 window has the keyboard." ) );
					out.push_back( std::move( native ) );
				}
				const Portal::State state         = portal_->state();
				std::string         keys          = trigger_wanted_;
				std::string         sentence_keys = sentence_wanted_;
				for ( const Portal::Bound& bound : state.bound )
				{
					if ( bound.id == trigger_id_ )
					{
						keys = bound.keys;
					}
					else if ( bound.id == sentence_id_ )
					{
						sentence_keys = bound.keys;
					}
				}
				health::Check shortcuts{ .id = "portal-keys", .title = text::both( "Trigger on Wayland" ) };
				const bool    super = std::ranges::any_of( chord_, []( const config::KeyGroup& group ) {
					return std::ranges::any_of( group, []( config::Key key ) { return key == config::Key::SuperL || key == config::Key::SuperR; } );
				} );
				switch ( trigger_id_.empty() ? Portal::Consent::NotAsked : state.shortcuts )
				{
					case Portal::Consent::Given:
						shortcuts.detail = text::both( "{} passes the trigger ({}) to Lexiglance over every window. Over native Wayland windows a trigger of modifier keys only is a switch: press it to start looking up, press it again to stop.", session.wayland, keys );
						if ( !sentence_keys.empty() )
						{
							shortcuts.detail.add( text::both( "The sentence key there: {}.", sentence_keys ) );
						}
						shortcuts.detail.add( text::both( "The keyboard settings of {} can change the keys.", session.wayland ) );
						if ( super && wheel_length_ )
						{
							shortcuts.detail.add( text::both( "While Super is held, {} turns the wheel into a workspace switch: for the wheel, choose a trigger without Super.", session.wayland ) );
						}
						break;
					case Portal::Consent::Asking:
						shortcuts.status = health::Severity::Info;
						shortcuts.detail = text::both( "{} is asking whether Lexiglance may have its keyboard shortcuts. Until its dialog is answered, the trigger works over X11 windows only.", session.wayland );
						break;
					case Portal::Consent::Refused:
						shortcuts.status = health::Severity::Warning;
						shortcuts.detail = text::both( "The keyboard shortcuts of Lexiglance were not accepted in the dialog of {}, so the trigger works over X11 windows only (games under Wine or Proton). Restart Lexiglance to see the dialog again.", session.wayland );
						shortcuts.fix    = "restart";
						break;
					case Portal::Consent::Unavailable:
						shortcuts.status = health::Severity::Warning;
						shortcuts.detail = text::both(
								"{} has no global shortcuts for applications, so the trigger reaches Lexiglance at most while an X11 window has the keyboard, "
								"and on some GNOME versions not at all. If the trigger does nothing, choose the Xorg session at login.",
								session.wayland
						);
						if ( !state.shortcuts_problem.empty() )
						{
							shortcuts.detail.add( text::both( "Reason: {}.", state.shortcuts_problem ) );
						}
						break;
					case Portal::Consent::NotAsked:
						shortcuts.status = health::Severity::Warning;
						shortcuts.detail = text::both( "A trigger with a mouse button, or with two keys other than Shift, Ctrl, Alt and Super, can't be a desktop shortcut, so it works over "
						                               "X11 windows only. Choose other keys on the Scanning page." );
						shortcuts.fix    = "open-scanning";
						break;
				}
				out.push_back( kde_ ? kwinKeys() : std::move( shortcuts ) );

				health::Check cast{ .id = "portal-screen", .title = text::both( "Screen on Wayland" ) };
				switch ( state.cast_consent )
				{
					case Portal::Consent::NotAsked:
					case Portal::Consent::Asking:
						cast.status = health::Severity::Info;
						cast.detail = text::both( "Over native Wayland windows Lexiglance needs {} to share the screen, for the pointer position and for OCR.", session.wayland );
						cast.detail.add(
								state.shortcuts == Portal::Consent::Unavailable
										? text::both( "The trigger opens the sharing, and this desktop doesn't pass the trigger to Lexiglance, so native Wayland windows can't be read." )
										: text::both( "{} asks once, at the first press of the trigger. Until then only X11 windows can be read.", session.wayland )
						);
						break;
					case Portal::Consent::Given:
						cast.detail = text::both( "{} shares the screen with Lexiglance while the trigger is on, and shows its sharing indicator meanwhile.", session.wayland );
						if ( kde_ && cast_linger_.count() > 0 )
						{
							cast.detail.add( text::both( "The sharing ends {:g} s after the last lookup.", static_cast<double>( cast_linger_.count() ) / 1000.0 ) );
						}
						cast.detail.add( text::both( "The frames stay in memory: Lexiglance reads the pointer position and, for OCR, the pixels around it." ) );
						cast.detail.add( text::both( "Over an X11 window that \"Ignored windows\" names, the screen isn't shared." ) );
						if ( !kde_ )
						{
							cast.detail.add( text::both( "Native Wayland windows have no class Lexiglance can see, so \"Ignored windows\" doesn't apply to them. When the pointer "
							                             "leaves an ignored window for a native one, {} still places it over the ignored window, so native windows are read "
							                             "again once the pointer has crossed another X11 window.",
							                             session.wayland ) );
						}
						if ( state.cast == Portal::Cast::Failed )
						{
							cast.status = health::Severity::Warning;
							cast.detail = text::both( "The last screen share failed ({}); the next press of the trigger tries again.", state.cast_problem );
						}
						break;
					case Portal::Consent::Refused:
						cast.status = health::Severity::Warning;
						cast.detail = text::both(
								"The screen was not shared in the dialog of {}, so over native Wayland windows Lexiglance doesn't know where the pointer is and OCR reads "
								"nothing. X11 windows still work. Restart Lexiglance to see the dialog again.",
								session.wayland
						);
						cast.fix = "restart";
						break;
					case Portal::Consent::Unavailable:
						cast.status = health::Severity::Warning;
						cast.detail = text::both(
								"{} can't share the screen with Lexiglance: {}. Over native Wayland windows it doesn't know where the pointer is, and OCR reads "
								"nothing. X11 windows still work.",
								session.wayland,
								state.cast_problem
						);
						break;
				}
				if ( state.unknown_app )
				{
					cast.status = std::max( cast.status, health::Severity::Info );
					cast.detail.add( text::both( "{} finds no menu entry for Lexiglance, so its sharing dialog names an unidentifiable application: turn on \"Show Lexiglance in the "
					                             "applications menu\".",
					                             session.wayland ) );
				}
				out.push_back( std::move( cast ) );
			}

			// Raw input of every keyboard and pointer, whichever window has the focus: observed, never grabbed.
			void selectRawEvents()
			{
				std::array<unsigned char, XIMaskLen( XI_LASTEVENT )> bits{};
				XISetMask( bits.data(), XI_RawKeyPress );
				XISetMask( bits.data(), XI_RawKeyRelease );
				XISetMask( bits.data(), XI_RawButtonPress );
				XISetMask( bits.data(), XI_RawButtonRelease );
				XISetMask( bits.data(), XI_RawMotion );
				XIEventMask mask{ .deviceid = XIAllMasterDevices, .mask_len = static_cast<int>( bits.size() ), .mask = bits.data() };
				XISelectEvents( display_, root_, &mask, 1 );
			}

			[[nodiscard]] bool rawEventsSelected()
			{
				int          count    = 0;
				XIEventMask* masks    = XIGetSelectedEvents( display_, root_, &count );
				bool         selected = false;
				for ( int i = 0; masks != nullptr && i < count; ++i )
				{
					const XIEventMask& mask = masks[i];
					selected                = selected || ( mask.deviceid == XIAllMasterDevices && mask.mask_len > ( XI_RawMotion >> 3 ) && XIMaskIsSet( mask.mask, XI_RawKeyPress ) != 0 && XIMaskIsSet( mask.mask, XI_RawMotion ) != 0 );
				}
				if ( masks != nullptr )
				{
					XFree( masks );
				}
				return selected;
			}

			// An area one of our windows has just left keeps counting as covered for OCR until the application below will
			// have painted it again.
			void vacate( const Rect& rect )
			{
				const auto now = std::chrono::steady_clock::now();
				std::erase_if( vacated_, [&]( const auto& area ) { return area.second < now; } );
				if ( !rect.empty() )
				{
					vacated_.emplace_back( rect, now + std::chrono::milliseconds( 150 ) );
				}
			}

			// Screen areas painted by our own windows, for the OCR capture thread.
			void publishOverlays()
			{
				std::vector<Overlay> overlays;
				overlays.reserve( vacated_.size() + 4 );
				for ( const auto& [rect, until] : vacated_ )
				{
					overlays.push_back( { .rect = rect, .underneath = nullptr, .stipple = 0, .until = until } );
				}
				if ( popup_mapped_ )
				{
					overlays.push_back( { .rect = popup_rect_, .underneath = nullptr, .stipple = 0 } );
				}
				if ( highlight_mapped_ && !transparent_ && look_.shape == render::HighlightShape::Fill && marker_ && underlay_gray_ )
				{
					// What the whole window hid is known: put back as it was.
					overlays.push_back( { .rect = highlight_rect_, .underneath = underlay_gray_, .stipple = 0 } );
				}
				for ( const Rect& piece : highlight_pieces_ )
				{
					if ( !highlight_mapped_ || transparent_ || ( look_.shape == render::HighlightShape::Fill && marker_ && underlay_gray_ ) )
					{
						break;
					}
					const Rect r{ .x = highlight_rect_.x + piece.x, .y = highlight_rect_.y + piece.y, .width = piece.width, .height = piece.height };
					const int  t = std::max( 1, look_.thickness );
					switch ( look_.shape )
					{
						case render::HighlightShape::Fill:
							overlays.push_back( { .rect = r, .underneath = nullptr, .stipple = stipple() } );
							break;
						case render::HighlightShape::Outline:
						case render::HighlightShape::Brackets:
							for ( const Rect& side : { Rect{ .x = r.x, .y = r.y, .width = r.width, .height = t },
							                           Rect{ .x = r.x, .y = r.y + r.height - t, .width = r.width, .height = t },
							                           Rect{ .x = r.x, .y = r.y, .width = t, .height = r.height },
							                           Rect{ .x = r.x + r.width - t, .y = r.y, .width = t, .height = r.height } } )
							{
								overlays.push_back( { .rect = side, .underneath = nullptr, .stipple = 0 } );
							}
							break;
						case render::HighlightShape::Underline:
						case render::HighlightShape::DoubleUnderline:
						case render::HighlightShape::DottedUnderline:
						case render::HighlightShape::WavyUnderline:
						{
							const int lines = std::max( t, highlight_lines_ );
							overlays.push_back( { .rect = { .x = r.x, .y = r.y + r.height - lines, .width = r.width, .height = lines }, .underneath = nullptr, .stipple = 0 } );
							break;
						}
					}
				}
				const std::scoped_lock lock( overlays_mutex_ );
				overlays_ = std::move( overlays );
			}

			// Dots on every other pixel, or on every fourth for light tints.
			[[nodiscard]] int stipple() const noexcept
			{
				return highlight_color_.a < 0.3 ? 4 : 2;
			}

			// One window spans the whole highlight; each line of the text is a piece of it (window coordinates).
			void setHighlightPieces( std::span<const Rect> rects )
			{
				std::vector<Rect> areas;
				for ( const Rect& rect : rects )
				{
					if ( !rect.empty() )
					{
						const auto area = render::highlightArea( { .x = rect.x, .y = rect.y, .width = rect.width, .height = rect.height }, look_ );
						areas.push_back( { .x = area.x, .y = area.y, .width = area.width, .height = area.height } );
					}
				}
				highlight_rect_ = areas.front();
				for ( const Rect& area : areas )
				{
					highlight_rect_ = highlight_rect_.united( area );
				}
				highlight_pieces_.clear();
				for ( const Rect& area : areas )
				{
					highlight_pieces_.push_back( { .x = area.x - highlight_rect_.x, .y = area.y - highlight_rect_.y, .width = area.width, .height = area.height } );
				}
			}

			[[nodiscard]] std::vector<render::Box> pieceBoxes() const
			{
				std::vector<render::Box> boxes;
				boxes.reserve( highlight_pieces_.size() );
				for ( const Rect& piece : highlight_pieces_ )
				{
					boxes.push_back( { .x = piece.x, .y = piece.y, .width = piece.width, .height = piece.height } );
				}
				return boxes;
			}

			// Without a compositor the lines are cut out with the window shape, so the text under them stays visible.
			void shapeHighlight()
			{
				if ( transparent_ )
				{
					XShapeCombineMask( display_, highlight_window_, ShapeBounding, 0, 0, None, ShapeSet );
					return;
				}
				// The shape the look draws (rounded corners included), as a bitmap.
				const int  w      = highlight_rect_.width;
				const int  h      = highlight_rect_.height;
				const int  stride = ( w + 7 ) / 8;
				const auto shaped = render::highlightMask( w, h, pieceBoxes(), look_ );
				if ( look_.shape == render::HighlightShape::Fill )
				{
					// A fill covers the background around the glyphs and leaves the glyphs themselves as live screen pixels,
					// like a highlighter pen. On a textured background, where glyphs cannot be told apart, it is a fine pattern
					// of dots instead, through which everything stays visible.
					const render::Marker mark = render::marker( underlay_, w, h );
					marker_                   = mark.usable;
					if ( marker_ )
					{
						const auto&  c = highlight_color_;
						const auto&  g = mark.background;
						const double a = std::max( c.a, 0.45 );
						marker_color_  = { .r = ( g.r * ( 1.0 - a ) ) + ( c.r * a ), .g = ( g.g * ( 1.0 - a ) ) + ( c.g * a ), .b = ( g.b * ( 1.0 - a ) ) + ( c.b * a ), .a = 1.0 };
					}
					std::vector<unsigned char> bits( static_cast<std::size_t>( stride ) * static_cast<std::size_t>( h ), 0 );
					for ( int y = 0; y < h; ++y )
					{
						for ( int x = 0; x < w; ++x )
						{
							const auto byte   = ( static_cast<std::size_t>( y ) * static_cast<std::size_t>( stride ) ) + static_cast<std::size_t>( x / 8 );
							const auto bit    = static_cast<unsigned char>( 1U << static_cast<unsigned>( x % 8 ) );
							const bool inside = ( shaped[byte] & bit ) != 0;
							const bool on     = marker_ ? mark.cover[( static_cast<std::size_t>( y ) * static_cast<std::size_t>( w ) ) + static_cast<std::size_t>( x )] != 0 : stippled( highlight_rect_.x + x, highlight_rect_.y + y, stipple() );
							if ( inside && on )
							{
								bits[byte] |= bit;
							}
						}
					}
					const Pixmap mask = XCreateBitmapFromData( display_, highlight_window_, reinterpret_cast<const char*>( bits.data() ), static_cast<unsigned>( w ), static_cast<unsigned>( h ) );
					XShapeCombineMask( display_, highlight_window_, ShapeBounding, 0, 0, mask, ShapeSet );
					XFreePixmap( display_, mask );
					return;
				}
				// Lines: the window is cut to them, so the text between stays visible.
				const Pixmap mask = XCreateBitmapFromData( display_, highlight_window_, reinterpret_cast<const char*>( shaped.data() ), static_cast<unsigned>( w ), static_cast<unsigned>( h ) );
				XShapeCombineMask( display_, highlight_window_, ShapeBounding, 0, 0, mask, ShapeSet );
				XFreePixmap( display_, mask );
			}

			// Without a compositor a translucent fill is emulated: the pixels under the highlight are captured and shown
			// tinted. Where the previous highlight still covers the screen, its own capture stands in for it.
			void captureUnderlay( const Rect& rect )
			{
				const int                  w = rect.width;
				const int                  h = rect.height;
				std::vector<std::uint32_t> pixels( static_cast<std::size_t>( w ) * static_cast<std::size_t>( h ), 0xFF000000U );
				const Rect                 screen{ .x = 0, .y = 0, .width = DisplayWidth( display_, screen_ ), .height = DisplayHeight( display_, screen_ ) };
				const int                  x0 = std::max( rect.x, screen.x );
				const int                  y0 = std::max( rect.y, screen.y );
				const int                  x1 = std::min( rect.x + w, screen.x + screen.width );
				const int                  y1 = std::min( rect.y + h, screen.y + screen.height );
				if ( x1 > x0 && y1 > y0 )
				{
					if ( XImage* image = XGetImage( display_, root_, x0, y0, static_cast<unsigned>( x1 - x0 ), static_cast<unsigned>( y1 - y0 ), AllPlanes, ZPixmap ) )
					{
						const Channel red( image->red_mask );
						const Channel green( image->green_mask );
						const Channel blue( image->blue_mask );
						for ( int y = y0; y < y1; ++y )
						{
							for ( int x = x0; x < x1; ++x )
							{
								const unsigned long v                                                                                                       = XGetPixel( image, x - x0, y - y0 );
								const std::uint32_t r                                                                                                       = red( v );
								const std::uint32_t g                                                                                                       = green( v );
								const std::uint32_t b                                                                                                       = blue( v );
								pixels[( static_cast<std::size_t>( y - rect.y ) * static_cast<std::size_t>( w ) ) + static_cast<std::size_t>( x - rect.x )] = 0xFF000000U | ( r << 16U ) | ( g << 8U ) | b;
							}
						}
						XDestroyImage( image );
					}
				}
				if ( highlight_mapped_ && !underlay_.empty() )
				{
					const Rect& old = underlay_rect_;
					for ( int y = std::max( rect.y, old.y ); y < std::min( rect.y + h, old.y + old.height ); ++y )
					{
						for ( int x = std::max( rect.x, old.x ); x < std::min( rect.x + w, old.x + old.width ); ++x )
						{
							pixels[( static_cast<std::size_t>( y - rect.y ) * static_cast<std::size_t>( w ) ) + static_cast<std::size_t>( x - rect.x )] =
									underlay_[( static_cast<std::size_t>( y - old.y ) * static_cast<std::size_t>( old.width ) ) + static_cast<std::size_t>( x - old.x )];
						}
					}
				}

				auto gray = std::make_shared<std::vector<std::uint8_t>>( pixels.size() );
				for ( std::size_t i = 0; i < pixels.size(); ++i )
				{
					const std::uint32_t v = pixels[i];
					( *gray )[i]          = static_cast<std::uint8_t>( ( ( ( ( v >> 16U ) & 0xFFU ) * 299 ) + ( ( ( v >> 8U ) & 0xFFU ) * 587 ) + ( ( v & 0xFFU ) * 114 ) ) / 1000 );
				}
				underlay_      = std::move( pixels );
				underlay_rect_ = rect;
				underlay_gray_ = std::move( gray );
			}

			void
			wake() const
			{
				const std::uint64_t         one     = 1;
				[[maybe_unused]] const auto written = ::write( wake_fd_, &one, sizeof( one ) );
			}

			void runTasks()
			{
				std::vector<Task> tasks;
				{
					const std::scoped_lock lock( tasks_mutex_ );
					tasks.swap( tasks_ );
				}
				for ( auto& task : tasks )
				{
					task();
				}
			}

			// ARGB windows give rounded corners and translucency, but only look right under a compositor.
			void chooseVisual()
			{
				XVisualInfo info{};
				const bool  argb = wantsTransparency() && XMatchVisualInfo( display_, screen_, 32, TrueColor, &info ) != 0;
				transparent_.store( argb, std::memory_order_relaxed );
				if ( argb )
				{
					visual_   = info.visual;
					depth_    = 32;
					colormap_ = XCreateColormap( display_, root_, visual_, AllocNone );
				}
				else
				{
					visual_   = DefaultVisual( display_, screen_ );
					depth_    = DefaultDepth( display_, screen_ );
					colormap_ = DefaultColormap( display_, screen_ );
				}
			}

			[[nodiscard]] bool wantsTransparency() const
			{
				const bool running = XGetSelectionOwner( display_, atoms_->compositor_selection ) != None;
				return compositor_mode_ == config::Compositor::On || ( compositor_mode_ == config::Compositor::Auto && running );
			}

			// A compositor started or stopped, or the setting changed: our windows are made again with the matching visual.
			void refreshVisual()
			{
				if ( wantsTransparency() == transparent_ )
				{
					return;
				}
				hidePopup();
				hideHighlight();
				popup_surface_.reset();
				highlight_surface_.reset();
				for ( Window* window : { &popup_window_, &highlight_window_ } )
				{
					if ( *window != 0 )
					{
						XDestroyWindow( display_, *window );
						*window = 0;
					}
				}
				if ( colormap_ != DefaultColormap( display_, screen_ ) )
				{
					XFreeColormap( display_, colormap_ );
				}
				chooseVisual();
				publishOverlays();
				log::info( "overlays are now {}", transparent_ ? "translucent (compositor)" : "plain (no compositor)" );
			}

			Window createOverlay( long event_mask, bool tooltip )
			{
				XSetWindowAttributes attributes{};
				attributes.override_redirect = True;
				attributes.colormap          = colormap_;
				attributes.border_pixel      = 0;
				attributes.background_pixel  = 0;
				attributes.event_mask        = event_mask;
				attributes.save_under        = True;

				const Window window = XCreateWindow(
						display_,
						root_,
						0,
						0,
						1,
						1,
						0,
						depth_,
						InputOutput,
						visual_,
						CWOverrideRedirect | CWColormap | CWBorderPixel | CWBackPixel | CWEventMask | CWSaveUnder,
						&attributes
				);

				XClassHint  hint{};
				std::string res_name  = "lexiglance";
				std::string res_class = "Lexiglance";
				hint.res_name         = res_name.data();
				hint.res_class        = res_class.data();
				XSetClassHint( display_, window, &hint );

				// Never accept keyboard focus: the focused application keeps receiving every key.
				XWMHints wm_hints{};
				wm_hints.flags = InputHint;
				wm_hints.input = False;
				XSetWMHints( display_, window, &wm_hints );

				const Atom type = tooltip ? atoms_->net_wm_window_type_tooltip : atoms_->net_wm_window_type_popup;
				XChangeProperty( display_, window, atoms_->net_wm_window_type, XA_ATOM, 32, PropModeReplace, reinterpret_cast<const unsigned char*>( &type ), 1 );
				constexpr std::string_view title = "Lexiglance";
				XChangeProperty(
						display_,
						window,
						atoms_->net_wm_name,
						atoms_->utf8_string,
						8,
						PropModeReplace,
						reinterpret_cast<const unsigned char*>( title.data() ),
						static_cast<int>( title.size() )
				);
				return window;
			}

			// While the trigger is held the wheel changes the looked-up length, so it is kept from the application under
			// the pointer: a grab of the two wheel buttons only, from the moment the trigger goes down until it is let go.
			// Waiting for the popup let the first turns scroll the page while a slow capture (OCR) was still reading;
			// they are kept for the popup instead (Daemon::onAdjustLength).
			// A program that holds the pointer itself (a game) is served before this grab: grabDeviceWheel takes over there.
			void updateWheelGrab()
			{
				updateCatcher();
				const bool wanted = wheel_length_ && trigger_active_;
				if ( wanted == wheel_grabbed_ )
				{
					return;
				}
				wheel_grabbed_ = wanted;
				for ( const unsigned button : { Button4, Button5 } )
				{
					if ( wanted )
					{
						XGrabButton( display_, button, AnyModifier, root_, False, ButtonPressMask | ButtonReleaseMask, GrabModeAsync, GrabModeAsync, None, None );
					}
					else
					{
						XUngrabButton( display_, button, AnyModifier, root_ );
					}
				}
				if ( !wanted && wheel_at_device_ )
				{
					grabDeviceWheel( false );
				}
				wheel_escaped_ = false;
				// Not even the first turn scrolls the window underneath, which costs it its next turn.
				if ( wanted )
				{
					forgetScroll();
				}
				XFlush( display_ );
			}

			// No button grab holds back smooth scrolling: a leave and an enter make the window underneath drop the turn it read.
			// Best effort, so only when asked for (wheel_lock), and only measured on a real X server.
			void forgetScroll()
			{
				if ( !wheel_lock_ || !x11_session_ )
				{
					return;
				}
				if ( scroll_reset_ == 0 )
				{
					XSetWindowAttributes attributes{};
					attributes.override_redirect = True;
					// Larger than any screen.
					scroll_reset_ = XCreateWindow( display_, root_, 0, 0, 32767, 32767, 0, 0, InputOnly, nullptr, CWOverrideRedirect, &attributes );
				}
				XMapRaised( display_, scroll_reset_ );
				XUnmapWindow( display_, scroll_reset_ );
				XFlush( display_ );
			}

			// GNOME on Wayland: a native window gets the wheel unless an X11 window lies over it, so with wheel_lock a
			// transparent one covers the screen, below the popup, while the trigger is held over it. It takes clicks too.
			void updateCatcher()
			{
				const bool wanted = portal_ && wheel_lock_ && wheel_length_ && trigger_active_ && popup_mapped_ && ( catcher_mapped_ || where().native );
				if ( wanted == catcher_mapped_ )
				{
					return;
				}
				catcher_mapped_ = wanted;
				if ( !wanted )
				{
					// XWayland keeps the pointer where it last saw it over the catcher: still a native window until it moves.
					if ( const Where at = where(); at.native )
					{
						native_at_ = at.server;
					}
					XUnmapWindow( display_, catcher_window_ );
					XFlush( display_ );
					return;
				}
				if ( catcher_window_ == 0 )
				{
					catcher_window_ = createOverlay( NoEventMask, false );
				}
				XMoveResizeWindow( display_, catcher_window_, 0, 0, static_cast<unsigned>( DisplayWidth( display_, screen_ ) ), static_cast<unsigned>( DisplayHeight( display_, screen_ ) ) );
				XMapRaised( display_, catcher_window_ );
				for ( const Window above : { highlight_window_, popup_window_ } )
				{
					if ( above != 0 )
					{
						XRaiseWindow( display_, above );
					}
				}
				XFlush( display_ );
			}

			// Comes before a program that holds the pointer. Not taken from the start: smooth scrolling keeps every turn under it.
			void grabDeviceWheel( bool wanted )
			{
				std::array<unsigned char, XIMaskLen( XI_LASTEVENT )> none{};
				XIEventMask                                          mask{ .deviceid = XIAllDevices, .mask_len = static_cast<int>( none.size() ), .mask = none.data() };
				XIGrabModifiers                                      modifiers{ .modifiers = static_cast<int>( XIAnyModifier ), .status = 0 };
				for ( const int button : { 4, 5 } )
				{
					if ( wanted )
					{
						XIGrabButton( display_, XIAllDevices, button, root_, None, XIGrabModeAsync, XIGrabModeAsync, False, &mask, 1, &modifiers );
					}
					else
					{
						XIUngrabButton( display_, XIAllDevices, button, root_, 1, &modifiers );
					}
				}
				wheel_at_device_ = wanted;
			}

			// The window the desktop says has the keyboard, or 0 when the window manager does not tell.
			[[nodiscard]] Window activeWindow() const
			{
				int        format = 0;
				const auto data   = readProperty( display_, root_, atoms_->net_active_window, XA_WINDOW, format );
				if ( format != 32 || data.size() < sizeof( long ) )
				{
					return 0;
				}
				long value = 0;
				std::memcpy( &value, data.data(), sizeof( value ) );
				return static_cast<Window>( value );
			}

			// The popup follows the window its text came from: closing it, minimising it, leaving its workspace or
			// simply going somewhere else (Alt+Tab) closes the popup too. `shown`: a popup is up, so the window with
			// the keyboard is worth remembering even when the text came from nowhere in particular.
			void watchSource( Window window, bool shown = false )
			{
				// Our own windows never take the focus, so another window in front means the user has moved on.
				active_ = shown ? activeWindow() : 0;
				if ( window == source_ )
				{
					return;
				}
				if ( source_ != 0 )
				{
					XSelectInput( display_, source_, NoEventMask );
				}
				source_ = window;
				if ( source_ != 0 )
				{
					XSelectInput( display_, source_, StructureNotifyMask );
				}
			}

			void sourceClosed()
			{
				source_ = 0;
				active_ = 0;
				if ( events_.source_closed )
				{
					events_.source_closed();
				}
			}

			void ensurePopupWindow()
			{
				if ( popup_window_ != 0 )
				{
					return;
				}
				popup_window_ = createOverlay( ExposureMask | ButtonPressMask | ButtonReleaseMask | ButtonMotionMask, false );
				popup_surface_.reset( cairo_xlib_surface_create( display_, popup_window_, visual_, 1, 1 ) );
			}

			void ensureHighlightWindow()
			{
				if ( highlight_window_ != 0 )
				{
					return;
				}
				highlight_window_ = createOverlay( ExposureMask, true );
				highlight_surface_.reset( cairo_xlib_surface_create( display_, highlight_window_, visual_, 1, 1 ) );

				// Click-through: an empty input shape lets every click reach the application underneath.
				const XserverRegion empty = XFixesCreateRegion( display_, nullptr, 0 );
				XFixesSetWindowShapeRegion( display_, highlight_window_, ShapeInput, 0, 0, empty );
				XFixesDestroyRegion( display_, empty );
			}

			// Clicking an entry copies its headword. Owning CLIPBOARD is the ordinary X11 clipboard protocol.
			void copy( int content_y )
			{
				const auto* region = popup_.image ? popup_.image->regionAt( content_y ) : nullptr;
				if ( region == nullptr || region->text.empty() )
				{
					return;
				}
				clipboard_ = region->text;
				XSetSelectionOwner( display_, atoms_->clipboard, selection_window_, CurrentTime );
				showBadge( text::tr( "Copied ✓" ), std::chrono::milliseconds( 900 ) );
			}

			void click( int x, int content_y )
			{
				select_anchor_.reset();
				select_focus_.reset();
				log::debug( "popup click at {},{} (content)", x, content_y );
				if ( const auto* button = popup_.image ? popup_.image->buttonAt( x, content_y ) : nullptr )
				{
					if ( events_.popup_action )
					{
						events_.popup_action( button->entry, button->action );
					}
					return;
				}
				copy( content_y );
			}

			// The middle button plays an entry's pronunciation without aiming at the speaker.
			void playAt( int content_y )
			{
				const auto entry = popup_.image ? popup_.image->entryAt( content_y ) : std::nullopt;
				if ( entry && events_.popup_action )
				{
					log::debug( "popup middle click on entry {}", *entry );
					events_.popup_action( *entry, render::PopupAction::Audio );
				}
			}

			// Dragging with the selection button selects popup text; releasing copies it.
			void beginSelection( int x, int y )
			{
				if ( !popup_.image )
				{
					return;
				}
				selecting_     = true;
				select_press_  = { .x = x, .y = y };
				select_anchor_ = popup_.image->glyphAt( x, y + scroll_ );
				select_focus_.reset();
				paintPopup();
			}

			void extendSelection( int x, int y )
			{
				if ( !popup_.image || !select_anchor_ )
				{
					return;
				}
				// Dragging past the edges scrolls.
				const int max = std::max( 0, popup_.image->height() - popup_size_.height );
				if ( y < 0 )
				{
					scroll_ = std::max( 0, scroll_ - popup_.style.px( 12 ) );
				}
				else if ( y > popup_size_.height )
				{
					scroll_ = std::min( max, scroll_ + popup_.style.px( 12 ) );
				}
				if ( std::abs( x - select_press_.x ) + std::abs( y - select_press_.y ) >= 3 )
				{
					select_focus_ = popup_.image->glyphAt( x, y + scroll_ );
				}
				paintPopup();
			}

			void finishSelection()
			{
				selecting_ = false;
				if ( popup_.image && select_anchor_ && select_focus_ )
				{
					if ( std::string text = popup_.image->selectedText( *select_anchor_, *select_focus_ ); !text.empty() )
					{
						clipboard_ = std::move( text );
						XSetSelectionOwner( display_, atoms_->clipboard, selection_window_, CurrentTime );
						showBadge( text::tr( "Copied ✓" ), std::chrono::milliseconds( 900 ) );
						return;
					}
				}
				select_anchor_.reset();
				select_focus_.reset();
				paintPopup();
			}

			void serveSelection( const XSelectionRequestEvent& request )
			{
				XSelectionEvent reply{};
				reply.type      = SelectionNotify;
				reply.display   = request.display;
				reply.requestor = request.requestor;
				reply.selection = request.selection;
				reply.target    = request.target;
				reply.time      = request.time;
				reply.property  = None;

				// Obsolete clients leave the property unset and expect the target name to be used.
				const Atom property = request.property != None ? request.property : request.target;
				if ( request.selection == atoms_->clipboard && !clipboard_.empty() )
				{
					if ( request.target == atoms_->targets )
					{
						const std::array<Atom, 3> supported{ atoms_->targets, atoms_->utf8_string, XA_STRING };
						XChangeProperty( display_, request.requestor, property, XA_ATOM, 32, PropModeReplace, reinterpret_cast<const unsigned char*>( supported.data() ), static_cast<int>( supported.size() ) );
						reply.property = property;
					}
					else if ( request.target == atoms_->utf8_string || request.target == XA_STRING )
					{
						XChangeProperty( display_, request.requestor, property, request.target, 8, PropModeReplace, reinterpret_cast<const unsigned char*>( clipboard_.data() ), static_cast<int>( clipboard_.size() ) );
						reply.property = property;
					}
				}

				XEvent event{};
				event.xselection = reply;
				XSendEvent( display_, request.requestor, False, NoEventMask, &event );
			}

			void paintPopup()
			{
				if ( !popup_mapped_ || !popup_.image )
				{
					return;
				}
				const std::string_view badge = badge_until_ != Clock::time_point{} ? std::string_view( badge_ ) : std::string_view();
				cairo_t*               cr    = cairo_create( popup_surface_.get() );
				cairo_push_group( cr );
				render::composePopup( cr, *popup_.image, scroll_, popup_size_, popup_.style, badge );
				if ( select_anchor_ && select_focus_ )
				{
					render::drawSelection( cr, *popup_.image, *select_anchor_, *select_focus_, scroll_, popup_size_, popup_.style );
				}
				cairo_pop_group_to_source( cr );
				cairo_set_operator( cr, CAIRO_OPERATOR_SOURCE );
				cairo_paint( cr );
				cairo_destroy( cr );
				cairo_surface_flush( popup_surface_.get() );
			}

			void paintHighlight()
			{
				if ( !highlight_mapped_ )
				{
					return;
				}
				const auto& c  = highlight_color_;
				cairo_t*    cr = cairo_create( highlight_surface_.get() );
				cairo_set_operator( cr, CAIRO_OPERATOR_SOURCE );
				if ( transparent_ )
				{
					// With a compositor the look is drawn as it is: a translucent fill, or opaque lines on nothing.
					cairo_set_source_rgba( cr, 0.0, 0.0, 0.0, 0.0 );
					cairo_paint( cr );
					cairo_set_operator( cr, CAIRO_OPERATOR_OVER );
					render::drawHighlight( cr, pieceBoxes(), look_, c );
				}
				else if ( look_.shape == render::HighlightShape::Fill && marker_ )
				{
					// Without one the window shape does the drawing (see shapeHighlight()): a highlighter mark...
					cairo_set_source_rgb( cr, marker_color_.r, marker_color_.g, marker_color_.b );
					cairo_paint( cr );
				}
				else
				{
					// ... or the lines, or the dots of a fill on a textured background, in the colour.
					cairo_set_source_rgb( cr, c.r, c.g, c.b );
					cairo_paint( cr );
				}
				cairo_destroy( cr );
				cairo_surface_flush( highlight_surface_.get() );
			}

			Rect monitorAt( Point point )
			{
				Rect  best{ .x = 0, .y = 0, .width = DisplayWidth( display_, screen_ ), .height = DisplayHeight( display_, screen_ ) };
				int   count    = 0;
				auto* monitors = XRRGetMonitors( display_, root_, True, &count );
				for ( int i = 0; i < count; ++i )
				{
					const Rect rect{ .x = monitors[i].x, .y = monitors[i].y, .width = monitors[i].width, .height = monitors[i].height };
					if ( rect.contains( point ) )
					{
						best = rect;
						break;
					}
				}
				if ( monitors != nullptr )
				{
					XRRFreeMonitors( monitors );
				}
				return best;
			}

			// XSETTINGS (xsettingsd, xfsettingsd, gnome-settings-daemon) carries the GTK theme name and the font DPI.
			void loadDesktopSettings()
			{
				double dpi          = 96.0;
				double window_scale = 1.0;
				bool   dark         = false;

				if ( const char* resources = XResourceManagerString( display_ ); resources != nullptr )
				{
					const std::string_view text( resources );
					if ( const auto at = text.find( "Xft.dpi:" ); at != std::string_view::npos )
					{
						dpi = std::strtod( std::string( text.substr( at + 8, 16 ) ).c_str(), nullptr );
					}
				}

				xsettings_owner_ = XGetSelectionOwner( display_, atoms_->xsettings_selection );
				if ( xsettings_owner_ != None )
				{
					XSelectInput( display_, xsettings_owner_, PropertyChangeMask | StructureNotifyMask );
					int        format = 0;
					const auto data   = readProperty( display_, xsettings_owner_, atoms_->xsettings_settings, atoms_->xsettings_settings, format );
					parseXSettings( data, dpi, window_scale, dark );
				}
				else if ( const char* gtk_theme = std::getenv( "GTK_THEME" ); gtk_theme != nullptr )
				{
					dark = containsDark( gtk_theme );
				}

				if ( dpi < 48.0 || dpi > 480.0 )
				{
					dpi = 96.0;
				}
				// Quarter steps keep text crisp: 95 dpi must not become a blurry 0.99x.
				scale_.store( std::max( 0.5, std::round( dpi / 96.0 * window_scale * 4.0 ) / 4.0 ), std::memory_order_relaxed );
				dark_.store( dark, std::memory_order_relaxed );
			}

			static void parseXSettings( const std::vector<unsigned char>& data, double& dpi, double& window_scale, bool& dark )
			{
				if ( data.size() < 12 )
				{
					return;
				}
				const bool big_endian = data[0] != 0;
				const auto u16        = [&]( std::size_t at ) -> std::uint32_t {
					return big_endian ? ( std::uint32_t{ data[at] } << 8U ) | data[at + 1] : ( std::uint32_t{ data[at + 1] } << 8U ) | data[at];
				};
				const auto u32 = [&]( std::size_t at ) -> std::uint32_t { return big_endian ? ( u16( at ) << 16U ) | u16( at + 2 ) : ( u16( at + 2 ) << 16U ) | u16( at ); };
				const auto pad = []( std::size_t n ) { return ( n + 3 ) & ~std::size_t{ 3 }; };

				const std::uint32_t count    = u32( 8 );
				std::size_t         pos      = 12;
				bool                unscaled = false;
				for ( std::uint32_t i = 0; i < count && pos + 8 <= data.size(); ++i )
				{
					const unsigned char type        = data[pos];
					const std::size_t   name_length = u16( pos + 2 );
					if ( pos + 4 + pad( name_length ) + 4 > data.size() )
					{
						return;
					}
					const std::string name( reinterpret_cast<const char*>( data.data() + pos + 4 ), name_length );
					pos += 4 + pad( name_length ) + 4;

					if ( type == 0 && pos + 4 <= data.size() )
					{
						const auto value = static_cast<std::int32_t>( u32( pos ) );
						// GNOME's Xft/DPI already counts the window scale in, which Gdk/UnscaledDPI leaves out.
						if ( ( name == "Gdk/UnscaledDPI" || ( name == "Xft/DPI" && !unscaled ) ) && value > 0 )
						{
							dpi      = value / 1024.0;
							unscaled = unscaled || name == "Gdk/UnscaledDPI";
						}
						else if ( name == "Gdk/WindowScalingFactor" && value > 0 )
						{
							window_scale = value;
						}
						pos += 4;
					}
					else if ( type == 1 && pos + 4 <= data.size() )
					{
						const std::size_t length = u32( pos );
						if ( pos + 4 + length > data.size() )
						{
							return;
						}
						const std::string_view value( reinterpret_cast<const char*>( data.data() + pos + 4 ), length );
						if ( name == "Net/ThemeName" )
						{
							dark = containsDark( value );
						}
						pos += 4 + pad( length );
					}
					else
					{
						pos += 8;
					}
				}
			}

			void rebuildKeymap()
			{
				key_masks_.fill( 0 );
				int min = 0;
				int max = 0;
				XDisplayKeycodes( display_, &min, &max );
				int     per_code = 0;
				KeySym* symbols  = XGetKeyboardMapping( display_, static_cast<KeyCode>( min ), max - min + 1, &per_code );
				if ( symbols == nullptr )
				{
					return;
				}
				for ( int code = min; code <= max && code < 256; ++code )
				{
					for ( int level = 0; level < per_code; ++level )
					{
						const KeySym symbol = symbols[( ( code - min ) * per_code ) + level];
						for ( int key = 0; key <= static_cast<int>( config::Key::F12 ); ++key )
						{
							const auto matches = keysymsOf( static_cast<config::Key>( key ) );
							if ( std::ranges::contains( matches, symbol ) )
							{
								key_masks_[static_cast<std::size_t>( code )] |= 1U << static_cast<unsigned>( key );
							}
						}
					}
				}
				XFree( symbols );
			}

			void syncKeyboard()
			{
				std::array<char, 32> keys{};
				XQueryKeymap( display_, keys.data() );
				keys_down_.reset();
				for ( std::size_t code = 0; code < 256; ++code )
				{
					if ( ( static_cast<unsigned char>( keys[code / 8] ) & ( 1U << ( code % 8 ) ) ) != 0 )
					{
						keys_down_.set( code );
					}
				}
			}

			[[nodiscard]] bool isDown( config::Key key ) const
			{
				if ( config::isMouseButton( key ) )
				{
					const int button = buttonOf( key );
					return button > 0 && buttons_down_.test( static_cast<std::size_t>( button ) );
				}
				const unsigned bit = 1U << static_cast<unsigned>( key );
				for ( std::size_t code = 0; code < 256; ++code )
				{
					if ( keys_down_.test( code ) && ( key_masks_[code] & bit ) != 0 )
					{
						return true;
					}
				}
				return false;
			}

			// +1 or -1 for a key code that is a length key, else 0.
			[[nodiscard]] int lengthStep( std::size_t code ) const
			{
				for ( int key = 0; key <= static_cast<int>( config::Key::F12 ); ++key )
				{
					const int step = ( key_masks_[code] & ( 1U << static_cast<unsigned>( key ) ) ) != 0 ? length_keys_.step( static_cast<config::Key>( key ) ) : 0;
					if ( step != 0 )
					{
						return step;
					}
				}
				return 0;
			}

			[[nodiscard]] bool chordHeld() const
			{
				return portal_trigger_held_ || ( !chord_.empty() && std::ranges::all_of( chord_, [this]( const config::KeyGroup& group ) {
						   return std::ranges::any_of( group, [this]( config::Key key ) { return isDown( key ); } );
					   } ) );
			}

			// The sentence key is held too.
			[[nodiscard]] bool sentenceHeld() const
			{
				return portal_sentence_held_ || std::ranges::any_of( sentence_key_, [this]( config::Key key ) { return isDown( key ); } );
			}

			void updateTrigger()
			{
				const bool held     = chordHeld();
				const bool sentence = held && sentenceHeld();
				if ( held && trigger_active_ && sentence != sentence_held_ )
				{
					// Pressed over the text: looked at again, as a sentence to translate. Let go, the translation stays: the
					// daemon keeps it while the pointer is over what it translates.
					sentence_held_    = sentence;
					sentence_pressed_ = sentence;
					if ( sentence )
					{
						scan( true );
					}
				}
				if ( held && !trigger_active_ )
				{
					trigger_active_   = true;
					sentence_held_    = sentence;
					sentence_pressed_ = sentence;
					updateCast();
					updateWheelGrab();
					syncKeyboard();
					if ( events_.trigger_changed )
					{
						events_.trigger_changed( true );
					}
					scan( true );
				}
				else if ( !held && trigger_active_ )
				{
					trigger_active_   = false;
					sentence_held_    = false;
					sentence_pressed_ = false;
					scan_pending_     = false;
					updateWheelGrab();
					if ( !deferred_.empty() )
					{
						defer( { .scan = false } );
					}
					else if ( events_.trigger_released )
					{
						events_.trigger_released();
					}
					updateCast();
					if ( events_.trigger_changed )
					{
						events_.trigger_changed( false );
					}
				}
			}

			void scheduleScan()
			{
				if ( !scan_pending_ )
				{
					scan_pending_  = true;
					scan_deadline_ = std::max( Clock::now(), last_scan_ + delay_ );
				}
			}

			void scan( bool force )
			{
				scan_pending_ = false;
				last_scan_    = Clock::now();
				// Onto an ignored window or off it: the cast closes or opens.
				if ( portal_ && trigger_active_ )
				{
					updateCast();
				}
				if ( !deferred_.empty() || castPending() )
				{
					// A press waits for the cast's pointer; a move is looked at again when the pointer arrives.
					if ( force )
					{
						defer( { .scan = true, .sentence_held = sentence_held_, .sentence_pressed = std::exchange( sentence_pressed_, false ) } );
					}
					return;
				}

				const Where at = where();
				const int   x  = at.point.x;
				const int   y  = at.point.y;
				const int   dx = x - last_point_.x;
				const int   dy = y - last_point_.y;
				if ( !force && ( dx * dx ) + ( dy * dy ) < move_threshold_ * move_threshold_ )
				{
					return;
				}
				// A pointer flying across the screen is not reading anything: it is looked at again once it slows down,
				// instead of reading every spot it passes. The previous speed counts too, so turning round is not stopping.
				const auto   now     = Clock::now();
				const double elapsed = std::chrono::duration<double>( now - probe_time_ ).count();
				const double speed   = elapsed > 0.0 && elapsed < 0.25 ? std::hypot( x - probe_point_.x, y - probe_point_.y ) / elapsed : 0.0;
				const bool   flying  = !force && std::max( speed, probe_speed_ ) > fast_pointer * scaleFactor();
				probe_point_         = { .x = x, .y = y };
				probe_time_          = now;
				probe_speed_         = speed;
				if ( flying )
				{
					scan_pending_  = true;
					scan_deadline_ = now + settle_time;
					return;
				}
				last_point_ = { .x = x, .y = y };
				emitScan( at, sentence_held_, std::exchange( sentence_pressed_, false ), force );
			}

			// A press that waited for the cast's pointer, looked at where the pointer is now.
			void scanNow( bool sentence_held, bool sentence_pressed )
			{
				const Where at = where();
				last_point_    = at.point;
				probe_point_   = at.point;
				probe_time_    = Clock::now();
				emitScan( at, sentence_held, sentence_pressed, true );
			}

			// `press`: a press of the trigger or the sentence key asked for it, not a move.
			void emitScan( const Where& at, bool sentence_held, bool sentence_pressed, bool press )
			{
				// XWayland's pointer is out of date over native windows: nothing is read until the cast shows where it is.
				if ( kde_ && at.native && !castPointer() )
				{
					log::debug( "scan skipped: the screen cast doesn't show the pointer over this native window yet" );
					return;
				}
				WindowInfo window = at.native ? WindowInfo{} : windowInfo( at.child );
				if ( kde_ && cast_linger_.count() > 0 && !ignored( window.wm_class ) )
				{
					cast_until_ = Clock::now() + cast_linger_;
				}
				window.own    = at.child != 0 && ( at.child == popup_window_ || at.child == highlight_window_ );
				window.active = window.id != 0 && activeWindow() == window.id;
				log::trace( "scan at {},{}{}{}{}", at.point.x, at.point.y, at.native ? " (native window)" : "", sentence_pressed ? " (sentence key)" : "", press ? " (press)" : "" );
				if ( events_.scan )
				{
					if ( press && events_.pressed )
					{
						events_.pressed();
					}
					events_.scan( at.point, window, sentence_held, sentence_pressed );
				}
			}

			// Finds the client window (the one carrying WM_STATE) below a top-level frame.
			Window clientOf( Window frame, int depth = 0 )
			{
				int format = 0;
				if ( !readProperty( display_, frame, atoms_->wm_state, AnyPropertyType, format ).empty() )
				{
					return frame;
				}
				if ( depth > 3 )
				{
					return 0;
				}
				Window       root_return   = 0;
				Window       parent_return = 0;
				Window*      children      = nullptr;
				unsigned int count         = 0;
				if ( XQueryTree( display_, frame, &root_return, &parent_return, &children, &count ) == 0 )
				{
					return 0;
				}
				Window found = 0;
				for ( unsigned int i = count; i-- > 0 && found == 0; )
				{
					found = clientOf( children[i], depth + 1 );
				}
				if ( children != nullptr )
				{
					XFree( children );
				}
				return found;
			}

			WindowInfo windowInfo( Window frame )
			{
				if ( frame == 0 )
				{
					return {};
				}
				if ( const auto it = window_cache_.find( frame ); it != window_cache_.end() && Clock::now() - it->second.second < std::chrono::seconds( 5 ) )
				{
					return it->second.first;
				}
				if ( window_cache_.size() > 128 )
				{
					window_cache_.clear();
				}

				WindowInfo   info;
				const Window client = clientOf( frame );
				// Override-redirect windows (unmanaged Wine games, popups) have no client but carry these themselves.
				const Window target = client != 0 ? client : frame;
				info.id             = target;
				int  format         = 0;
				auto pid            = readProperty( display_, target, atoms_->net_wm_pid, XA_CARDINAL, format );
				if ( pid.size() >= sizeof( long ) )
				{
					long value = 0;
					std::memcpy( &value, pid.data(), sizeof( long ) );
					info.pid = static_cast<std::uint32_t>( value );
				}

				XClassHint hint{};
				if ( XGetClassHint( display_, target, &hint ) != 0 )
				{
					info.wm_class = hint.res_class != nullptr ? hint.res_class : "";
					if ( hint.res_name != nullptr )
					{
						info.wm_class = std::string( hint.res_name ) + "." + info.wm_class;
						XFree( hint.res_name );
					}
					if ( hint.res_class != nullptr )
					{
						XFree( hint.res_class );
					}
				}

				const auto states = readProperty( display_, target, atoms_->net_wm_state, XA_ATOM, format );
				for ( std::size_t i = 0; i + sizeof( long ) <= states.size(); i += sizeof( long ) )
				{
					long atom = 0;
					std::memcpy( &atom, states.data() + i, sizeof( long ) );
					info.fullscreen = info.fullscreen || std::cmp_equal( atom, atoms_->net_wm_state_fullscreen );
				}
				window_cache_[frame] = { info, Clock::now() };
				return info;
			}

			[[nodiscard]] std::string keyNameFor( std::size_t code ) const
			{
				for ( int key = 0; key <= static_cast<int>( config::Key::F12 ); ++key )
				{
					if ( ( key_masks_[code] & ( 1U << static_cast<unsigned>( key ) ) ) != 0 )
					{
						return std::string( config::displayKeyName( static_cast<config::Key>( key ) ) );
					}
				}
				return {};
			}

			void record( std::string name )
			{
				if ( !name.empty() && !std::ranges::contains( recorded_, name ) )
				{
					recorded_.push_back( std::move( name ) );
				}
			}

			// Recording ends when nothing that was recorded is still held.
			void finishRecordingIfReleased()
			{
				for ( std::size_t code = 0; code < 256; ++code )
				{
					if ( keys_down_.test( code ) && std::ranges::contains( recorded_, keyNameFor( code ) ) )
					{
						return;
					}
				}
				for ( const int button : { 2, 8, 9 } )
				{
					if ( buttons_down_.test( static_cast<std::size_t>( button ) ) )
					{
						return;
					}
				}
				if ( !recorded_.empty() )
				{
					auto done  = std::move( recording_ );
					recording_ = nullptr;
					done( std::exchange( recorded_, {} ) );
				}
			}

			[[nodiscard]] static std::string buttonName( int button )
			{
				switch ( button )
				{
					case 2:
						return "MouseMiddle";
					case 8:
						return "MouseBack";
					case 9:
						return "MouseForward";
					default:
						return {};
				}
			}

			// False when the key went to a chord being recorded.
			bool handleRawKey( bool pressed, const XIRawEvent& raw )
			{
				if ( raw.detail < 0 || raw.detail >= 256 )
				{
					return true;
				}
				const auto code     = static_cast<std::size_t>( raw.detail );
				const bool was_down = keys_down_.test( code );
				keys_down_.set( code, pressed );
				if ( recording_ )
				{
					if ( pressed )
					{
						record( keyNameFor( code ) );
					}
					else
					{
						finishRecordingIfReleased();
					}
					return false;
				}
				if ( !pressed && !was_down )
				{
					portalKeyReleased( code, static_cast<std::uint32_t>( raw.time ) );
				}
				// Only watched: the window underneath gets the key too. GNOME's native windows never show it here; KDE's do.
				if ( const int step = pressed && !was_down && trigger_active_ && ( !portal_ || kde_ ) && events_.adjust_length ? lengthStep( code ) : 0; step != 0 )
				{
					adjustLength( step );
				}
				return true;
			}

			void handleRaw( XGenericEventCookie& cookie )
			{
				last_input_.store( Clock::now().time_since_epoch().count(), std::memory_order_relaxed );
				const auto* raw = static_cast<const XIRawEvent*>( cookie.data );
				switch ( cookie.evtype )
				{
					case XI_RawKeyPress:
					case XI_RawKeyRelease:
						if ( handleRawKey( cookie.evtype == XI_RawKeyPress, *raw ) )
						{
							updateTrigger();
						}
						break;
					case XI_RawButtonPress:
					case XI_RawButtonRelease:
					{
						const bool pressed = cookie.evtype == XI_RawButtonPress;
						if ( raw->detail > 0 && raw->detail < 32 )
						{
							buttons_down_.set( static_cast<std::size_t>( raw->detail ), pressed );
						}
						if ( recording_ )
						{
							if ( pressed )
							{
								record( buttonName( raw->detail ) );
							}
							else
							{
								finishRecordingIfReleased();
							}
							break;
						}
						// With the trigger held, the wheel lengthens (up) or shortens (down) the looked-up text.
						if ( pressed && trigger_active_ && wheel_length_ && ( raw->detail == 4 || raw->detail == 5 ) && events_.adjust_length )
						{
							wheel_taken_ = false;
							log::trace( "wheel {} with the trigger held", raw->detail == 4 ? "up" : "down" );
							// A turn went past the grab before: the window underneath has to drop this one itself.
							if ( wheel_escaped_ )
							{
								forgetScroll();
							}
							adjustLength( raw->detail == 4 ? 1 : -1 );
						}
						// Our grab's turns have no release here. This one got past with no other button down: a program holds the pointer.
						else if ( !pressed && wheel_grabbed_ && !wheel_taken_ && ( raw->detail == 4 || raw->detail == 5 ) )
						{
							if ( !wheel_escaped_ )
							{
								wheel_escaped_ = true;
								forgetScroll();
							}
							if ( !wheel_at_device_ && ( buttons_down_ & ~wheel_buttons ).none() )
							{
								grabDeviceWheel( true );
							}
						}
						else if ( pressed && ( raw->detail == 4 || raw->detail == 5 ) && popup_mapped_ && events_.click_outside )
						{
							// Scrolling the page under the pointer leaves the text behind: close like a click outside.
							const Point at = pointer();
							if ( !popup_rect_.contains( at ) )
							{
								events_.click_outside( at );
							}
						}
						// Buttons 4-7 are the wheel; only real clicks dismiss the popup (wheel handled above).
						if ( pressed && ( raw->detail <= 3 || raw->detail >= 8 ) && events_.click_outside )
						{
							const Point at = pointer();
							if ( !( popup_mapped_ && popup_rect_.contains( at ) ) )
							{
								events_.click_outside( at );
							}
						}
						updateTrigger();
						break;
					}
					case XI_RawMotion:
						native_at_.reset();
						if ( trigger_active_ )
						{
							scheduleScan();
						}
						break;
					default:
						break;
				}
			}

			void requestSelection( Time timestamp )
			{
				XConvertSelection( display_, XA_PRIMARY, atoms_->utf8_string, atoms_->selection_property, selection_window_, timestamp );
			}

			void receiveSelection( const XSelectionEvent& event )
			{
				if ( event.property == None )
				{
					return;
				}
				int        format = 0;
				const auto data   = readProperty( display_, selection_window_, atoms_->selection_property, AnyPropertyType, format );
				XDeleteProperty( display_, selection_window_, atoms_->selection_property );
				if ( format != 8 || data.empty() || !events_.selection )
				{
					return;
				}
				if ( selection_mode_ == config::SelectionMode::WithTrigger && !trigger_active_ )
				{
					return;
				}
				events_.selection( std::string( data.begin(), data.end() ), pointer() );
			}

			void handle( XEvent& event )
			{
				if ( event.type == GenericEvent && event.xcookie.extension == xi_opcode_ )
				{
					if ( XGetEventData( display_, &event.xcookie ) != 0 )
					{
						handleRaw( event.xcookie );
						XFreeEventData( display_, &event.xcookie );
					}
					return;
				}

				if ( event.type == xfixes_event_ + XFixesSelectionNotify )
				{
					const auto& notify = *reinterpret_cast<const XFixesSelectionNotifyEvent*>( &event );
					if ( notify.selection == atoms_->compositor_selection )
					{
						refreshVisual();
						return;
					}
					if ( notify.selection == XA_PRIMARY && notify.owner != None && selection_mode_ != config::SelectionMode::Off )
					{
						requestSelection( notify.selection_timestamp );
					}
					return;
				}

				switch ( event.type )
				{
					case Expose:
						if ( event.xexpose.count == 0 )
						{
							if ( event.xexpose.window == popup_window_ )
							{
								paintPopup();
							}
							else if ( event.xexpose.window == highlight_window_ )
							{
								paintHighlight();
							}
						}
						break;
					case ButtonPress:
						// Only the wheel grab reports to the root window.
						if ( event.xbutton.window == root_ )
						{
							wheel_taken_ = true;
						}
						if ( event.xbutton.window == popup_window_ && popup_.image )
						{
							const int step = popup_.style.px( 56 );
							const int max  = std::max( 0, popup_.image->height() - popup_size_.height );
							if ( event.xbutton.button == Button4 )
							{
								scroll_ = std::max( 0, scroll_ - step );
							}
							else if ( event.xbutton.button == Button5 )
							{
								scroll_ = std::min( max, scroll_ + step );
							}
							else if ( event.xbutton.button == Button1 )
							{
								click( event.xbutton.x, event.xbutton.y + scroll_ );
							}
							else if ( event.xbutton.button == select_button_ )
							{
								beginSelection( event.xbutton.x, event.xbutton.y );
							}
							// The middle button is free unless it is the one that selects text.
							else if ( event.xbutton.button == Button2 )
							{
								playAt( event.xbutton.y + scroll_ );
							}
							paintPopup();
						}
						break;
					case MotionNotify:
						if ( event.xmotion.window == popup_window_ && selecting_ )
						{
							// Only the newest position matters.
							XEvent newer{};
							while ( XCheckTypedWindowEvent( display_, popup_window_, MotionNotify, &newer ) != 0 )
							{
								event = newer;
							}
							extendSelection( event.xmotion.x, event.xmotion.y );
						}
						break;
					case ButtonRelease:
						if ( event.xbutton.window == popup_window_ && selecting_ && event.xbutton.button == select_button_ )
						{
							finishSelection();
						}
						break;
					case SelectionNotify:
						receiveSelection( event.xselection );
						break;
					case SelectionRequest:
						serveSelection( event.xselectionrequest );
						break;
					case SelectionClear:
						if ( event.xselectionclear.selection == atoms_->clipboard )
						{
							clipboard_.clear();
						}
						break;
					case PropertyNotify:
						if ( event.xproperty.window == xsettings_owner_ && event.xproperty.atom == atoms_->xsettings_settings )
						{
							loadDesktopSettings();
						}
						else if ( event.xproperty.window == root_ && event.xproperty.atom == atoms_->net_active_window )
						{
							activeWindowChanged();
						}
						break;
					case MappingNotify:
						XRefreshKeyboardMapping( &event.xmapping );
						rebuildKeymap();
						break;
					case UnmapNotify:
						if ( source_ != 0 && event.xunmap.window == source_ )
						{
							sourceClosed();
						}
						break;
					case DestroyNotify:
						if ( source_ != 0 && event.xdestroywindow.window == source_ )
						{
							sourceClosed();
						}
						if ( event.xdestroywindow.window == xsettings_owner_ )
						{
							loadDesktopSettings();
						}
						window_cache_.erase( event.xdestroywindow.window );
						break;
					default:
						break;
				}
			}

			// Wayland without a native backend: the trigger and the screen through the desktop portal.
			std::unique_ptr<Portal> portal_;
			bool                    kde_ = false; // Keys through KWin's Legacy X11 App Support, only the screen through the portal.
			std::atomic<bool>       portal_changed_{ false };
			PortalKey               portal_trigger_{ true };
			PortalKey               portal_sentence_{ false };
			bool                    portal_trigger_held_  = false;
			bool                    portal_sentence_held_ = false;
			bool                    trigger_by_sentence_  = false;
			// The shortcuts bound, and the keys asked for them.
			std::string           trigger_id_;
			std::string           sentence_id_;
			std::string           trigger_wanted_;
			std::string           sentence_wanted_;
			std::vector<Deferred> deferred_;
			Clock::time_point     deferred_since_;
			Clock::time_point     deferred_until_;
			bool                  cast_wanted_ = false;
			Clock::time_point     cast_until_;
			Point                 cast_point_;
			Window                catcher_window_ = 0;
			bool                  catcher_mapped_ = false;
			bool                  wheel_lock_     = false;
			std::optional<Point>  native_at_;
			// From the configuration: how long the cast stays open after a lookup (KDE), and "Ignored windows".
			std::chrono::milliseconds cast_linger_{ 2000 };
			std::vector<std::string>  ignored_;

			Display*               display_ = nullptr;
			int                    screen_  = 0;
			Window                 root_    = 0;
			std::unique_ptr<Atoms> atoms_;
			int                    xi_opcode_    = -1;
			int                    xfixes_event_ = 0;
			int                    wake_fd_      = -1;

			Visual*           visual_   = nullptr;
			Colormap          colormap_ = 0;
			int               depth_    = 24;
			std::atomic<bool> transparent_{ false };

			Window     popup_window_ = 0;
			SurfacePtr popup_surface_;
			bool       popup_mapped_ = false;
			Window     source_       = 0;
			// The window that had the keyboard when the popup opened; the popup goes when another one takes it.
			Window            active_ = 0;
			PopupContent      popup_;
			render::PopupSize popup_size_;
			Rect              popup_rect_;
			int               scroll_         = 0;
			int               popup_offset_x_ = 0;
			int               popup_offset_y_ = 10;

			Window     highlight_window_ = 0;
			SurfacePtr highlight_surface_;
			bool       highlight_mapped_ = false;
			Rect       highlight_rect_;
			// The highlight's pieces, a line of text each, in the window's coordinates.
			std::vector<Rect> highlight_pieces_;
			render::Color     highlight_color_;

			Window selection_window_ = 0;
			Window xsettings_owner_  = 0;

			std::string       clipboard_;
			Clock::time_point badge_until_;
			std::string       badge_;

			config::KeyChord chord_;
			// Held with the trigger, the sentence under the pointer is translated.
			config::KeyGroup   sentence_key_;
			config::LengthKeys length_keys_;
			bool               sentence_held_ = false;
			// The sentence key went down and the scan it asked for has not gone out yet.
			bool                           sentence_pressed_ = false;
			std::array<std::uint32_t, 256> key_masks_{};
			std::bitset<256>               keys_down_;
			std::bitset<32>                buttons_down_;
			bool                           trigger_active_ = false;
			config::SelectionMode          selection_mode_ = config::SelectionMode::Off;

			std::chrono::milliseconds delay_{ 20 };
			int                       move_threshold_ = 3;
			bool                      scan_pending_   = false;
			Clock::time_point         scan_deadline_;
			Clock::time_point         last_scan_;
			Clock::time_point         probe_time_;
			Point                     probe_point_;
			double                    probe_speed_ = 0.0;
			Point                     last_point_{ .x = INT_MIN / 2, .y = INT_MIN / 2 };

			std::unordered_map<Window, std::pair<WindowInfo, Clock::time_point>> window_cache_;

			std::function<void( std::vector<std::string> )> recording_;
			std::vector<std::string>                        recorded_;

			Events                                                              events_;
			std::mutex                                                          tasks_mutex_;
			std::mutex                                                          overlays_mutex_;
			std::vector<Overlay>                                                overlays_;
			render::HighlightLook                                               look_;
			int                                                                 highlight_lines_ = 0;
			config::PopupPlacement                                              placement_       = config::PopupPlacement::BelowText;
			config::Compositor                                                  compositor_mode_ = config::Compositor::Auto;
			bool                                                                highlight_auto_  = false;
			bool                                                                wheel_length_    = true;
			bool                                                                wheel_grabbed_   = false;
			bool                                                                wheel_taken_     = false;
			bool                                                                wheel_at_device_ = false;
			bool                                                                wheel_escaped_   = false;
			Window                                                              scroll_reset_    = 0;
			bool                                                                x11_session_     = currentSession().wayland.empty();
			bool                                                                marker_          = false;
			render::Color                                                       marker_color_;
			unsigned                                                            select_button_ = Button3;
			bool                                                                selecting_     = false;
			Point                                                               select_press_;
			std::optional<std::size_t>                                          select_anchor_;
			std::optional<std::size_t>                                          select_focus_;
			std::vector<std::uint32_t>                                          underlay_;
			std::vector<std::pair<Rect, std::chrono::steady_clock::time_point>> vacated_;
			Rect                                                                underlay_rect_;
			std::shared_ptr<const std::vector<std::uint8_t>>                    underlay_gray_;
			std::vector<Task>                                                   tasks_;
			std::atomic<bool>                                                   quit_{ false };
			std::atomic<double>                                                 scale_{ 1.0 };
			std::atomic<bool>                                                   dark_{ false };
			std::atomic<Clock::rep>                                             last_input_{ 0 };
		};

	} // namespace

	Result<std::unique_ptr<Backend>> createX11Backend()
	{
		auto backend = std::make_unique<X11Backend>();
		if ( auto opened = backend->open(); !opened )
		{
			return std::unexpected( opened.error() );
		}
		return backend;
	}

} // namespace lexiglance::platform
