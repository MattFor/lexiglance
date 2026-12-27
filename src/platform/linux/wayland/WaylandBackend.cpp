#include "WaylandBackend.h"

#ifdef LEXIGLANCE_HAVE_ATSPI
	#include "../AtspiCapture.h"
#endif
#include "../../Capture.h"
#include "../../ocr/OcrCapture.h"
#include "HyprlandIpc.h"
#include "WlrScreen.h"

#include <lexiglance/config/Keys.h>
#include <lexiglance/core/Json.h>
#include <lexiglance/core/Log.h>
#include <lexiglance/language/Language.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <poll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cairo.h>
#include <hyprland-global-shortcuts-v1-client-protocol.h>
#include <linux/input-event-codes.h>
#include <fcntl.h>
#include <viewporter-client-protocol.h>
#include <wayland-client.h>
#include <wlr-data-control-unstable-v1-client-protocol.h>
#include <wlr-layer-shell-unstable-v1-client-protocol.h>

namespace lexiglance::platform
{

	namespace
	{

		using Clock = std::chrono::steady_clock;

		// As on X11: pointer speed above which nothing is looked up, and the pause after it.
		constexpr double fast_pointer = 1500.0;
		constexpr auto   settle_time  = std::chrono::milliseconds( 40 );
		// Wayland tells only the window under the pointer where it is: while the trigger is held it is asked this often.
		constexpr auto pointer_poll = std::chrono::milliseconds( 8 );

		constexpr std::string_view app_id     = "io.github.mattfor.lexiglance";
		constexpr std::string_view wheel_up   = "wheel_up";
		constexpr std::string_view wheel_down = "wheel_down";
		// The wheel while the trigger is held: kept from the window underneath.
		constexpr std::string_view wheel_up_kept   = "wheel_up_kept";
		constexpr std::string_view wheel_down_kept = "wheel_down_kept";
		// hyprland.conf configurations: the submap the wheel is kept in.
		constexpr std::string_view keep_submap = "lexiglance";

		std::string bindEntry( std::string_view submap, std::string_view key, std::string_view dispatcher, std::string_view arg )
		{
			return std::format( "{}\x1f{}\x1f{}\x1f{}", submap, key, dispatcher, arg );
		}

		// The names Hyprland binds a key by: X11's keysyms, or the evdev codes of the mouse buttons.
		std::vector<std::string_view> keysymsOf( config::Key key )
		{
			using config::Key;
			static constexpr std::array<std::string_view, 12> functions{ "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12" };
			switch ( key )
			{
				case Key::ShiftL:
					return { "Shift_L" };
				case Key::ShiftR:
					return { "Shift_R" };
				case Key::ControlL:
					return { "Control_L" };
				case Key::ControlR:
					return { "Control_R" };
				case Key::AltL:
					return { "Alt_L", "Meta_L" };
				case Key::AltR:
					return { "Alt_R", "Meta_R", "ISO_Level3_Shift" };
				case Key::SuperL:
					return { "Super_L" };
				case Key::SuperR:
					return { "Super_R" };
				case Key::CapsLock:
					return { "Caps_Lock" };
				case Key::Menu:
					return { "Menu" };
				case Key::Space:
					return { "space" };
				case Key::Tab:
					return { "Tab" };
				case Key::Escape:
					return { "Escape" };
				case Key::MouseLeft:
					return { "mouse:272" };
				case Key::MouseRight:
					return { "mouse:273" };
				case Key::MouseMiddle:
					return { "mouse:274" };
				case Key::MouseBack:
					return { "mouse:275" };
				case Key::MouseForward:
					return { "mouse:276" };
				default:
					break;
			}
			if ( key >= Key::F1 && key <= Key::F12 )
			{
				return { functions.at( static_cast<std::size_t>( key ) - static_cast<std::size_t>( Key::F1 ) ) };
			}
			return {};
		}

		constexpr auto last_key = static_cast<int>( config::Key::MouseForward );

		std::optional<config::Key> keyNamed( std::string_view name )
		{
			for ( int key = 0; key <= last_key; ++key )
			{
				if ( config::keyName( static_cast<config::Key>( key ) ) == name )
				{
					return static_cast<config::Key>( key );
				}
			}
			return std::nullopt;
		}

		// Other Lexiglance daemons running now (each with a settings folder of its own): their binds stay.
		std::string otherDaemons()
		{
			std::string     pids;
			std::error_code error;
			for ( const auto& entry : std::filesystem::directory_iterator( "/proc", error ) )
			{
				const std::string name = entry.path().filename().string();
				if ( name.empty() || !std::ranges::all_of( name, []( char c ) { return c >= '0' && c <= '9'; } ) || name == std::to_string( ::getpid() ) )
				{
					continue;
				}
				std::ifstream comm( entry.path() / "comm" );
				std::string   command;
				if ( std::getline( comm, command ) && command == "lexiglanced" )
				{
					pids += std::format( "[{}] = true, ", name );
				}
			}
			return pids;
		}

		// A wl_shm buffer Cairo draws into.
		class ShmBuffer
		{
		public:
			ShmBuffer( wl_shm* shm, int width, int height ) :
				width_( width ),
				height_( height )
			{
				const int         stride = cairo_format_stride_for_width( CAIRO_FORMAT_ARGB32, width );
				const std::size_t size   = static_cast<std::size_t>( stride ) * static_cast<std::size_t>( height );
				const int         fd     = ::memfd_create( "lexiglance", MFD_CLOEXEC );
				if ( fd < 0 || ::ftruncate( fd, static_cast<off_t>( size ) ) != 0 )
				{
					if ( fd >= 0 )
					{
						::close( fd );
					}
					return;
				}
				void* data = ::mmap( nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0 );
				if ( data == MAP_FAILED )
				{
					::close( fd );
					return;
				}
				data_             = data;
				size_             = size;
				wl_shm_pool* pool = wl_shm_create_pool( shm, fd, static_cast<std::int32_t>( size ) );
				buffer_           = wl_shm_pool_create_buffer( pool, 0, width, height, stride, WL_SHM_FORMAT_ARGB8888 );
				wl_shm_pool_destroy( pool );
				::close( fd );
				static constexpr wl_buffer_listener listener{ .release = []( void* self, wl_buffer* /*buffer*/ ) { static_cast<ShmBuffer*>( self )->busy_ = false; } };
				wl_buffer_add_listener( buffer_, &listener, this );
				surface_ = cairo_image_surface_create_for_data( static_cast<unsigned char*>( data ), CAIRO_FORMAT_ARGB32, width, height, stride );
			}

			~ShmBuffer()
			{
				if ( surface_ != nullptr )
				{
					cairo_surface_destroy( surface_ );
				}
				if ( buffer_ != nullptr )
				{
					wl_buffer_destroy( buffer_ );
				}
				if ( data_ != nullptr )
				{
					::munmap( data_, size_ );
				}
			}

			ShmBuffer( const ShmBuffer& )            = delete;
			ShmBuffer& operator=( const ShmBuffer& ) = delete;
			ShmBuffer( ShmBuffer&& )                 = delete;
			ShmBuffer& operator=( ShmBuffer&& )      = delete;

			[[nodiscard]] bool fits( int width, int height ) const noexcept
			{
				return surface_ != nullptr && width == width_ && height == height_;
			}

			[[nodiscard]] bool busy() const noexcept
			{
				return busy_;
			}

			[[nodiscard]] cairo_surface_t* surface() const noexcept
			{
				return surface_;
			}

			// Hands the buffer to the compositor until it releases it.
			wl_buffer* attach() noexcept
			{
				cairo_surface_flush( surface_ );
				busy_ = true;
				return buffer_;
			}

		private:
			int              width_   = 0;
			int              height_  = 0;
			void*            data_    = nullptr;
			std::size_t      size_    = 0;
			wl_buffer*       buffer_  = nullptr;
			cairo_surface_t* surface_ = nullptr;
			bool             busy_    = false;
		};

		// A surface on the layer shell's overlay layer, over every window, fullscreen ones too. Destroyed when hidden.
		struct Layer
		{
			wl_surface*            surface    = nullptr;
			zwlr_layer_surface_v1* layer      = nullptr;
			wp_viewport*           viewport   = nullptr;
			wl_output*             output     = nullptr;
			bool                   configured = false;
			// Drawn once the compositor has sent the first configure.
			bool dirty = false;
			// Logical pixels, and the scale of the monitor it is on.
			Rect                                    rect;
			double                                  scale = 1.0;
			std::vector<std::unique_ptr<ShmBuffer>> buffers;

			[[nodiscard]] bool shown() const noexcept
			{
				return layer != nullptr;
			}
		};

		struct Output
		{
			wl_output*    output = nullptr;
			std::uint32_t global = 0;
			std::string   name;
		};

		class WaylandBackend;

		// A Hyprland global shortcut: the daemon's binds point the keys at it, and it reports their presses.
		struct Shortcut
		{
			WaylandBackend*              backend = nullptr;
			std::string                  name;
			hyprland_global_shortcut_v1* object = nullptr;
		};

		class WaylandBackend final : public Backend
		{
		public:
			WaylandBackend() = default;

			~WaylandBackend() override
			{
				if ( prepared_ && lua_ )
				{
					// Gone with the daemon; whatever is left the next one removes.
					( void )eval( std::format( "if lexiglance_drop then lexiglance_drop({}) end", ::getpid() ) );
				}
				else if ( kept_ )
				{
					( void )hyprland::request( std::format( "[[BATCH]]dispatch submap reset;keyword binds:scroll_event_delay {}", scroll_delay_ ) );
				}
				destroyLayer( popup_layer_ );
				destroyLayer( highlight_layer_ );
				endSelectionRead();
				for ( const auto& [offer, types] : offers_ )
				{
					zwlr_data_control_offer_v1_destroy( offer );
				}
				if ( clipboard_source_ != nullptr )
				{
					zwlr_data_control_source_v1_destroy( clipboard_source_ );
				}
				if ( data_device_ != nullptr )
				{
					zwlr_data_control_device_v1_destroy( data_device_ );
				}
				if ( data_control_ != nullptr )
				{
					zwlr_data_control_manager_v1_destroy( data_control_ );
				}
				for ( auto& [name, shortcut] : shortcuts_ )
				{
					hyprland_global_shortcut_v1_destroy( shortcut->object );
				}
				for ( const Output& output : outputs_ )
				{
					wl_output_release( output.output );
				}
				if ( pointer_ != nullptr )
				{
					wl_pointer_release( pointer_ );
				}
				if ( seat_ != nullptr )
				{
					wl_seat_release( seat_ );
				}
				if ( viewporter_ != nullptr )
				{
					wp_viewporter_destroy( viewporter_ );
				}
				if ( layer_shell_ != nullptr )
				{
					zwlr_layer_shell_v1_destroy( layer_shell_ );
				}
				if ( shm_ != nullptr )
				{
					wl_shm_destroy( shm_ );
				}
				if ( compositor_ != nullptr )
				{
					wl_compositor_destroy( compositor_ );
				}
				if ( shortcuts_manager_ != nullptr )
				{
					hyprland_global_shortcuts_manager_v1_destroy( shortcuts_manager_ );
				}
				if ( registry_ != nullptr )
				{
					wl_registry_destroy( registry_ );
				}
				if ( sync_queue_ != nullptr )
				{
					wl_event_queue_destroy( sync_queue_ );
				}
				if ( display_ != nullptr )
				{
					wl_display_disconnect( display_ );
				}
				for ( const int fd : { wake_fd_, events_fd_ } )
				{
					if ( fd >= 0 )
					{
						::close( fd );
					}
				}
			}

			WaylandBackend( const WaylandBackend& )            = delete;
			WaylandBackend& operator=( const WaylandBackend& ) = delete;
			WaylandBackend( WaylandBackend&& )                 = delete;
			WaylandBackend& operator=( WaylandBackend&& )      = delete;

			[[nodiscard]] std::string_view name() const noexcept override
			{
				return "wayland";
			}

			Result<> open()
			{
				const auto version = hyprland::request( "j/version" );
				if ( !version )
				{
					return fail( "Hyprland's socket doesn't answer" );
				}
				if ( const auto parsed = json::Document::parse( *version ) )
				{
					hyprland_version_ = parsed->root()["version"].asString();
					// Before 0.56 Hyprland bound mouse_up to the wheel turned down, and the other way round.
					int major = 0;
					int minor = 0;
					if ( const auto [end, error] = std::from_chars( hyprland_version_.data(), hyprland_version_.data() + hyprland_version_.size(), major ); error == std::errc{} && end != hyprland_version_.data() + hyprland_version_.size() && *end == '.' )
					{
						std::from_chars( end + 1, hyprland_version_.data() + hyprland_version_.size(), minor );
						wheel_swapped_ = major == 0 && minor < 56;
					}
				}
				// Lua configurations (hyprland.lua, Hyprland 0.55 and newer) take binds that can be removed; hyprland.conf
				// (hyprlang, up to 0.56) answers "unknown request" or an error, and gets binds made with keyword.
				const auto lua = eval( "return" );
				lua_           = lua && *lua == "ok";

				display_ = wl_display_connect( nullptr );
				if ( display_ == nullptr )
				{
					return fail( "cannot connect to the Wayland display" );
				}
				sync_queue_ = wl_display_create_queue( display_ );
				registry_   = wl_display_get_registry( display_ );
				static constexpr wl_registry_listener registry_listener{ .global = &WaylandBackend::onGlobal, .global_remove = &WaylandBackend::onGlobalRemove };
				wl_registry_add_listener( registry_, &registry_listener, this );
				if ( wl_display_roundtrip( display_ ) < 0 )
				{
					return fail( "the Wayland display closed the connection" );
				}
				if ( shortcuts_manager_ == nullptr )
				{
					return fail( "the compositor has no hyprland_global_shortcuts_manager_v1" );
				}
				if ( compositor_ == nullptr || shm_ == nullptr || layer_shell_ == nullptr )
				{
					return fail( "the compositor has no layer shell (zwlr_layer_shell_v1)" );
				}
				// The outputs' names.
				wl_display_roundtrip( display_ );
				if ( data_control_ != nullptr && seat_ != nullptr )
				{
					data_device_ = zwlr_data_control_manager_v1_get_data_device( data_control_, seat_ );
					static constexpr zwlr_data_control_device_v1_listener listener{
						.data_offer = &WaylandBackend::onDataOffer,
						.selection  = []( void* data, zwlr_data_control_device_v1*, zwlr_data_control_offer_v1* offer ) { static_cast<WaylandBackend*>( data )->dropOffer( offer ); },
						.finished          = &WaylandBackend::onDataDeviceFinished,
						.primary_selection = &WaylandBackend::onPrimarySelection,
					};
					zwlr_data_control_device_v1_add_listener( data_device_, &listener, this );
				}
				else
				{
					log::warn( "wayland: the compositor has no data-control (version 2): no selection lookups and no copying from popups" );
				}

				wake_fd_ = ::eventfd( 0, EFD_CLOEXEC | EFD_NONBLOCK );
				if ( wake_fd_ < 0 )
				{
					return fail( "eventfd failed" );
				}
				events_fd_ = hyprland::connectEvents();
				if ( events_fd_ < 0 )
				{
					log::warn( "wayland: Hyprland's event socket can't be opened; binds come back after a configuration reload only with a restart" );
				}
				if ( !prepareBinds() )
				{
					return fail( "Hyprland refused the key binds: {}", binds_problem_ );
				}
				refreshScale( hyprland::cursor().value_or( Point{} ) );
				if ( const char* theme = std::getenv( "GTK_THEME" ); theme != nullptr )
				{
					dark_.store( std::string_view( theme ).contains( "dark" ) || std::string_view( theme ).contains( "Dark" ), std::memory_order_relaxed );
				}
				return {};
			}

			Result<> start( Events events ) override
			{
				events_ = std::move( events );
				return {};
			}

			void run() override
			{
				std::string pending;
				while ( !quit_.load( std::memory_order_acquire ) )
				{
					runTasks();
					while ( wl_display_prepare_read( display_ ) != 0 )
					{
						wl_display_dispatch_pending( display_ );
					}
					wl_display_flush( display_ );

					const auto now     = Clock::now();
					int        timeout = -1;
					const auto until   = [&]( Clock::time_point at ) {
						const auto wait = std::chrono::ceil<std::chrono::milliseconds>( at - now ).count();
						const int  ms   = static_cast<int>( std::max<long long>( 0, wait ) );
						timeout         = timeout < 0 ? ms : std::min( timeout, ms );
					};
					if ( scan_pending_ )
					{
						until( scan_deadline_ );
					}
					if ( badge_until_ != Clock::time_point{} )
					{
						until( badge_until_ );
					}
					if ( trigger_active_ )
					{
						until( next_poll_ );
					}

					std::array<pollfd, 4> fds{ {
							{ .fd = wl_display_get_fd( display_ ), .events = POLLIN, .revents = 0 },
							{ .fd = wake_fd_, .events = POLLIN, .revents = 0 },
							{ .fd = events_fd_, .events = POLLIN, .revents = 0 },
							{ .fd = selection_fd_, .events = POLLIN, .revents = 0 },
					} };
					( void )::poll( fds.data(), fds.size(), timeout );
					if ( ( fds[0].revents & POLLIN ) != 0 )
					{
						wl_display_read_events( display_ );
					}
					else
					{
						wl_display_cancel_read( display_ );
					}
					if ( wl_display_dispatch_pending( display_ ) < 0 )
					{
						lostDisplay();
					}
					if ( ( fds[1].revents & POLLIN ) != 0 )
					{
						std::uint64_t               value   = 0;
						[[maybe_unused]] const auto drained = ::read( wake_fd_, &value, sizeof( value ) );
					}
					if ( ( fds[2].revents & ( POLLIN | POLLHUP ) ) != 0 )
					{
						readEvents( pending );
					}
					if ( selection_fd_ >= 0 && ( fds[3].revents & ( POLLIN | POLLHUP | POLLERR ) ) != 0 )
					{
						readSelection();
					}

					const auto later = Clock::now();
					if ( trigger_active_ && later >= next_poll_ )
					{
						pollPointer();
					}
					if ( scan_pending_ && later >= scan_deadline_ )
					{
						scan( false );
					}
					if ( badge_until_ != Clock::time_point{} && later >= badge_until_ )
					{
						badge_until_ = {};
						paintPopup();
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
				highlight_auto_ = config.popup.highlight_auto;
				wheel_length_   = config.scan.wheel_length;
				select_button_  = config.popup.select_button == config::MouseButton::Middle ? BTN_MIDDLE : BTN_RIGHT;
				if ( const auto look = lookFor( config.popup ); look != look_ )
				{
					look_ = look;
					hideHighlight();
				}
				placement_ = config.popup.placement;
				syncBinds();
				if ( !recording_ )
				{
					updateTrigger();
				}
			}

			void showPopup( PopupContent content ) override
			{
				if ( !content.image )
				{
					return;
				}
				const Rect before = popup_visible_ ? popup_rect_ : Rect{};
				watchSource( static_cast<std::uint64_t>( content.source ) );
				popup_     = std::move( content );
				scroll_    = 0;
				selecting_ = false;
				select_anchor_.reset();
				select_focus_.reset();
				popup_size_ = render::popupSize( *popup_.image, popup_.style );

				// As on macOS: a pixel of the image is a pixel of the monitor, the surface is in logical pixels.
				const Rect              a           = popup_.anchor;
				const hyprland::Monitor monitor     = monitorAt( { .x = a.x + ( a.width / 2 ), .y = a.y + ( a.height / 2 ) } );
				const double            s           = viewporter_ != nullptr ? monitor.scale : 1.0;
				const int               w           = static_cast<int>( std::ceil( popup_size_.width / s ) );
				const int               h           = static_cast<int>( std::ceil( popup_size_.height / s ) );
				const Rect              m           = monitor.rect;
				const int               gap         = static_cast<int>( std::lround( popup_.style.px( popup_offset_y_ ) / s ) );
				int                     x           = a.x + static_cast<int>( std::lround( popup_.style.px( popup_offset_x_ ) / s ) );
				const int               below       = a.y + a.height + gap;
				const int               above       = a.y - gap - h;
				const bool              fits_below  = below + h <= m.y + m.height;
				const bool              fits_above  = above >= m.y;
				const int               last        = std::max( m.y, m.y + m.height - h );
				const bool              above_first = placement_ == config::PopupPlacement::AboveText;
				int                     y           = last;
				if ( above_first ? fits_above : fits_below )
				{
					y = above_first ? above : below;
				}
				else if ( above_first ? fits_below : fits_above )
				{
					y = above_first ? below : above;
				}
				x           = std::clamp( x, m.x, std::max( m.x, m.x + m.width - w ) );
				popup_rect_ = { .x = x, .y = y, .width = w, .height = h };
				place( popup_layer_, popup_rect_, monitor, s, true );
				const bool was_visible = popup_visible_;
				popup_visible_         = true;
				if ( !was_visible )
				{
					syncBinds();
				}
				vacate( before );
				publishOverlays();
				paintPopup();
			}

			void hidePopup() override
			{
				watchSource( 0 );
				if ( popup_visible_ )
				{
					popup_visible_ = false;
					selecting_     = false;
					destroyLayer( popup_layer_ );
					popup_.image.reset();
					syncBinds();
					vacate( popup_rect_ );
					publishOverlays();
				}
			}

			[[nodiscard]] bool popupVisible() const override
			{
				return popup_visible_;
			}

			[[nodiscard]] bool pointerOnPopup() override
			{
				return popup_visible_ && popup_rect_.contains( pointer() );
			}

			void showHighlight( std::span<const Rect> rects, const render::Color& color ) override
			{
				if ( rects.empty() || std::ranges::all_of( rects, &Rect::empty ) )
				{
					return;
				}
				const Rect before = highlight_layer_.shown() ? highlight_rect_ : Rect{};
				highlight_color_  = color;
				setHighlightPieces( rects );
				highlight_lines_ = render::highlightDepth( look_ );
				if ( highlight_auto_ )
				{
					highlight_color_ = render::autoHighlight( underlay( highlight_rect_ ), color.a, look_.shape == render::HighlightShape::Fill );
				}
				const hyprland::Monitor monitor = monitorAt( { .x = highlight_rect_.x + ( highlight_rect_.width / 2 ), .y = highlight_rect_.y + ( highlight_rect_.height / 2 ) } );
				place( highlight_layer_, highlight_rect_, monitor, viewporter_ != nullptr ? monitor.scale : 1.0, false );
				vacate( before );
				publishOverlays();
				paintHighlight();
			}

			void hideHighlight() override
			{
				if ( highlight_layer_.shown() )
				{
					destroyLayer( highlight_layer_ );
					vacate( highlight_rect_ );
					publishOverlays();
				}
			}

			void showBadge( std::string text, std::chrono::milliseconds duration ) override
			{
				badge_       = std::move( text );
				badge_until_ = Clock::now() + duration;
				paintPopup();
			}

			Point pointer() override
			{
				if ( const auto at = hyprland::cursor() )
				{
					polled_ = *at;
				}
				return polled_;
			}

			WindowInfo windowAt( Point point ) override
			{
				if ( popup_visible_ && popup_rect_.contains( point ) )
				{
					return { .own = true };
				}
				const auto monitors = hyprland::monitors();
				const auto monitor  = std::ranges::find_if( monitors, [&]( const hyprland::Monitor& m ) { return m.rect.contains( point ); } );
				if ( monitor == monitors.end() )
				{
					return {};
				}
				// Hyprland lists no stacking order: a special workspace is in front, then fullscreen, floating and tiled
				// windows, and among each the one used last.
				const auto rank = [&]( const hyprland::Client& client ) {
					return std::tuple( client.workspace != monitor->special, !client.fullscreen, !client.floating, client.focus );
				};
				std::optional<hyprland::Client> best;
				for ( auto& client : hyprland::clients() )
				{
					const bool shown = client.workspace == monitor->workspace || ( monitor->special != 0 && client.workspace == monitor->special );
					if ( shown && client.rect.contains( point ) && ( !best || rank( client ) < rank( *best ) ) )
					{
						best = std::move( client );
					}
				}
				if ( !best )
				{
					return {};
				}
				return { .id         = best->address,
				         .pid        = best->pid,
				         .wm_class   = std::move( best->klass ),
				         .fullscreen = best->fullscreen,
				         .active     = best->focus == 0,
				         .native     = !best->xwayland,
				         .origin     = { .x = best->rect.x, .y = best->rect.y },
				         .scale      = monitor->scale };
			}

			void recordChord( std::function<void( std::vector<std::string> )> done ) override
			{
				recording_ = std::move( done );
				recorded_.clear();
				syncBinds();
			}

			void cancelRecording() override
			{
				recording_ = nullptr;
				recorded_.clear();
				syncBinds();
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
				return true;
			}

			[[nodiscard]] Clock::time_point lastInput() const override
			{
				return Clock::time_point( Clock::duration( last_input_.load( std::memory_order_relaxed ) ) );
			}

			void diagnose( std::vector<health::Check>& out, bool /*interactive*/ ) override
			{
				health::Check trigger{ .id = "trigger", .title = text::both( "Trigger" ) };
				if ( chord_.empty() )
				{
					trigger.status = health::Severity::Error;
					trigger.detail = text::both( "No trigger is set, so nothing can be looked up. Choose one on the Scanning page." );
					trigger.fix    = "open-scanning";
				}
				else if ( !binds_problem_.empty() )
				{
					trigger.status = health::Severity::Error;
					trigger.detail = text::both( "Hyprland refused the key binds for the trigger ({}), so it can't be seen. Restart Lexiglance.", binds_problem_ );
					trigger.fix    = "restart";
				}
				else
				{
					trigger.detail = text::both( "Hold {} and point at a word.", config::chordName( chord_ ) );
					if ( chordHeld() )
					{
						trigger.detail.add( text::both( "It is held right now." ) );
					}
					trigger.detail.add(
							lua_ ? text::both( "Hyprland passes these keys to Lexiglance through key binds that Lexiglance adds while it runs." )
							     : text::both( "Hyprland passes these keys to Lexiglance through key binds that stay until Hyprland reloads its settings. They do nothing while Lexiglance isn't running." )
					);
				}
				out.push_back( std::move( trigger ) );

				// Only the keys bound are seen: a click doesn't count here, unlike on X11.
				health::Check input{ .id = "input", .title = text::both( "Keyboard and mouse events" ) };
				const auto    last = lastInput();
				if ( last == Clock::time_point{} )
				{
					input.status = health::Severity::Info;
					input.detail = text::both( "None have arrived since Lexiglance started. Hold the trigger, then check again." );
				}
				else
				{
					const auto age = std::chrono::duration_cast<std::chrono::seconds>( Clock::now() - last ).count();
					input.detail   = age < 2 ? text::both( "Arriving from Hyprland." ) : text::both( "Arriving from Hyprland (the last one {} s ago).", age );
				}
				out.push_back( std::move( input ) );

				const auto monitors = hyprland::monitors();
				out.push_back(
						{ .id     = "desktop",
						  .title  = text::both( "Desktop" ),
						  .detail = text::both( "Hyprland {} on Wayland, monitors: {}, scale {}x.", hyprland_version_, monitors.size(), scaleFactor() ) }
				);
			}

			std::unique_ptr<TextCapture> createTextCapture( const config::Config& config ) override
			{
				std::unique_ptr<TextCapture> accessibility;
#ifdef LEXIGLANCE_HAVE_ATSPI
				accessibility = createAtspiCapture( config.scan.accessibility );
#endif
				std::unique_ptr<TextCapture> ocr;
				text::Both                   ocr_state = text::both( "OCR off" );
				if ( config.scan.ocr != config::OcrMode::Off )
				{
					// Small text reads better in device pixels; mixed scales are read in logical pixels, which suit them all.
					auto make = [this, engine = config.scan.ocr_engine, vertical = config.scan.ocr_vertical, model = config.scan.ocr_model, languages = lang::enabledLanguages( config.disabled_languages )]( double factor ) {
						return createOcrCapture(
								{ .engine    = engine,
								  .vertical  = vertical,
								  .model     = model,
								  .scale     = factor,
								  .languages = languages,
								  .overlays  = [this, factor] {
									  const std::scoped_lock lock( overlays_mutex_ );
									  auto overlays = overlays_;
									  for ( Overlay& overlay : overlays )
									  {
										  overlay.rect = devicePixels( overlay.rect, factor );
									  }
									  return overlays; },
								  .screen    = [factor] { return createWlrScreen( factor ); } }
						);
					};
					const double factor  = screenFactor().value_or( 1.0 );
					auto         created = make( factor );
					if ( created )
					{
						ocr = scaledCapture( std::move( *created ), factor, std::move( make ) );
					}
					else
					{
						ocr_state = text::both( "OCR unavailable: {}", created.error().message );
					}
				}
				return std::make_unique<ChainCapture>( std::move( accessibility ), std::move( ocr ), config, std::move( ocr_state ) );
			}

		private:
			static void onGlobal( void* data, wl_registry* registry, std::uint32_t name, const char* interface, std::uint32_t version )
			{
				auto*      self = static_cast<WaylandBackend*>( data );
				const auto bind = [&]<typename T>( T*& target, const wl_interface& wanted, std::uint32_t highest ) {
					if ( std::strcmp( interface, wanted.name ) == 0 && target == nullptr )
					{
						target = static_cast<T*>( wl_registry_bind( registry, name, &wanted, std::min( version, highest ) ) );
					}
				};
				bind( self->shortcuts_manager_, hyprland_global_shortcuts_manager_v1_interface, 1 );
				bind( self->compositor_, wl_compositor_interface, 4 );
				bind( self->shm_, wl_shm_interface, 1 );
				bind( self->layer_shell_, zwlr_layer_shell_v1_interface, 4 );
				bind( self->viewporter_, wp_viewporter_interface, 1 );
				// Version 2 tells the primary selection.
				if ( std::strcmp( interface, zwlr_data_control_manager_v1_interface.name ) == 0 && version >= 2 )
				{
					bind( self->data_control_, zwlr_data_control_manager_v1_interface, 2 );
				}
				// Version 7: whole notches of the wheel come as axis_discrete.
				if ( std::strcmp( interface, wl_seat_interface.name ) == 0 && self->seat_ == nullptr && version >= 5 )
				{
					self->seat_ = static_cast<wl_seat*>( wl_registry_bind( registry, name, &wl_seat_interface, std::min( version, 7U ) ) );
					static constexpr wl_seat_listener listener{ .capabilities = &WaylandBackend::onSeatCapabilities, .name = []( void*, wl_seat*, const char* ) {} };
					wl_seat_add_listener( self->seat_, &listener, self );
				}
				// Version 4 names the output, as Hyprland's monitor list does.
				if ( std::strcmp( interface, wl_output_interface.name ) == 0 && version >= 4 )
				{
					auto* output = static_cast<wl_output*>( wl_registry_bind( registry, name, &wl_output_interface, 4 ) );
					self->outputs_.push_back( { .output = output, .global = name, .name = {} } );
					static constexpr wl_output_listener listener{
						.geometry    = []( void*, wl_output*, std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t, const char*, const char*, std::int32_t ) {},
						.mode        = []( void*, wl_output*, std::uint32_t, std::int32_t, std::int32_t, std::int32_t ) {},
						.done        = []( void*, wl_output* ) {},
						.scale       = []( void*, wl_output*, std::int32_t ) {},
						.name        = &WaylandBackend::onOutputName,
						.description = []( void*, wl_output*, const char* ) {},
					};
					wl_output_add_listener( output, &listener, self );
				}
			}

			static void onGlobalRemove( void* data, wl_registry* /*registry*/, std::uint32_t name )
			{
				auto* self = static_cast<WaylandBackend*>( data );
				std::erase_if( self->outputs_, [&]( const Output& output ) {
					if ( output.global != name )
					{
						return false;
					}
					for ( Layer* layer : { &self->popup_layer_, &self->highlight_layer_ } )
					{
						if ( layer->output == output.output )
						{
							self->destroyLayer( *layer );
						}
					}
					wl_output_release( output.output );
					return true;
				} );
			}

			static void onOutputName( void* data, wl_output* output, const char* name )
			{
				auto* self = static_cast<WaylandBackend*>( data );
				for ( Output& entry : self->outputs_ )
				{
					if ( entry.output == output )
					{
						entry.name = name;
					}
				}
			}

			static void onSeatCapabilities( void* data, wl_seat* seat, std::uint32_t capabilities )
			{
				auto*      self = static_cast<WaylandBackend*>( data );
				const bool has  = ( capabilities & WL_SEAT_CAPABILITY_POINTER ) != 0;
				if ( has && self->pointer_ == nullptr )
				{
					self->pointer_ = wl_seat_get_pointer( seat );
					// Bound at version 7 at most: later events never come (and Ubuntu 22.04's headers lack them).
					static constexpr wl_pointer_listener listener{
						.enter  = &WaylandBackend::onPointerEnter,
						.leave  = &WaylandBackend::onPointerLeave,
						.motion = &WaylandBackend::onPointerMotion,
						.button = &WaylandBackend::onPointerButton,
						.axis   = &WaylandBackend::onPointerAxis,
						.frame  = []( void* self_data, wl_pointer* ) { static_cast<WaylandBackend*>( self_data )->axis_discrete_ = false; },
						.axis_source   = []( void*, wl_pointer*, std::uint32_t ) {},
						.axis_stop     = []( void*, wl_pointer*, std::uint32_t, std::uint32_t ) {},
						.axis_discrete = &WaylandBackend::onPointerAxisDiscrete,
					};
					wl_pointer_add_listener( self->pointer_, &listener, self );
				}
				else if ( !has && self->pointer_ != nullptr )
				{
					wl_pointer_release( self->pointer_ );
					self->pointer_ = nullptr;
				}
			}

			// Events of the pointer over the popup, the one surface of ours that takes input.
			static void onPointerEnter( void* data, wl_pointer* /*pointer*/, std::uint32_t /*serial*/, wl_surface* surface, wl_fixed_t x, wl_fixed_t y )
			{
				auto* self       = static_cast<WaylandBackend*>( data );
				self->on_popup_  = surface != nullptr && surface == self->popup_layer_.surface;
				self->pointer_x_ = wl_fixed_to_double( x );
				self->pointer_y_ = wl_fixed_to_double( y );
			}

			static void onPointerLeave( void* data, wl_pointer* /*pointer*/, std::uint32_t /*serial*/, wl_surface* /*surface*/ )
			{
				static_cast<WaylandBackend*>( data )->on_popup_ = false;
			}

			static void onPointerMotion( void* data, wl_pointer* /*pointer*/, std::uint32_t /*time*/, wl_fixed_t x, wl_fixed_t y )
			{
				auto* self       = static_cast<WaylandBackend*>( data );
				self->pointer_x_ = wl_fixed_to_double( x );
				self->pointer_y_ = wl_fixed_to_double( y );
				if ( self->on_popup_ && self->selecting_ )
				{
					self->extendSelection( self->imageX(), self->imageY() );
				}
			}

			static void onPointerButton( void* data, wl_pointer* /*pointer*/, std::uint32_t /*serial*/, std::uint32_t /*time*/, std::uint32_t button, std::uint32_t state )
			{
				auto* self = static_cast<WaylandBackend*>( data );
				if ( !self->on_popup_ || !self->popup_.image )
				{
					return;
				}
				self->last_input_.store( Clock::now().time_since_epoch().count(), std::memory_order_relaxed );
				const int x = self->imageX();
				const int y = self->imageY();
				if ( state == WL_POINTER_BUTTON_STATE_RELEASED )
				{
					if ( self->selecting_ && button == self->select_button_ )
					{
						self->finishSelection();
					}
					return;
				}
				if ( button == BTN_LEFT )
				{
					self->click( x, y + self->scroll_ );
				}
				else if ( button == self->select_button_ )
				{
					self->beginSelection( x, y );
				}
				// The middle button is free unless it is the one that selects text.
				else if ( button == BTN_MIDDLE )
				{
					self->playAt( y + self->scroll_ );
				}
				self->paintPopup();
			}

			static void onPointerAxisDiscrete( void* data, wl_pointer* /*pointer*/, std::uint32_t axis, std::int32_t discrete )
			{
				auto* self           = static_cast<WaylandBackend*>( data );
				self->axis_discrete_ = true;
				if ( axis == WL_POINTER_AXIS_VERTICAL_SCROLL )
				{
					self->scrollPopup( discrete );
				}
			}

			// Touchpads scroll by distance: a step for every so much of it.
			static void onPointerAxis( void* data, wl_pointer* /*pointer*/, std::uint32_t /*time*/, std::uint32_t axis, wl_fixed_t value )
			{
				auto* self = static_cast<WaylandBackend*>( data );
				if ( self->axis_discrete_ || axis != WL_POINTER_AXIS_VERTICAL_SCROLL )
				{
					return;
				}
				self->axis_rest_ += wl_fixed_to_double( value );
				const int steps = static_cast<int>( self->axis_rest_ / 15.0 );
				self->axis_rest_ -= steps * 15.0;
				if ( steps != 0 )
				{
					self->scrollPopup( steps );
				}
			}

			[[nodiscard]] int imageX() const
			{
				return static_cast<int>( std::lround( pointer_x_ * popup_layer_.scale ) );
			}

			[[nodiscard]] int imageY() const
			{
				return static_cast<int>( std::lround( pointer_y_ * popup_layer_.scale ) );
			}

			void scrollPopup( int steps )
			{
				// While the trigger is held the wheel changes the length instead.
				if ( !on_popup_ || !popup_.image || ( trigger_active_ && wheel_length_ ) )
				{
					return;
				}
				const int step = popup_.style.px( 56 );
				const int max  = std::max( 0, popup_.image->height() - popup_size_.height );
				scroll_        = std::clamp( scroll_ + ( steps * step ), 0, max );
				paintPopup();
			}

			[[noreturn]] void lostDisplay()
			{
				const wl_interface* interface = nullptr;
				std::uint32_t       id        = 0;
				const std::uint32_t code      = wl_display_get_protocol_error( display_, &interface, &id );
				if ( interface != nullptr )
				{
					log::error( "wayland: protocol error {} on {}", code, interface->name );
				}
				else
				{
					log::error( "lost the connection to the Wayland display ({})", std::strerror( wl_display_get_error( display_ ) ) );
				}
				std::_Exit( 1 );
			}

			void wake() const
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

			// Lua run by Hyprland; its answer is "ok" or the error.
			static std::optional<std::string> eval( const std::string& lua )
			{
				return hyprland::request( "eval " + lua );
			}

			// Binds live in Hyprland's Lua table `lexiglance`, one table of them for each daemon's pid, with the wheel delay
			// it changed. Those of daemons that are gone (killed, crashed) are removed here: their shortcuts are gone, and
			// some binds would still take keys.
			bool prepareBinds()
			{
				if ( !lua_ )
				{
					return prepareKeywordBinds();
				}
				const auto answer = eval( std::format( "lexiglance = lexiglance or {{}} "
				                                       "function lexiglance_drop(pid) local t = lexiglance[pid] if not t then return end "
				                                       "for _, list in pairs(t) do if type(list) == 'table' then for _, b in ipairs(list) do pcall(b.remove, b) end end end "
				                                       "if t.watch then t.watch:set_enabled(false) end "
				                                       "if t.delay ~= nil then hl.config({{ binds = {{ scroll_event_delay = t.delay }} }}) end lexiglance[pid] = nil end "
				                                       "local live = {{ {} }} for pid in pairs(lexiglance) do if not live[pid] then lexiglance_drop(pid) end end lexiglance[{}] = {{}}",
				                                       otherDaemons(),
				                                       ::getpid() ) );
				bound_.clear();
				prepared_      = answer && *answer == "ok";
				binds_problem_ = prepared_ ? text::Both() : answer ? text::Both( *answer )
				                                                   : text::both( "no answer" );
				return prepared_;
			}

			Shortcut& shortcut( const std::string& name )
			{
				auto& entry = shortcuts_[name];
				if ( !entry )
				{
					entry          = std::make_unique<Shortcut>();
					entry->backend = this;
					entry->name    = name;
					// The pid keeps another daemon's shortcuts (or this one's predecessor's, not yet gone) apart. hyprland.conf
					// binds stay, so there the next daemon's must have the same names (Hyprland up to 0.56 lets two take one).
					const std::string id = lua_ ? std::format( "{}.{}", ::getpid(), name ) : name;
					entry->object        = hyprland_global_shortcuts_manager_v1_register_shortcut( shortcuts_manager_, id.c_str(), std::string( app_id ).c_str(), "Lexiglance", "" );
					static constexpr hyprland_global_shortcut_v1_listener listener{ .pressed = &WaylandBackend::onPressed, .released = &WaylandBackend::onReleased };
					hyprland_global_shortcut_v1_add_listener( entry->object, &listener, entry.get() );
				}
				return *entry;
			}

			static void onPressed( void* data, hyprland_global_shortcut_v1* /*shortcut*/, std::uint32_t /*hi*/, std::uint32_t /*lo*/, std::uint32_t /*ns*/ )
			{
				const auto* shortcut = static_cast<Shortcut*>( data );
				shortcut->backend->onShortcut( shortcut->name, true );
			}

			static void onReleased( void* data, hyprland_global_shortcut_v1* /*shortcut*/, std::uint32_t /*hi*/, std::uint32_t /*lo*/, std::uint32_t /*ns*/ )
			{
				const auto* shortcut = static_cast<Shortcut*>( data );
				shortcut->backend->onShortcut( shortcut->name, false );
			}

			// What has to be bound now: the trigger, the sentence key and the length keys always (bound at a press, a fast
			// one would be lost), every key while a chord is recorded, the buttons and the wheel while a popup is up (a
			// click or a turn elsewhere closes it), the wheel while the trigger is held (it changes the length).
			[[nodiscard]] std::set<std::string> wantedBinds() const
			{
				std::set<std::string> wanted;
				const auto            want = [&]( config::Key key ) { wanted.emplace( config::keyName( key ) ); };
				for ( const config::KeyGroup& group : chord_ )
				{
					std::ranges::for_each( group, want );
				}
				std::ranges::for_each( sentence_key_, want );
				std::ranges::for_each( length_keys_.longer, want );
				std::ranges::for_each( length_keys_.shorter, want );
				if ( recording_ )
				{
					for ( int key = 0; key <= static_cast<int>( config::Key::F12 ); ++key )
					{
						want( static_cast<config::Key>( key ) );
					}
					for ( const config::Key key : { config::Key::MouseMiddle, config::Key::MouseBack, config::Key::MouseForward } )
					{
						want( key );
					}
				}
				if ( popup_visible_ )
				{
					for ( const config::Key key : { config::Key::MouseLeft, config::Key::MouseMiddle, config::Key::MouseRight, config::Key::MouseBack, config::Key::MouseForward } )
					{
						want( key );
					}
				}
				// Held, the wheel changes the length only, from the press on: the window underneath (a game's chat) mustn't scroll too.
				if ( trigger_active_ && wheel_length_ )
				{
					wanted.emplace( wheel_up_kept );
					wanted.emplace( wheel_down_kept );
				}
				else if ( popup_visible_ )
				{
					wanted.emplace( wheel_up );
					wanted.emplace( wheel_down );
				}
				return wanted;
			}

			// Adds and removes binds in one request, so the keys never go unbound in between.
			void syncBinds()
			{
				if ( !prepared_ )
				{
					return;
				}
				if ( !lua_ )
				{
					syncKeywordBinds();
					return;
				}
				auto wanted = wantedBinds();
				if ( wanted == bound_ )
				{
					return;
				}
				std::string lua = std::format( "local t = lexiglance[{}] local o = {{ non_consuming = true, ignore_mods = true, dont_inhibit = true }} local k = {{ ignore_mods = true, dont_inhibit = true }} ", ::getpid() );
				for ( const auto& name : bound_ )
				{
					if ( !wanted.contains( name ) )
					{
						lua += std::format( "for _, b in ipairs(t['{0}'] or {{}}) do pcall(b.remove, b) end t['{0}'] = nil ", name );
						// Its release would never arrive.
						if ( const auto key = keyNamed( name ) )
						{
							keys_down_.reset( static_cast<std::size_t>( *key ) );
						}
					}
				}
				for ( const auto& name : wanted )
				{
					if ( bound_.contains( name ) )
					{
						continue;
					}
					( void )shortcut( name );
					const auto                          key  = keyNamed( name );
					const std::vector<std::string_view> syms = key ? keysymsOf( *key ) : std::vector<std::string_view>{ name.starts_with( wheel_up ) ? "mouse_up" : "mouse_down" };
					lua += std::format( "t['{}'] = {{ ", name );
					for ( const auto sym : syms )
					{
						lua += std::format( "hl.bind('{}', hl.dsp.global('{}:{}.{}'), {}), ", sym, app_id, ::getpid(), name, name.ends_with( "_kept" ) ? 'k' : 'o' );
					}
					lua += "} ";
				}
				// Hyprland lets a wheel bind fire once in 300 ms by default; every notch counts while the wheel is kept. If the
				// daemon dies meanwhile, Hyprland gives the wheel back within a quarter of a second.
				const bool keep = wanted.contains( std::string( wheel_up_kept ) );
				if ( keep != bound_.contains( std::string( wheel_up_kept ) ) )
				{
					lua += keep ? std::format(
										  "if t.delay == nil then t.delay = hl.get_config('binds.scroll_event_delay') end "
										  "hl.config({{ binds = {{ scroll_event_delay = 0 }} }}) "
										  "t.watch = hl.timer(function() local f = io.open('/proc/{0}/comm') if f then f:close() else lexiglance_drop({0}) end end, {{ timeout = 250, type = 'repeat' }}) ",
										  ::getpid()
								  )
					            : std::string( "if t.watch then t.watch:set_enabled(false) t.watch = nil end "
					                           "if t.delay ~= nil then hl.config({ binds = { scroll_event_delay = t.delay } }) t.delay = nil end " );
				}
				// The shortcuts exist before a bind points at them.
				wl_display_roundtrip_queue( display_, sync_queue_ );
				const auto answer = eval( lua );
				if ( !answer || *answer != "ok" )
				{
					binds_problem_ = answer ? text::Both( *answer ) : text::both( "no answer" );
					log::error( "wayland: Hyprland refused the key binds: {}", binds_problem_ );
					return;
				}
				binds_problem_ = {};
				bound_         = std::move( wanted );
			}

			// hyprland.conf configurations have no Lua, so binds are made with keyword. Hyprland can't remove one there
			// without the user's on the same key, so they stay until a reload: one whose shortcut isn't registered does
			// nothing and passes its key on, and only the shortcuts wanted now are registered.
			bool prepareKeywordBinds()
			{
				bound_.clear();
				kept_     = false;
				prepared_ = false;
				if ( !readBinds() )
				{
					return false;
				}
				// A daemon gone while it kept the wheel, with the trigger still held: the delay it saved is in its binds.
				if ( hyprland::request( "submap" ).value_or( "" ).starts_with( keep_submap ) )
				{
					( void )hyprland::request( saved_delay_ ? std::format( "[[BATCH]]dispatch submap reset;keyword binds:scroll_event_delay {}", *saved_delay_ ) : std::string( "dispatch submap reset" ) );
				}
				if ( auto option = hyprland::request( "j/getoption binds:scroll_event_delay" ) )
				{
					if ( const auto parsed = json::Document::parse( std::move( *option ) ) )
					{
						scroll_delay_ = parsed->root()["int"].asInt( scroll_delay_ );
					}
				}
				prepared_      = true;
				binds_problem_ = {};
				return true;
			}

			// The binds Hyprland has now: one made twice would deliver its key twice.
			bool readBinds()
			{
				present_.clear();
				auto binds = hyprland::request( "j/binds" );
				if ( !binds )
				{
					binds_problem_ = text::both( "Hyprland doesn't list its binds" );
					return false;
				}
				const auto document = json::Document::parse( std::move( *binds ) );
				if ( !document )
				{
					binds_problem_ = text::both( "Hyprland's list of binds can't be read" );
					return false;
				}
				saved_delay_.reset();
				constexpr std::string_view option = "binds:scroll_event_delay ";
				for ( const json::Value& bind : document->root().items() )
				{
					const std::string_view arg = bind["arg"].asString();
					present_.insert( bindEntry( bind["submap"].asString(), bind["key"].asString(), bind["dispatcher"].asString(), arg ) );
					// The newest restore bind holds the delay to go back to.
					if ( const auto at = arg.rfind( option ); at != std::string::npos && bind["dispatcher"].asString() == "exec" && bind["submap"].asString() == keep_submap )
					{
						std::int64_t delay = 0;
						if ( std::from_chars( arg.data() + at + option.size(), arg.data() + arg.size(), delay ).ec == std::errc{} )
						{
							saved_delay_ = delay;
						}
					}
				}
				return true;
			}

			// The wheel is kept in a submap of its own, entered while the trigger is held.
			void syncKeywordBinds()
			{
				auto wanted = wantedBinds();
				// Their binds stay, doing nothing without them.
				for ( auto it = shortcuts_.begin(); it != shortcuts_.end(); )
				{
					if ( wanted.contains( it->first ) )
					{
						++it;
						continue;
					}
					hyprland_global_shortcut_v1_destroy( it->second->object );
					// Its release would never arrive.
					if ( const auto key = keyNamed( it->first ) )
					{
						keys_down_.reset( static_cast<std::size_t>( *key ) );
					}
					it = shortcuts_.erase( it );
				}
				if ( wanted == bound_ )
				{
					return;
				}
				std::string              batch;
				std::string_view         submap_now = "reset";
				std::vector<std::string> made;
				const auto               bind = [&]( std::string_view flags, std::string_view submap, std::string_view key, std::string_view dispatcher, const std::string& arg ) {
					auto entry = bindEntry( submap, key, dispatcher, arg );
					if ( present_.contains( entry ) )
					{
						return;
					}
					if ( const std::string_view wanted_submap = submap.empty() ? "reset" : submap; wanted_submap != submap_now )
					{
						submap_now = wanted_submap;
						batch += std::format( "keyword submap {};", submap_now );
					}
					batch += std::format( "keyword bind{} , {}, {}, {};", flags, key, dispatcher, arg );
					made.push_back( std::move( entry ) );
				};
				// hyprland.conf may end inside a submap.
				batch += "keyword submap reset;";
				for ( const auto& name : wanted )
				{
					( void )shortcut( name );
					const auto                          key  = keyNamed( name );
					const auto                          arg  = std::format( "{}:{}", app_id, name );
					const std::vector<std::string_view> syms = key ? keysymsOf( *key ) : std::vector<std::string_view>{ name.starts_with( wheel_up ) ? "mouse_up" : "mouse_down" };
					for ( const auto sym : syms )
					{
						if ( name.ends_with( "_kept" ) )
						{
							bind( "ip", keep_submap, sym, "global", arg );
							continue;
						}
						bind( "nip", "", sym, "global", arg );
						// The keys go on counting while the wheel is kept.
						if ( !recording_ )
						{
							bind( "nip", keep_submap, sym, "global", arg );
						}
					}
				}
				// Releasing the trigger gives the wheel back even with the daemon gone: Hyprland leaves the submap, and puts
				// the delay back unless a daemon runs (it does that itself, and may keep the wheel again before this runs).
				// Transparent, so a wheel bind that fired doesn't shadow them; the exec first, as a submap change ends the list.
				const auto restore = std::format( "pgrep -u {} -x lexiglanced >/dev/null || hyprctl keyword binds:scroll_event_delay {}", ::getuid(), scroll_delay_ );
				for ( const config::KeyGroup& group : chord_ )
				{
					for ( const config::Key key : group )
					{
						for ( const auto sym : keysymsOf( key ) )
						{
							bind( "ript", keep_submap, sym, "exec", restore );
							bind( "ript", keep_submap, sym, "submap", "reset" );
						}
					}
				}
				batch += "keyword submap reset";
				// Hyprland lets a wheel bind fire once in 300 ms by default; every notch counts while the wheel is kept.
				const bool keep = wanted.contains( std::string( wheel_up_kept ) );
				if ( keep != kept_ )
				{
					batch += keep ? std::format( ";keyword binds:scroll_event_delay 0;dispatch submap {}", keep_submap ) : std::format( ";dispatch submap reset;keyword binds:scroll_event_delay {}", scroll_delay_ );
				}
				// The shortcuts exist before a bind points at them.
				wl_display_roundtrip_queue( display_, sync_queue_ );
				const auto answer = hyprland::request( "[[BATCH]]" + batch );
				// "ok" for each request.
				const bool ok = answer && std::ranges::all_of( std::views::split( std::string_view( *answer ), '\n' ), []( const auto& line ) { return line.empty() || std::string_view( line.begin(), line.end() ) == "ok"; } );
				if ( !ok )
				{
					binds_problem_ = answer ? text::Both( *answer ) : text::both( "no answer" );
					log::error( "wayland: Hyprland refused the key binds: {}", binds_problem_ );
					// Some may have been made all the same.
					( void )readBinds();
					kept_ = hyprland::request( "submap" ).value_or( "" ).starts_with( keep_submap );
					return;
				}
				binds_problem_ = {};
				present_.insert( made.begin(), made.end() );
				kept_  = keep;
				bound_ = std::move( wanted );
			}

			void onShortcut( const std::string& name, bool pressed )
			{
				last_input_.store( Clock::now().time_since_epoch().count(), std::memory_order_relaxed );
				if ( name.starts_with( "wheel_" ) )
				{
					if ( pressed )
					{
						onWheel( ( name.starts_with( wheel_up ) ? 1 : -1 ) * ( wheel_swapped_ ? -1 : 1 ) );
					}
					return;
				}
				const auto key = keyNamed( name );
				if ( !key )
				{
					return;
				}
				const bool was_down = keys_down_.test( static_cast<std::size_t>( *key ) );
				keys_down_.set( static_cast<std::size_t>( *key ), pressed );
				if ( recording_ )
				{
					if ( pressed )
					{
						record( *key );
					}
					else
					{
						finishRecordingIfReleased();
					}
					return;
				}
				// Its bind is non-consuming: the focused window gets the key too.
				if ( const int step = pressed && !was_down && trigger_active_ && events_.adjust_length ? length_keys_.step( *key ) : 0; step != 0 )
				{
					events_.adjust_length( step );
				}
				// As on X11, a click anywhere but on the popup closes it.
				if ( pressed && config::isMouseButton( *key ) && events_.click_outside )
				{
					const Point at = pointer();
					if ( !( popup_visible_ && popup_rect_.contains( at ) ) )
					{
						events_.click_outside( at );
					}
				}
				updateTrigger();
			}

			void onWheel( int step )
			{
				log::trace( "wayland: wheel {}", step > 0 ? "up" : "down" );
				if ( trigger_active_ && wheel_length_ && events_.adjust_length )
				{
					events_.adjust_length( step );
				}
				else if ( popup_visible_ && events_.click_outside )
				{
					// Scrolling the page under the pointer leaves the text behind: close like a click outside.
					const Point at = pointer();
					if ( !popup_rect_.contains( at ) )
					{
						events_.click_outside( at );
					}
				}
			}

			void record( config::Key key )
			{
				// As on X11: the everyday name of a key, the canonical one of a button.
				const bool        button = config::isMouseButton( key );
				const std::string name( button ? config::keyName( key ) : config::displayKeyName( key ) );
				if ( ( !button || key == config::Key::MouseMiddle || key == config::Key::MouseBack || key == config::Key::MouseForward ) && !std::ranges::contains( recorded_, name ) )
				{
					recorded_.push_back( name );
				}
			}

			void finishRecordingIfReleased()
			{
				for ( int key = 0; key <= last_key; ++key )
				{
					if ( keys_down_.test( static_cast<std::size_t>( key ) ) )
					{
						return;
					}
				}
				if ( !recorded_.empty() )
				{
					auto done  = std::move( recording_ );
					recording_ = nullptr;
					syncBinds();
					done( std::exchange( recorded_, {} ) );
				}
			}

			[[nodiscard]] bool isDown( config::Key key ) const
			{
				return keys_down_.test( static_cast<std::size_t>( key ) );
			}

			[[nodiscard]] bool chordHeld() const
			{
				return !chord_.empty() && std::ranges::all_of( chord_, [this]( const config::KeyGroup& group ) {
					return std::ranges::any_of( group, [this]( config::Key key ) { return isDown( key ); } );
				} );
			}

			[[nodiscard]] bool sentenceHeld() const
			{
				return std::ranges::any_of( sentence_key_, [this]( config::Key key ) { return isDown( key ); } );
			}

			void updateTrigger()
			{
				const bool held     = chordHeld();
				const bool sentence = held && sentenceHeld();
				if ( held && trigger_active_ && sentence != sentence_held_ )
				{
					sentence_held_    = sentence;
					sentence_pressed_ = sentence;
					if ( sentence )
					{
						log::debug( "wayland: sentence key" );
						scan( true );
					}
				}
				if ( held && !trigger_active_ )
				{
					trigger_active_   = true;
					sentence_held_    = sentence;
					sentence_pressed_ = sentence;
					next_poll_        = Clock::now() + pointer_poll;
					log::debug( "wayland: trigger held" );
					syncBinds();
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
					log::debug( "wayland: trigger released" );
					syncBinds();
					if ( events_.trigger_released )
					{
						events_.trigger_released();
					}
					if ( events_.trigger_changed )
					{
						events_.trigger_changed( false );
					}
				}
			}

			// Wayland sends no motion of other windows' pointer: it is asked for while the trigger is held.
			void pollPointer()
			{
				next_poll_     = Clock::now() + pointer_poll;
				const Point at = polled_;
				if ( const Point now = pointer(); now.x != at.x || now.y != at.y )
				{
					last_input_.store( Clock::now().time_since_epoch().count(), std::memory_order_relaxed );
					scheduleScan();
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
				scan_pending_  = false;
				last_scan_     = Clock::now();
				const Point p  = pointer();
				const int   dx = p.x - last_point_.x;
				const int   dy = p.y - last_point_.y;
				if ( !force && ( dx * dx ) + ( dy * dy ) < move_threshold_ * move_threshold_ )
				{
					return;
				}
				const auto   now     = Clock::now();
				const double elapsed = std::chrono::duration<double>( now - probe_time_ ).count();
				const double speed   = elapsed > 0.0 && elapsed < 0.25 ? std::hypot( p.x - probe_point_.x, p.y - probe_point_.y ) / elapsed : 0.0;
				const bool   flying  = !force && std::max( speed, probe_speed_ ) > fast_pointer;
				probe_point_         = p;
				probe_time_          = now;
				probe_speed_         = speed;
				if ( flying )
				{
					scan_pending_  = true;
					scan_deadline_ = now + settle_time;
					return;
				}
				last_point_ = p;
				refreshScale( p );
				const WindowInfo window = windowAt( p );
				log::trace( "wayland: scan at {},{} over {}{}{}", p.x, p.y, window.wm_class, sentence_pressed_ ? " (sentence key)" : "", force ? " (press)" : "" );
				if ( events_.scan )
				{
					if ( force && events_.pressed )
					{
						events_.pressed();
					}
					events_.scan( last_point_, window, sentence_held_, std::exchange( sentence_pressed_, false ) );
				}
			}

			// The popup is drawn for the monitor the text is on.
			void refreshScale( Point point )
			{
				for ( const auto& monitor : hyprland::monitors() )
				{
					if ( monitor.rect.contains( point ) )
					{
						scale_.store( monitor.scale, std::memory_order_relaxed );
					}
				}
			}

			// Hyprland's event socket: lines of "event>>data".
			void readEvents( std::string& pending )
			{
				std::array<char, 4096> buffer{};
				ssize_t                got = 0;
				while ( ( got = ::read( events_fd_, buffer.data(), buffer.size() ) ) > 0 )
				{
					pending.append( buffer.data(), static_cast<std::size_t>( got ) );
				}
				if ( got == 0 )
				{
					::close( events_fd_ );
					events_fd_ = -1;
					return;
				}
				std::size_t start = 0;
				for ( std::size_t end = pending.find( '\n' ); end != std::string::npos; end = pending.find( '\n', start ) )
				{
					const std::string_view line( pending.data() + start, end - start );
					start            = end + 1;
					const auto split = line.find( ">>" );
					if ( split != std::string_view::npos )
					{
						onEvent( line.substr( 0, split ), line.substr( split + 2 ) );
					}
				}
				pending.erase( 0, start );
			}

			void onEvent( std::string_view event, std::string_view data )
			{
				const auto address = [&] {
					std::uint64_t value = 0;
					std::from_chars( data.data(), data.data() + data.size(), value, 16 );
					return value;
				};
				if ( source_ != 0 )
				{
					// Another window got the keyboard, or the text's window closed or went to another workspace.
					if ( ( event == "activewindowv2" && active_ != 0 && address() != active_ ) || ( ( event == "closewindow" || event == "movewindowv2" ) && address() == source_ ) )
					{
						sourceClosed();
					}
				}
				if ( event == "configreloaded" )
				{
					// A reload drops every bind made at run time, and with them the keys' releases.
					log::info( "wayland: Hyprland reloaded its configuration; binding the keys again" );
					keys_down_.reset();
					if ( prepareBinds() )
					{
						syncBinds();
					}
					updateTrigger();
				}
			}

			// The pixels under the highlight (XRGB), for its automatic colour; the highlight shown now is among them.
			std::vector<std::uint32_t> underlay( const Rect& rect )
			{
				if ( !screen_ )
				{
					auto opened = createWlrScreen();
					if ( !opened )
					{
						return {};
					}
					screen_ = std::move( *opened );
				}
				const auto                 rgb = screen_->read( rect );
				std::vector<std::uint32_t> pixels( rgb.size() / 3 );
				for ( std::size_t i = 0; i < pixels.size(); ++i )
				{
					pixels[i] = 0xFF000000U | ( std::uint32_t{ rgb[i * 3] } << 16U ) | ( std::uint32_t{ rgb[( i * 3 ) + 1] } << 8U ) | rgb[( i * 3 ) + 2];
				}
				return pixels;
			}

			[[nodiscard]] static hyprland::Monitor monitorAt( Point point )
			{
				auto monitors = hyprland::monitors();
				if ( const auto it = std::ranges::find_if( monitors, [&]( const hyprland::Monitor& m ) { return m.rect.contains( point ); } ); it != monitors.end() )
				{
					return *it;
				}
				if ( const auto it = std::ranges::find_if( monitors, &hyprland::Monitor::focused ); it != monitors.end() )
				{
					return *it;
				}
				return monitors.empty() ? hyprland::Monitor{ .rect = { .x = 0, .y = 0, .width = 1920, .height = 1080 } } : monitors.front();
			}

			// Puts a layer surface over `rect` (logical pixels) of the monitor; drawn once the compositor has configured it.
			void place( Layer& layer, const Rect& rect, const hyprland::Monitor& monitor, double scale, bool input )
			{
				wl_output* output = nullptr;
				if ( const auto it = std::ranges::find( outputs_, monitor.name, &Output::name ); it != outputs_.end() )
				{
					output = it->output;
				}
				if ( layer.shown() && layer.output != output )
				{
					destroyLayer( layer );
				}
				if ( !layer.shown() )
				{
					layer.surface = wl_compositor_create_surface( compositor_ );
					if ( !input )
					{
						// Click-through: an empty input region lets every click reach the window underneath.
						wl_region* empty = wl_compositor_create_region( compositor_ );
						wl_surface_set_input_region( layer.surface, empty );
						wl_region_destroy( empty );
					}
					if ( viewporter_ != nullptr )
					{
						layer.viewport = wp_viewporter_get_viewport( viewporter_, layer.surface );
					}
					layer.output = output;
					layer.layer  = zwlr_layer_shell_v1_get_layer_surface( layer_shell_, layer.surface, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "lexiglance" );
					static constexpr zwlr_layer_surface_v1_listener listener{ .configure = &WaylandBackend::onLayerConfigure, .closed = &WaylandBackend::onLayerClosed };
					zwlr_layer_surface_v1_add_listener( layer.layer, &listener, this );
					zwlr_layer_surface_v1_set_anchor( layer.layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT );
					zwlr_layer_surface_v1_set_exclusive_zone( layer.layer, -1 );
					zwlr_layer_surface_v1_set_keyboard_interactivity( layer.layer, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE );
				}
				layer.rect  = rect;
				layer.scale = scale;
				// Hyprland places a layer by its margins on the monitor (a monitor of its own when output is null).
				const Rect m = monitor.rect;
				zwlr_layer_surface_v1_set_size( layer.layer, static_cast<std::uint32_t>( std::max( 1, rect.width ) ), static_cast<std::uint32_t>( std::max( 1, rect.height ) ) );
				zwlr_layer_surface_v1_set_margin( layer.layer, rect.y - m.y, 0, 0, rect.x - m.x );
				if ( !layer.configured )
				{
					// The size and place go with the first buffer, after the compositor's first configure.
					layer.dirty = true;
					wl_surface_commit( layer.surface );
				}
			}

			void destroyLayer( Layer& layer )
			{
				if ( !layer.shown() )
				{
					return;
				}
				zwlr_layer_surface_v1_destroy( layer.layer );
				if ( layer.viewport != nullptr )
				{
					wp_viewport_destroy( layer.viewport );
				}
				wl_surface_destroy( layer.surface );
				layer = Layer{};
				on_popup_ &= &layer != &popup_layer_;
			}

			static void onLayerConfigure( void* data, zwlr_layer_surface_v1* surface, std::uint32_t serial, std::uint32_t /*width*/, std::uint32_t /*height*/ )
			{
				auto* self = static_cast<WaylandBackend*>( data );
				zwlr_layer_surface_v1_ack_configure( surface, serial );
				for ( Layer* layer : { &self->popup_layer_, &self->highlight_layer_ } )
				{
					if ( layer->layer == surface )
					{
						layer->configured = true;
						if ( std::exchange( layer->dirty, false ) )
						{
							layer == &self->popup_layer_ ? self->paintPopup() : self->paintHighlight();
						}
					}
				}
			}

			// The compositor took it away (its monitor went).
			static void onLayerClosed( void* data, zwlr_layer_surface_v1* surface )
			{
				auto* self = static_cast<WaylandBackend*>( data );
				if ( self->popup_layer_.layer == surface )
				{
					self->hidePopup();
				}
				if ( self->highlight_layer_.layer == surface )
				{
					self->hideHighlight();
				}
			}

			// A buffer of `width` x `height` the compositor doesn't hold now.
			static ShmBuffer* freeBuffer( wl_shm* shm, Layer& layer, int width, int height )
			{
				std::erase_if( layer.buffers, [&]( const auto& buffer ) { return !buffer->busy() && !buffer->fits( width, height ); } );
				for ( const auto& buffer : layer.buffers )
				{
					if ( !buffer->busy() )
					{
						return buffer.get();
					}
				}
				auto& made = layer.buffers.emplace_back( std::make_unique<ShmBuffer>( shm, width, height ) );
				return made->fits( width, height ) ? made.get() : nullptr;
			}

			// Draws a layer into a new buffer of `width` x `height` device pixels and shows it at its logical size.
			template <typename Draw>
			void present( Layer& layer, int width, int height, Draw&& draw )
			{
				if ( !layer.shown() || width <= 0 || height <= 0 )
				{
					return;
				}
				if ( !layer.configured )
				{
					layer.dirty = true;
					return;
				}
				ShmBuffer* buffer = freeBuffer( shm_, layer, width, height );
				if ( buffer == nullptr )
				{
					log::error( "wayland: no shared memory for a {}x{} buffer", width, height );
					return;
				}
				cairo_t* cr = cairo_create( buffer->surface() );
				std::forward<Draw>( draw )( cr );
				cairo_destroy( cr );
				wl_surface_attach( layer.surface, buffer->attach(), 0, 0 );
				wl_surface_damage_buffer( layer.surface, 0, 0, width, height );
				if ( layer.viewport != nullptr )
				{
					wp_viewport_set_destination( layer.viewport, layer.rect.width, layer.rect.height );
				}
				wl_surface_commit( layer.surface );
			}

			void paintPopup()
			{
				if ( !popup_visible_ || !popup_.image )
				{
					return;
				}
				present( popup_layer_, popup_size_.width, popup_size_.height, [this]( cairo_t* cr ) {
					const std::string_view badge = badge_until_ != Clock::time_point{} ? std::string_view( badge_ ) : std::string_view();
					cairo_set_operator( cr, CAIRO_OPERATOR_SOURCE );
					cairo_set_source_rgba( cr, 0.0, 0.0, 0.0, 0.0 );
					cairo_paint( cr );
					cairo_set_operator( cr, CAIRO_OPERATOR_OVER );
					render::composePopup( cr, *popup_.image, scroll_, popup_size_, popup_.style, badge );
					if ( select_anchor_ && select_focus_ )
					{
						render::drawSelection( cr, *popup_.image, *select_anchor_, *select_focus_, scroll_, popup_size_, popup_.style );
					}
				} );
			}

			void paintHighlight()
			{
				const double s = highlight_layer_.scale;
				present( highlight_layer_, static_cast<int>( std::ceil( highlight_rect_.width * s ) ), static_cast<int>( std::ceil( highlight_rect_.height * s ) ), [&]( cairo_t* cr ) {
					cairo_set_operator( cr, CAIRO_OPERATOR_SOURCE );
					cairo_set_source_rgba( cr, 0.0, 0.0, 0.0, 0.0 );
					cairo_paint( cr );
					cairo_set_operator( cr, CAIRO_OPERATOR_OVER );
					cairo_scale( cr, s, s );
					render::drawHighlight( cr, pieceBoxes(), look_, highlight_color_ );
				} );
			}

			// An area one of our surfaces has just left keeps counting as covered for OCR until the window below will have
			// painted it again.
			void vacate( const Rect& rect )
			{
				const auto now = Clock::now();
				std::erase_if( vacated_, [&]( const auto& area ) { return area.second < now; } );
				if ( !rect.empty() )
				{
					vacated_.emplace_back( rect, now + std::chrono::milliseconds( 150 ) );
				}
			}

			// Screen areas painted by our own surfaces, for the OCR capture thread. A fill is left out: the text under it is
			// what OCR reads.
			void publishOverlays()
			{
				std::vector<Overlay> overlays;
				for ( const auto& [rect, until] : vacated_ )
				{
					overlays.push_back( { .rect = rect, .underneath = nullptr, .stipple = 0, .until = until } );
				}
				if ( popup_visible_ )
				{
					overlays.push_back( { .rect = popup_rect_, .underneath = nullptr, .stipple = 0 } );
				}
				for ( const Rect& piece : highlight_layer_.shown() ? highlight_pieces_ : std::vector<Rect>{} )
				{
					const Rect r{ .x = highlight_rect_.x + piece.x, .y = highlight_rect_.y + piece.y, .width = piece.width, .height = piece.height };
					const int  t = std::max( 1, look_.thickness );
					switch ( look_.shape )
					{
						case render::HighlightShape::Fill:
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

			// One surface spans the whole highlight; each line of the text is a piece of it (surface coordinates).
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

			// The popup follows the window its text came from: closing it, moving it to another workspace or going to
			// another window closes the popup too. Our surfaces never take the focus.
			void watchSource( std::uint64_t window )
			{
				source_ = window;
				active_ = 0;
				if ( window != 0 )
				{
					for ( const auto& client : hyprland::clients() )
					{
						if ( client.focus == 0 )
						{
							active_ = client.address;
						}
					}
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
				// Clicking an entry copies its headword.
				const auto* region = popup_.image ? popup_.image->regionAt( content_y ) : nullptr;
				if ( region != nullptr && !region->text.empty() && setClipboard( region->text ) )
				{
					showBadge( text::tr( "Copied ✓" ), std::chrono::milliseconds( 900 ) );
				}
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
					if ( std::string text = popup_.image->selectedText( *select_anchor_, *select_focus_ ); !text.empty() && setClipboard( std::move( text ) ) )
					{
						showBadge( text::tr( "Copied ✓" ), std::chrono::milliseconds( 900 ) );
						return;
					}
				}
				select_anchor_.reset();
				select_focus_.reset();
				paintPopup();
			}

			// What applications offer for selections: each offer's types, until it is replaced.
			static void onDataOffer( void* data, zwlr_data_control_device_v1* /*device*/, zwlr_data_control_offer_v1* offer )
			{
				auto* self = static_cast<WaylandBackend*>( data );
				self->offers_.emplace( offer, std::vector<std::string>{} );
				static constexpr zwlr_data_control_offer_v1_listener listener{ .offer = []( void* backend, zwlr_data_control_offer_v1* object, const char* type ) {
					auto& offers = static_cast<WaylandBackend*>( backend )->offers_;
					if ( const auto it = offers.find( object ); it != offers.end() )
					{
						it->second.emplace_back( type );
					}
				} };
				zwlr_data_control_offer_v1_add_listener( offer, &listener, self );
			}

			void dropOffer( zwlr_data_control_offer_v1* offer )
			{
				if ( offer != nullptr && offers_.erase( offer ) != 0 )
				{
					zwlr_data_control_offer_v1_destroy( offer );
				}
			}

			static void onDataDeviceFinished( void* data, zwlr_data_control_device_v1* device )
			{
				auto* self = static_cast<WaylandBackend*>( data );
				zwlr_data_control_device_v1_destroy( device );
				self->data_device_ = nullptr;
			}

			// Text selected in any application, as X11's PRIMARY. The one there already when the daemon starts is left alone.
			static void onPrimarySelection( void* data, zwlr_data_control_device_v1* /*device*/, zwlr_data_control_offer_v1* offer )
			{
				auto* self = static_cast<WaylandBackend*>( data );
				if ( !std::exchange( self->primary_seen_, true ) || offer == nullptr || self->selection_mode_ == config::SelectionMode::Off )
				{
					self->dropOffer( offer );
					return;
				}
				const auto&        types = self->offers_[offer];
				const auto         type  = std::ranges::find_first_of( types, std::array<std::string_view, 3>{ "text/plain;charset=utf-8", "UTF8_STRING", "text/plain" } );
				std::array<int, 2> pipe{ -1, -1 };
				if ( type != types.end() && ::pipe2( pipe.data(), O_CLOEXEC | O_NONBLOCK ) == 0 )
				{
					self->endSelectionRead();
					zwlr_data_control_offer_v1_receive( offer, type->c_str(), pipe[1] );
					wl_display_flush( self->display_ );
					::close( pipe[1] );
					self->selection_fd_ = pipe[0];
				}
				self->dropOffer( offer );
			}

			void endSelectionRead()
			{
				if ( selection_fd_ >= 0 )
				{
					::close( selection_fd_ );
					selection_fd_ = -1;
				}
				selection_text_.clear();
			}

			// The selected text arrives through a pipe; read as it comes, without waiting for the application.
			void readSelection()
			{
				std::array<char, 4096> buffer{};
				ssize_t                got = 0;
				while ( ( got = ::read( selection_fd_, buffer.data(), buffer.size() ) ) > 0 )
				{
					if ( selection_text_.size() < 65536 )
					{
						selection_text_.append( buffer.data(), static_cast<std::size_t>( got ) );
					}
				}
				if ( got < 0 && errno == EAGAIN )
				{
					return;
				}
				std::string text = std::exchange( selection_text_, {} );
				endSelectionRead();
				if ( text.empty() || !events_.selection || ( selection_mode_ == config::SelectionMode::WithTrigger && !trigger_active_ ) )
				{
					return;
				}
				events_.selection( std::move( text ), pointer() );
			}

			// The clipboard holds `text` while no other application takes it.
			bool setClipboard( std::string text )
			{
				if ( data_device_ == nullptr )
				{
					return false;
				}
				if ( clipboard_source_ != nullptr )
				{
					zwlr_data_control_source_v1_destroy( clipboard_source_ );
				}
				clipboard_        = std::move( text );
				clipboard_source_ = zwlr_data_control_manager_v1_create_data_source( data_control_ );
				for ( const char* type : { "text/plain;charset=utf-8", "UTF8_STRING", "text/plain", "STRING", "TEXT" } )
				{
					zwlr_data_control_source_v1_offer( clipboard_source_, type );
				}
				static constexpr zwlr_data_control_source_v1_listener listener{
					.send =
							[]( void* data, zwlr_data_control_source_v1* /*source*/, const char* /*type*/, std::int32_t fd ) {
								// Short text, so the pipe takes it at once.
								const std::string& held = static_cast<WaylandBackend*>( data )->clipboard_;
								for ( std::size_t done = 0; done < held.size(); )
								{
									const auto wrote = ::write( fd, held.data() + done, held.size() - done );
									if ( wrote <= 0 )
									{
										break;
									}
									done += static_cast<std::size_t>( wrote );
								}
								::close( fd );
							},
					.cancelled =
							[]( void* data, zwlr_data_control_source_v1* source ) {
								auto* self = static_cast<WaylandBackend*>( data );
								zwlr_data_control_source_v1_destroy( source );
								if ( self->clipboard_source_ == source )
								{
									self->clipboard_source_ = nullptr;
								}
							},
				};
				zwlr_data_control_source_v1_add_listener( clipboard_source_, &listener, this );
				zwlr_data_control_device_v1_set_selection( data_device_, clipboard_source_ );
				return true;
			}

			wl_display*                                                     display_           = nullptr;
			wl_event_queue*                                                 sync_queue_        = nullptr; // round trips of syncBinds: they must not dispatch the shortcut events queued on the default queue
			wl_registry*                                                    registry_          = nullptr;
			hyprland_global_shortcuts_manager_v1*                           shortcuts_manager_ = nullptr;
			wl_compositor*                                                  compositor_        = nullptr;
			wl_shm*                                                         shm_               = nullptr;
			zwlr_layer_shell_v1*                                            layer_shell_       = nullptr;
			wp_viewporter*                                                  viewporter_        = nullptr;
			wl_seat*                                                        seat_              = nullptr;
			wl_pointer*                                                     pointer_           = nullptr;
			std::vector<Output>                                             outputs_;
			zwlr_data_control_manager_v1*                                   data_control_     = nullptr;
			zwlr_data_control_device_v1*                                    data_device_      = nullptr;
			zwlr_data_control_source_v1*                                    clipboard_source_ = nullptr;
			std::string                                                     clipboard_;
			std::map<zwlr_data_control_offer_v1*, std::vector<std::string>> offers_;
			bool                                                            primary_seen_ = false;
			int                                                             selection_fd_ = -1;
			std::string                                                     selection_text_;
			int                                                             wake_fd_   = -1;
			int                                                             events_fd_ = -1;
			std::string                                                     hyprland_version_;

			std::map<std::string, std::unique_ptr<Shortcut>> shortcuts_;
			std::set<std::string>                            bound_;
			bool                                             prepared_      = false;
			bool                                             lua_           = true;
			bool                                             wheel_swapped_ = false;
			// hyprland.conf only: the binds Hyprland has, whether the wheel is kept, and the wheel delay to put back.
			std::set<std::string>       present_;
			bool                        kept_         = false;
			std::int64_t                scroll_delay_ = 300;
			std::optional<std::int64_t> saved_delay_;
			text::Both                  binds_problem_;

			bool                       popup_visible_ = false;
			PopupContent               popup_;
			Rect                       popup_rect_;
			render::PopupSize          popup_size_;
			Layer                      popup_layer_;
			int                        scroll_    = 0;
			bool                       selecting_ = false;
			std::optional<std::size_t> select_anchor_;
			std::optional<std::size_t> select_focus_;
			Point                      select_press_;
			std::uint32_t              select_button_ = BTN_RIGHT;
			// The pointer over the popup, in its logical pixels.
			bool          on_popup_      = false;
			double        pointer_x_     = 0.0;
			double        pointer_y_     = 0.0;
			bool          axis_discrete_ = false;
			double        axis_rest_     = 0.0;
			std::uint64_t source_        = 0;
			std::uint64_t active_        = 0;

			Layer                                           highlight_layer_;
			Rect                                            highlight_rect_;
			std::vector<Rect>                               highlight_pieces_;
			int                                             highlight_lines_ = 0;
			render::Color                                   highlight_color_;
			std::vector<std::pair<Rect, Clock::time_point>> vacated_;
			std::unique_ptr<ScreenReader>                   screen_;
			std::mutex                                      overlays_mutex_;
			std::vector<Overlay>                            overlays_;
			int                                             popup_offset_x_ = 0;
			int                                             popup_offset_y_ = 10;
			Clock::time_point                               badge_until_;
			std::string                                     badge_;

			config::KeyChord          chord_;
			config::KeyGroup          sentence_key_;
			config::LengthKeys        length_keys_;
			bool                      sentence_held_    = false;
			bool                      sentence_pressed_ = false;
			std::bitset<last_key + 1> keys_down_;
			bool                      trigger_active_ = false;
			config::SelectionMode     selection_mode_ = config::SelectionMode::Off;

			std::chrono::milliseconds delay_{ 20 };
			int                       move_threshold_ = 3;
			bool                      scan_pending_   = false;
			Clock::time_point         scan_deadline_;
			Clock::time_point         last_scan_;
			Clock::time_point         next_poll_;
			Clock::time_point         probe_time_;
			Point                     probe_point_;
			double                    probe_speed_ = 0.0;
			Point                     polled_;
			Point                     last_point_{ .x = INT_MIN / 2, .y = INT_MIN / 2 };

			std::function<void( std::vector<std::string> )> recording_;
			std::vector<std::string>                        recorded_;

			Events                  events_;
			std::mutex              tasks_mutex_;
			std::vector<Task>       tasks_;
			render::HighlightLook   look_;
			config::PopupPlacement  placement_      = config::PopupPlacement::BelowText;
			bool                    highlight_auto_ = false;
			bool                    wheel_length_   = true;
			std::atomic<bool>       quit_{ false };
			std::atomic<double>     scale_{ 1.0 };
			std::atomic<bool>       dark_{ false };
			std::atomic<Clock::rep> last_input_{ 0 };
		};

	} // namespace

	Result<std::unique_ptr<Backend>> createWaylandBackend()
	{
		auto backend = std::make_unique<WaylandBackend>();
		if ( auto opened = backend->open(); !opened )
		{
			return std::unexpected( opened.error() );
		}
		return backend;
	}

} // namespace lexiglance::platform
