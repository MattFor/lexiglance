#include "WlrScreen.h"

#include "HyprlandIpc.h"

#include <lexiglance/core/Log.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>
#include <wlr-screencopy-unstable-v1-client-protocol.h>

namespace lexiglance::platform
{

	namespace
	{

		struct Output
		{
			wl_output*  output = nullptr;
			std::string name;
		};

		// One frame of an output's region, copied into shared memory.
		struct Frame
		{
			std::uint32_t format     = 0;
			int           width      = 0;
			int           height     = 0;
			int           stride     = 0;
			bool          shm        = false;
			bool          copied     = false;
			bool          done       = false;
			bool          failed     = false;
			bool          flip       = false;
			wl_shm*       shm_global = nullptr;
			wl_buffer*    buffer     = nullptr;
			void*         data       = nullptr;
			std::size_t   size       = 0;
		};

		class WlrScreen final : public ScreenReader
		{
		public:
			explicit WlrScreen( double factor ) :
				factor_( factor )
			{
			}

			~WlrScreen() override
			{
				for ( const Output& output : outputs_ )
				{
					wl_output_release( output.output );
				}
				if ( manager_ != nullptr )
				{
					zwlr_screencopy_manager_v1_destroy( manager_ );
				}
				if ( shm_ != nullptr )
				{
					wl_shm_destroy( shm_ );
				}
				if ( registry_ != nullptr )
				{
					wl_registry_destroy( registry_ );
				}
				if ( display_ != nullptr )
				{
					wl_display_disconnect( display_ );
				}
			}

			WlrScreen( const WlrScreen& )            = delete;
			WlrScreen& operator=( const WlrScreen& ) = delete;
			WlrScreen( WlrScreen&& )                 = delete;
			WlrScreen& operator=( WlrScreen&& )      = delete;

			Result<> open()
			{
				display_ = wl_display_connect( nullptr );
				if ( display_ == nullptr )
				{
					return fail( "cannot connect to the Wayland display" );
				}
				registry_ = wl_display_get_registry( display_ );
				static constexpr wl_registry_listener listener{ .global = &WlrScreen::onGlobal, .global_remove = &WlrScreen::onGlobalRemove };
				wl_registry_add_listener( registry_, &listener, this );
				// The globals, then the outputs' names.
				wl_display_roundtrip( display_ );
				wl_display_roundtrip( display_ );
				if ( manager_ == nullptr || shm_ == nullptr )
				{
					return fail( "the compositor doesn't share the screen (no zwlr_screencopy_manager_v1)" );
				}
				return {};
			}

			[[nodiscard]] Rect bounds() override
			{
				Rect all;
				for ( const auto& monitor : hyprland::monitors() )
				{
					const Rect rect = devicePixels( monitor.rect, factor_ );
					all             = all.empty() ? rect : all.united( rect );
				}
				return all;
			}

			[[nodiscard]] std::optional<Rect> windowRect( std::uint64_t id ) override
			{
				for ( const auto& client : hyprland::clients() )
				{
					if ( client.address == id )
					{
						return devicePixels( client.rect, factor_ );
					}
				}
				return std::nullopt;
			}

			[[nodiscard]] std::vector<std::uint8_t> read( const Rect& region ) override
			{
				if ( region.empty() )
				{
					return {};
				}
				std::vector<std::uint8_t> rgb( static_cast<std::size_t>( region.width ) * static_cast<std::size_t>( region.height ) * 3, 0 );
				// Events of outputs plugged in or out since the last read.
				wl_display_roundtrip( display_ );
				for ( const auto& monitor : hyprland::monitors() )
				{
					const Rect part = intersection( region, devicePixels( monitor.rect, factor_ ) );
					if ( part.empty() )
					{
						continue;
					}
					// The logical pixels that cover the part.
					const int  x0      = static_cast<int>( std::floor( part.x / factor_ ) );
					const int  y0      = static_cast<int>( std::floor( part.y / factor_ ) );
					const Rect logical = intersection( { .x = x0, .y = y0, .width = static_cast<int>( std::ceil( ( part.x + part.width ) / factor_ ) ) - x0, .height = static_cast<int>( std::ceil( ( part.y + part.height ) / factor_ ) ) - y0 }, monitor.rect );
					const auto output  = std::ranges::find( outputs_, monitor.name, &Output::name );
					if ( logical.empty() || output == outputs_.end() || !copy( output->output, monitor, logical, part, region, rgb ) )
					{
						return {};
					}
				}
				return rgb;
			}

		private:
			static Rect intersection( const Rect& a, const Rect& b )
			{
				const int x0 = std::max( a.x, b.x );
				const int y0 = std::max( a.y, b.y );
				const int x1 = std::min( a.x + a.width, b.x + b.width );
				const int y1 = std::min( a.y + a.height, b.y + b.height );
				return x1 > x0 && y1 > y0 ? Rect{ .x = x0, .y = y0, .width = x1 - x0, .height = y1 - y0 } : Rect{};
			}

			static void onGlobal( void* data, wl_registry* registry, std::uint32_t name, const char* interface, std::uint32_t version )
			{
				auto* self = static_cast<WlrScreen*>( data );
				if ( std::strcmp( interface, wl_shm_interface.name ) == 0 && self->shm_ == nullptr )
				{
					self->shm_ = static_cast<wl_shm*>( wl_registry_bind( registry, name, &wl_shm_interface, 1 ) );
				}
				else if ( std::strcmp( interface, zwlr_screencopy_manager_v1_interface.name ) == 0 && self->manager_ == nullptr )
				{
					self->manager_ = static_cast<zwlr_screencopy_manager_v1*>( wl_registry_bind( registry, name, &zwlr_screencopy_manager_v1_interface, std::min( version, 3U ) ) );
				}
				else if ( std::strcmp( interface, wl_output_interface.name ) == 0 && version >= 4 )
				{
					auto* output = static_cast<wl_output*>( wl_registry_bind( registry, name, &wl_output_interface, 4 ) );
					self->outputs_.push_back( { .output = output, .name = {} } );
					self->globals_.push_back( name );
					static constexpr wl_output_listener listener{
						.geometry    = []( void*, wl_output*, std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t, const char*, const char*, std::int32_t ) {},
						.mode        = []( void*, wl_output*, std::uint32_t, std::int32_t, std::int32_t, std::int32_t ) {},
						.done        = []( void*, wl_output* ) {},
						.scale       = []( void*, wl_output*, std::int32_t ) {},
						.name        = &WlrScreen::onOutputName,
						.description = []( void*, wl_output*, const char* ) {},
					};
					wl_output_add_listener( output, &listener, self );
				}
			}

			static void onGlobalRemove( void* data, wl_registry* /*registry*/, std::uint32_t name )
			{
				auto* self = static_cast<WlrScreen*>( data );
				if ( const auto it = std::ranges::find( self->globals_, name ); it != self->globals_.end() )
				{
					const auto index = it - self->globals_.begin();
					wl_output_release( self->outputs_[static_cast<std::size_t>( index )].output );
					self->outputs_.erase( self->outputs_.begin() + index );
					self->globals_.erase( it );
				}
			}

			static void onOutputName( void* data, wl_output* output, const char* name )
			{
				for ( Output& entry : static_cast<WlrScreen*>( data )->outputs_ )
				{
					if ( entry.output == output )
					{
						entry.name = name;
					}
				}
			}

			static void onBuffer( void* data, zwlr_screencopy_frame_v1* frame, std::uint32_t format, std::uint32_t width, std::uint32_t height, std::uint32_t stride )
			{
				auto* f   = static_cast<Frame*>( data );
				f->format = format;
				f->width  = static_cast<int>( width );
				f->height = static_cast<int>( height );
				f->stride = static_cast<int>( stride );
				f->shm    = true;
				// Before version 3 nothing follows the buffer offers.
				if ( zwlr_screencopy_frame_v1_get_version( frame ) < 3 )
				{
					startCopy( frame, *f );
				}
			}

			static void startCopy( zwlr_screencopy_frame_v1* frame, Frame& f )
			{
				if ( !f.shm || f.copied )
				{
					f.failed = f.done = !f.shm;
					return;
				}
				f.copied     = true;
				f.size       = static_cast<std::size_t>( f.stride ) * static_cast<std::size_t>( f.height );
				const int fd = ::memfd_create( "lexiglance-screen", MFD_CLOEXEC );
				if ( fd < 0 || ::ftruncate( fd, static_cast<off_t>( f.size ) ) != 0 )
				{
					if ( fd >= 0 )
					{
						::close( fd );
					}
					f.failed = f.done = true;
					return;
				}
				f.data = ::mmap( nullptr, f.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0 );
				if ( f.data == MAP_FAILED )
				{
					f.data = nullptr;
					::close( fd );
					f.failed = f.done = true;
					return;
				}
				wl_shm_pool* pool = wl_shm_create_pool( f.shm_global, fd, static_cast<std::int32_t>( f.size ) );
				f.buffer          = wl_shm_pool_create_buffer( pool, 0, f.width, f.height, f.stride, f.format );
				wl_shm_pool_destroy( pool );
				::close( fd );
				zwlr_screencopy_frame_v1_copy( frame, f.buffer );
			}

			// Copies `logical` of a monitor, resampled to `part` (the reader's pixels), into `rgb`, the image of `region`.
			bool copy( wl_output* output, const hyprland::Monitor& monitor, const Rect& logical, const Rect& part, const Rect& region, std::vector<std::uint8_t>& rgb )
			{
				Frame                                              f{ .shm_global = shm_ };
				zwlr_screencopy_frame_v1*                          frame = zwlr_screencopy_manager_v1_capture_output_region( manager_, 0, output, logical.x - monitor.rect.x, logical.y - monitor.rect.y, logical.width, logical.height );
				static constexpr zwlr_screencopy_frame_v1_listener listener{
					.buffer = &WlrScreen::onBuffer,
					.flags  = []( void* data, zwlr_screencopy_frame_v1*, std::uint32_t flags ) { static_cast<Frame*>( data )->flip                        = ( flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT ) != 0; },
					.ready = []( void* data, zwlr_screencopy_frame_v1*, std::uint32_t, std::uint32_t, std::uint32_t ) { static_cast<Frame*>( data )->done = true; },
					.failed = []( void* data, zwlr_screencopy_frame_v1* ) { static_cast<Frame*>( data )->failed = static_cast<Frame*>( data )->done = true; },
					.damage       = []( void*, zwlr_screencopy_frame_v1*, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t ) {},
					.linux_dmabuf = []( void*, zwlr_screencopy_frame_v1*, std::uint32_t, std::uint32_t, std::uint32_t ) {},
					.buffer_done  = []( void* data, zwlr_screencopy_frame_v1* frame_v1 ) { startCopy( frame_v1, *static_cast<Frame*>( data ) ); },
				};
				zwlr_screencopy_frame_v1_add_listener( frame, &listener, &f );
				const bool ok = wait( f ) && convert( f, logical, part, region, rgb );
				zwlr_screencopy_frame_v1_destroy( frame );
				if ( !ok )
				{
					log::debug( "wayland: screencopy of {} failed", monitor.name );
				}
				if ( f.buffer != nullptr )
				{
					wl_buffer_destroy( f.buffer );
				}
				if ( f.data != nullptr )
				{
					::munmap( f.data, f.size );
				}
				return ok;
			}

			// The compositor answers within a frame or two; a stuck one doesn't hold up the capture thread.
			bool wait( Frame& f )
			{
				const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds( 500 );
				while ( !f.done )
				{
					if ( wl_display_dispatch_pending( display_ ) < 0 )
					{
						return false;
					}
					if ( f.done )
					{
						break;
					}
					wl_display_flush( display_ );
					const auto left = std::chrono::duration_cast<std::chrono::milliseconds>( deadline - std::chrono::steady_clock::now() ).count();
					pollfd     fd{ .fd = wl_display_get_fd( display_ ), .events = POLLIN, .revents = 0 };
					if ( left <= 0 || wl_display_prepare_read( display_ ) != 0 )
					{
						if ( left <= 0 )
						{
							return false;
						}
						continue;
					}
					if ( ::poll( &fd, 1, static_cast<int>( left ) ) <= 0 )
					{
						wl_display_cancel_read( display_ );
						return false;
					}
					if ( wl_display_read_events( display_ ) < 0 )
					{
						return false;
					}
				}
				return !f.failed;
			}

			// Of the frame's `size` pixels across `logical_size` logical ones, those under reader pixel `at` (counted from
			// `logical_from`), at least one.
			[[nodiscard]] std::pair<int, int> span( int at, int logical_from, int logical_size, int size ) const
			{
				const int from = std::clamp( static_cast<int>( std::floor( ( ( at / factor_ ) - logical_from ) * size / logical_size ) ), 0, size - 1 );
				const int to   = std::clamp( static_cast<int>( std::floor( ( ( ( at + 1 ) / factor_ ) - logical_from ) * size / logical_size ) ), from + 1, size );
				return { from, to };
			}

			// 32-bit pixels of either byte order to RGB, each pixel of `part` the average of the device pixels it covers.
			bool convert( const Frame& f, const Rect& logical, const Rect& part, const Rect& region, std::vector<std::uint8_t>& rgb ) const
			{
				int r = 2;
				int b = 0;
				switch ( f.format )
				{
					case WL_SHM_FORMAT_XRGB8888:
					case WL_SHM_FORMAT_ARGB8888:
						break;
					case WL_SHM_FORMAT_XBGR8888:
					case WL_SHM_FORMAT_ABGR8888:
						std::swap( r, b );
						break;
					default:
						log::warn( "wayland: the screen comes in pixel format {:#x}, which OCR can't read", f.format );
						return false;
				}
				const auto* pixels = static_cast<const std::uint8_t*>( f.data );
				for ( int y = 0; y < part.height; ++y )
				{
					const auto [y0, y1] = span( part.y + y, logical.y, logical.height, f.height );
					for ( int x = 0; x < part.width; ++x )
					{
						const auto [x0, x1] = span( part.x + x, logical.x, logical.width, f.width );
						unsigned int sum[3] = {};
						for ( int sy = y0; sy < y1; ++sy )
						{
							const int   row = f.flip ? f.height - 1 - sy : sy;
							const auto* p   = pixels + ( static_cast<std::size_t>( row ) * static_cast<std::size_t>( f.stride ) ) + ( static_cast<std::size_t>( x0 ) * 4 );
							for ( int sx = x0; sx < x1; ++sx, p += 4 )
							{
								sum[0] += p[r];
								sum[1] += p[1];
								sum[2] += p[b];
							}
						}
						const auto n   = static_cast<unsigned int>( ( y1 - y0 ) * ( x1 - x0 ) );
						auto*      out = rgb.data() + ( ( ( static_cast<std::size_t>( part.y - region.y + y ) * static_cast<std::size_t>( region.width ) ) + static_cast<std::size_t>( part.x - region.x + x ) ) * 3 );
						for ( int c = 0; c < 3; ++c )
						{
							out[c] = static_cast<std::uint8_t>( sum[c] / n );
						}
					}
				}
				return true;
			}

			wl_display*                 display_  = nullptr;
			wl_registry*                registry_ = nullptr;
			wl_shm*                     shm_      = nullptr;
			zwlr_screencopy_manager_v1* manager_  = nullptr;
			std::vector<Output>         outputs_;
			std::vector<std::uint32_t>  globals_;
			double                      factor_ = 1.0;
		};

		class ScaledCapture final : public TextCapture
		{
		public:
			using Make = std::function<Result<std::unique_ptr<TextCapture>>( double )>;

			ScaledCapture( std::unique_ptr<TextCapture> ocr, double factor, Make make ) :
				ocr_( std::move( ocr ) ),
				factor_( factor ),
				make_( std::move( make ) )
			{
			}

			[[nodiscard]] std::string_view name() const noexcept override
			{
				return ocr_->name();
			}

			[[nodiscard]] std::string describe() const override
			{
				return ocr_->describe();
			}

			[[nodiscard]] std::string problem() const override
			{
				return ocr_->problem();
			}

			[[nodiscard]] std::optional<CapturedText> capture( Point point, const WindowInfo& window, CaptureScope scope ) override
			{
				follow();
				auto text = ocr_->capture( up( point ), window, scope );
				if ( text )
				{
					text->character = down( text->character );
				}
				return text;
			}

			[[nodiscard]] std::optional<Rect> bounds( const CapturedText& text, std::size_t length ) override
			{
				const auto rect = ocr_->bounds( text, length );
				return rect ? std::optional<Rect>( down( *rect ) ) : std::nullopt;
			}

			[[nodiscard]] std::vector<Rect> lineBounds( const CapturedText& text, std::size_t length ) override
			{
				auto rects = ocr_->lineBounds( text, length );
				for ( Rect& rect : rects )
				{
					rect = down( rect );
				}
				return rects;
			}

			std::optional<std::chrono::milliseconds> idle() override
			{
				return ocr_->idle();
			}

			void diagnose( std::vector<health::Check>& out ) override
			{
				ocr_->diagnose( out );
			}

			// Averaged down to logical pixels, where the inspector draws the pointer and the text read.
			[[nodiscard]] std::optional<Snapshot> snapshot( Point point, const WindowInfo& window ) override
			{
				auto shot = ocr_->snapshot( up( point ), window );
				if ( !shot || factor_ == 1.0 )
				{
					return shot;
				}
				const Rect& from = shot->region;
				Snapshot    logical{ .region = down( from ), .rgb = {}, .lines = {} };
				const Rect& to = logical.region;
				if ( shot->rgb.size() == static_cast<std::size_t>( from.width ) * static_cast<std::size_t>( from.height ) * 3 && !from.empty() )
				{
					logical.rgb.assign( static_cast<std::size_t>( to.width ) * static_cast<std::size_t>( to.height ) * 3, 0 );
					const auto span = [this]( int at, int origin, int size ) {
						const int first = std::clamp( static_cast<int>( std::floor( at * factor_ ) ) - origin, 0, size - 1 );
						return std::pair{ first, std::clamp( static_cast<int>( std::floor( ( at + 1 ) * factor_ ) ) - origin, first + 1, size ) };
					};
					for ( int y = 0; y < to.height; ++y )
					{
						const auto [y0, y1] = span( to.y + y, from.y, from.height );
						for ( int x = 0; x < to.width; ++x )
						{
							const auto [x0, x1] = span( to.x + x, from.x, from.width );
							for ( int c = 0; c < 3; ++c )
							{
								unsigned int sum = 0;
								for ( int sy = y0; sy < y1; ++sy )
								{
									for ( int sx = x0; sx < x1; ++sx )
									{
										sum += shot->rgb[( ( ( static_cast<std::size_t>( sy ) * static_cast<std::size_t>( from.width ) ) + static_cast<std::size_t>( sx ) ) * 3 ) + static_cast<std::size_t>( c )];
									}
								}
								logical.rgb[( ( ( static_cast<std::size_t>( y ) * static_cast<std::size_t>( to.width ) ) + static_cast<std::size_t>( x ) ) * 3 ) + static_cast<std::size_t>( c )] = static_cast<std::uint8_t>( sum / static_cast<unsigned int>( ( y1 - y0 ) * ( x1 - x0 ) ) );
							}
						}
					}
				}
				for ( auto& line : shot->lines )
				{
					const Rect box = down( { .x = from.x + line.box.x, .y = from.y + line.box.y, .width = line.box.width, .height = line.box.height } );
					line.box       = { .x = box.x - to.x, .y = box.y - to.y, .width = box.width, .height = box.height };
					logical.lines.push_back( std::move( line ) );
				}
				return logical;
			}

		private:
			// The OCR is made for one factor (its text size unit); a scale changed since is read with a new one.
			void follow()
			{
				const auto now = screenFactor();
				if ( !now || *now == factor_ )
				{
					return;
				}
				auto made = make_( *now );
				if ( !made )
				{
					log::warn( "wayland: OCR stays at {}x: {}", factor_, made.error().message );
					return;
				}
				log::info( "wayland: OCR now reads the screen at {}x", *now );
				ocr_    = std::move( *made );
				factor_ = *now;
			}

			[[nodiscard]] Point up( Point point ) const
			{
				return { .x = static_cast<int>( std::floor( ( point.x + 0.5 ) * factor_ ) ), .y = static_cast<int>( std::floor( ( point.y + 0.5 ) * factor_ ) ) };
			}

			[[nodiscard]] Rect down( const Rect& rect ) const
			{
				const int x = static_cast<int>( std::floor( rect.x / factor_ ) );
				const int y = static_cast<int>( std::floor( rect.y / factor_ ) );
				return { .x = x, .y = y, .width = static_cast<int>( std::ceil( ( rect.x + rect.width ) / factor_ ) ) - x, .height = static_cast<int>( std::ceil( ( rect.y + rect.height ) / factor_ ) ) - y };
			}

			std::unique_ptr<TextCapture> ocr_;
			double                       factor_;
			Make                         make_;
		};

	} // namespace

	Result<std::unique_ptr<ScreenReader>> createWlrScreen( double factor )
	{
		auto screen = std::make_unique<WlrScreen>( factor );
		if ( auto opened = screen->open(); !opened )
		{
			return std::unexpected( opened.error() );
		}
		return screen;
	}

	Rect devicePixels( const Rect& rect, double factor )
	{
		const int x = static_cast<int>( std::floor( rect.x * factor ) );
		const int y = static_cast<int>( std::floor( rect.y * factor ) );
		return { .x = x, .y = y, .width = static_cast<int>( std::ceil( ( rect.x + rect.width ) * factor ) ) - x, .height = static_cast<int>( std::ceil( ( rect.y + rect.height ) * factor ) ) - y };
	}

	std::optional<double> screenFactor()
	{
		const auto monitors = hyprland::monitors();
		if ( monitors.empty() )
		{
			return std::nullopt;
		}
		const bool uniform = std::ranges::all_of( monitors, [&]( const hyprland::Monitor& monitor ) { return monitor.scale == monitors.front().scale; } );
		return uniform ? std::max( 1.0, monitors.front().scale ) : 1.0;
	}

	std::unique_ptr<TextCapture> scaledCapture( std::unique_ptr<TextCapture> ocr, double factor, std::function<Result<std::unique_ptr<TextCapture>>( double )> make )
	{
		return std::make_unique<ScaledCapture>( std::move( ocr ), factor, std::move( make ) );
	}

} // namespace lexiglance::platform
