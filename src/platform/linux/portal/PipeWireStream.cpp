#include "PipeWireStream.h"

#include <pipewire/pipewire.h>
#include <spa/buffer/meta.h>
#include <spa/param/video/format-utils.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <utility>

#include <dlfcn.h>
#include <unistd.h>

// SPA's pod builder macros expand to C99 compound literals and GNU statement expressions.
#ifdef __clang__
	#pragma clang diagnostic ignored "-Wc99-extensions"
	#pragma clang diagnostic ignored "-Wgnu-statement-expression-from-macro-expansion"
#endif

namespace lexiglance::platform
{

	namespace
	{

		// The functions of libpipewire used here; the rest of what PipeWire offers is inline in its headers. Looked up at
		// run time so that the daemon neither needs nor ships the library: the system's copy matches its PipeWire.
		struct Api
		{
			decltype( &pw_init )                  init                  = nullptr;
			decltype( &pw_thread_loop_new )       thread_loop_new       = nullptr;
			decltype( &pw_thread_loop_get_loop )  thread_loop_get_loop  = nullptr;
			decltype( &pw_thread_loop_start )     thread_loop_start     = nullptr;
			decltype( &pw_thread_loop_stop )      thread_loop_stop      = nullptr;
			decltype( &pw_thread_loop_destroy )   thread_loop_destroy   = nullptr;
			decltype( &pw_thread_loop_lock )      thread_loop_lock      = nullptr;
			decltype( &pw_thread_loop_unlock )    thread_loop_unlock    = nullptr;
			decltype( &pw_context_new )           context_new           = nullptr;
			decltype( &pw_context_destroy )       context_destroy       = nullptr;
			decltype( &pw_context_connect_fd )    context_connect_fd    = nullptr;
			decltype( &pw_core_disconnect )       core_disconnect       = nullptr;
			decltype( &pw_properties_new )        properties_new        = nullptr;
			decltype( &pw_stream_new )            stream_new            = nullptr;
			decltype( &pw_stream_add_listener )   stream_add_listener   = nullptr;
			decltype( &pw_stream_connect )        stream_connect        = nullptr;
			decltype( &pw_stream_destroy )        stream_destroy        = nullptr;
			decltype( &pw_stream_dequeue_buffer ) stream_dequeue_buffer = nullptr;
			decltype( &pw_stream_queue_buffer )   stream_queue_buffer   = nullptr;
			decltype( &pw_stream_update_params )  stream_update_params  = nullptr;
		};

		const Api* loadApi()
		{
			static const Api* const loaded = []() -> const Api* {
				void* library = dlopen( "libpipewire-0.3.so.0", RTLD_NOW | RTLD_LOCAL );
				if ( library == nullptr )
				{
					return nullptr;
				}
				static Api api;
				bool       complete = true;
				const auto bind     = [&]<typename F>( F& slot, const char* name ) {
					slot     = reinterpret_cast<F>( dlsym( library, name ) );
					complete = complete && slot != nullptr;
				};
				bind( api.init, "pw_init" );
				bind( api.thread_loop_new, "pw_thread_loop_new" );
				bind( api.thread_loop_get_loop, "pw_thread_loop_get_loop" );
				bind( api.thread_loop_start, "pw_thread_loop_start" );
				bind( api.thread_loop_stop, "pw_thread_loop_stop" );
				bind( api.thread_loop_destroy, "pw_thread_loop_destroy" );
				bind( api.thread_loop_lock, "pw_thread_loop_lock" );
				bind( api.thread_loop_unlock, "pw_thread_loop_unlock" );
				bind( api.context_new, "pw_context_new" );
				bind( api.context_destroy, "pw_context_destroy" );
				bind( api.context_connect_fd, "pw_context_connect_fd" );
				bind( api.core_disconnect, "pw_core_disconnect" );
				bind( api.properties_new, "pw_properties_new" );
				bind( api.stream_new, "pw_stream_new" );
				bind( api.stream_add_listener, "pw_stream_add_listener" );
				bind( api.stream_connect, "pw_stream_connect" );
				bind( api.stream_destroy, "pw_stream_destroy" );
				bind( api.stream_dequeue_buffer, "pw_stream_dequeue_buffer" );
				bind( api.stream_queue_buffer, "pw_stream_queue_buffer" );
				bind( api.stream_update_params, "pw_stream_update_params" );
				if ( !complete )
				{
					return nullptr;
				}
				api.init( nullptr, nullptr );
				return &api;
			}();
			return loaded;
		}

		// The size of a cursor's metadata with a bitmap of w x h. Mutter sends none unless up to 1024 x 1024 is accepted.
		constexpr std::int32_t cursorMeta( std::int32_t w, std::int32_t h )
		{
			return static_cast<std::int32_t>( sizeof( spa_meta_cursor ) + sizeof( spa_meta_bitmap ) ) + ( w * h * 4 );
		}

		class Stream final : public PipeWireStream
		{
		public:
			Stream( const Api& pw, std::function<void()> changed ) :
				pw_( pw ),
				changed_( std::move( changed ) )
			{
				events_.version       = PW_VERSION_STREAM_EVENTS;
				events_.process       = &Stream::onProcess;
				events_.param_changed = &Stream::onParamChanged;
			}

			~Stream() override
			{
				if ( loop_ != nullptr )
				{
					pw_.thread_loop_stop( loop_ );
				}
				if ( stream_ != nullptr )
				{
					pw_.stream_destroy( stream_ );
				}
				if ( core_ != nullptr )
				{
					pw_.core_disconnect( core_ );
				}
				if ( context_ != nullptr )
				{
					pw_.context_destroy( context_ );
				}
				if ( loop_ != nullptr )
				{
					pw_.thread_loop_destroy( loop_ );
				}
			}

			Stream( const Stream& )            = delete;
			Stream& operator=( const Stream& ) = delete;
			Stream( Stream&& )                 = delete;
			Stream& operator=( Stream&& )      = delete;

			Result<> start( int fd, std::uint32_t node )
			{
				loop_ = pw_.thread_loop_new( "lexiglance-cast", nullptr );
				if ( loop_ == nullptr )
				{
					::close( fd );
					return fail( "PipeWire couldn't start its thread" );
				}
				context_ = pw_.context_new( pw_.thread_loop_get_loop( loop_ ), nullptr, 0 );
				if ( context_ == nullptr )
				{
					::close( fd );
					return fail( "PipeWire couldn't make a context" );
				}
				// From here on the connection owns the descriptor, also when it fails.
				core_ = pw_.context_connect_fd( context_, fd, nullptr, 0 );
				if ( core_ == nullptr )
				{
					return fail( "couldn't connect to the screen cast's PipeWire node" );
				}
				stream_ = pw_.stream_new( core_, "lexiglance", pw_.properties_new( PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Screen", nullptr ) );
				if ( stream_ == nullptr )
				{
					return fail( "PipeWire couldn't make a stream" );
				}
				pw_.stream_add_listener( stream_, &listener_, &events_, this );

				std::array<std::uint8_t, 1024> buffer{};
				spa_pod_builder                builder = SPA_POD_BUILDER_INIT( buffer.data(), static_cast<std::uint32_t>( buffer.size() ) );
				const spa_rectangle            size{ .width = 1920, .height = 1080 };
				const spa_rectangle            smallest{ .width = 1, .height = 1 };
				const spa_rectangle            largest{ .width = 16384, .height = 16384 };
				const spa_fraction             rate{ .num = 60, .denom = 1 };
				const spa_fraction             slowest{ .num = 0, .denom = 1 };
				const spa_fraction             fastest{ .num = 1000, .denom = 1 };
				const auto*                    format = static_cast<const spa_pod*>( spa_pod_builder_add_object(
						&builder,
						SPA_TYPE_OBJECT_Format,
						SPA_PARAM_EnumFormat,
						SPA_FORMAT_mediaType,
						SPA_POD_Id( SPA_MEDIA_TYPE_video ),
						SPA_FORMAT_mediaSubtype,
						SPA_POD_Id( SPA_MEDIA_SUBTYPE_raw ),
						SPA_FORMAT_VIDEO_format,
						SPA_POD_CHOICE_ENUM_Id( 5, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_RGBA ),
						SPA_FORMAT_VIDEO_size,
						SPA_POD_CHOICE_RANGE_Rectangle( &size, &smallest, &largest ),
						SPA_FORMAT_VIDEO_framerate,
						SPA_POD_CHOICE_RANGE_Fraction( &rate, &slowest, &fastest )
				) );
				std::array<const spa_pod*, 1>  params{ format };
				// A set of flags, not one value.
				const auto flags = static_cast<pw_stream_flags>( PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
				if ( pw_.stream_connect( stream_, PW_DIRECTION_INPUT, node, flags, params.data(), static_cast<std::uint32_t>( params.size() ) ) < 0 )
				{
					return fail( "PipeWire couldn't connect the stream" );
				}
				if ( pw_.thread_loop_start( loop_ ) < 0 )
				{
					return fail( "PipeWire couldn't start its thread" );
				}
				return {};
			}

			[[nodiscard]] std::optional<Point> cursor() const override
			{
				const std::scoped_lock lock( mutex_ );
				return cursor_;
			}

			[[nodiscard]] Rect size() const override
			{
				// The pointer may come before any frame, which a still screen doesn't send.
				const std::scoped_lock lock( mutex_ );
				return { .x = 0, .y = 0, .width = width_ > 0 ? width_ : format_width_, .height = height_ > 0 ? height_ : format_height_ };
			}

			[[nodiscard]] bool waitFrame( std::chrono::milliseconds timeout ) const override
			{
				std::unique_lock lock( mutex_ );
				return arrived_.wait_for( lock, timeout, [this] { return !pixels_.empty(); } );
			}

			[[nodiscard]] std::vector<std::uint8_t> read( const Rect& region, int width, int height ) const override
			{
				const std::scoped_lock lock( mutex_ );
				if ( pixels_.empty() || width <= 0 || height <= 0 || region.empty() )
				{
					return {};
				}
				// BGR(x/A) or RGB(x/A), four bytes a pixel.
				const bool bgr = format_ == SPA_VIDEO_FORMAT_BGRx || format_ == SPA_VIDEO_FORMAT_BGRA;
				const auto at  = [&]( int x, int y, int channel ) -> float {
					x = std::clamp( x, 0, width_ - 1 );
					y = std::clamp( y, 0, height_ - 1 );
					return pixels_[( static_cast<std::size_t>( y ) * stride_ ) + ( static_cast<std::size_t>( x ) * 4 ) + static_cast<std::size_t>( bgr ? 2 - channel : channel )];
				};
				const double              sx = static_cast<double>( region.width ) / width;
				const double              sy = static_cast<double>( region.height ) / height;
				std::vector<std::uint8_t> rgb( static_cast<std::size_t>( width ) * static_cast<std::size_t>( height ) * 3 );
				for ( int y = 0; y < height; ++y )
				{
					// Bilinear between the four nearest pixels; a plain copy where the sizes match.
					const double fy = region.y + ( ( y + 0.5 ) * sy ) - 0.5;
					const int    y0 = static_cast<int>( std::floor( fy ) );
					const auto   wy = static_cast<float>( fy - y0 );
					for ( int x = 0; x < width; ++x )
					{
						const double fx = region.x + ( ( x + 0.5 ) * sx ) - 0.5;
						const int    x0 = static_cast<int>( std::floor( fx ) );
						const auto   wx = static_cast<float>( fx - x0 );
						for ( int c = 0; c < 3; ++c )
						{
							const float top    = ( at( x0, y0, c ) * ( 1.0F - wx ) ) + ( at( x0 + 1, y0, c ) * wx );
							const float bottom = ( at( x0, y0 + 1, c ) * ( 1.0F - wx ) ) + ( at( x0 + 1, y0 + 1, c ) * wx );
							rgb[( ( ( static_cast<std::size_t>( y ) * static_cast<std::size_t>( width ) ) + static_cast<std::size_t>( x ) ) * 3 ) + static_cast<std::size_t>( c )] =
									static_cast<std::uint8_t>( std::lround( ( top * ( 1.0F - wy ) ) + ( bottom * wy ) ) );
						}
					}
				}
				return rgb;
			}

		private:
			static void onParamChanged( void* data, std::uint32_t id, const spa_pod* param )
			{
				auto* self = static_cast<Stream*>( data );
				if ( param == nullptr || id != SPA_PARAM_Format )
				{
					return;
				}
				spa_video_info_raw info{};
				if ( spa_format_video_raw_parse( param, &info ) < 0 )
				{
					return;
				}
				{
					const std::scoped_lock lock( self->mutex_ );
					self->format_        = info.format;
					self->format_width_  = static_cast<int>( info.size.width );
					self->format_height_ = static_cast<int>( info.size.height );
				}
				std::array<std::uint8_t, 256> buffer{};
				spa_pod_builder               builder = SPA_POD_BUILDER_INIT( buffer.data(), static_cast<std::uint32_t>( buffer.size() ) );
				const auto*                   meta    = static_cast<const spa_pod*>( spa_pod_builder_add_object(
						&builder,
						SPA_TYPE_OBJECT_ParamMeta,
						SPA_PARAM_Meta,
						SPA_PARAM_META_type,
						SPA_POD_Id( SPA_META_Cursor ),
						SPA_PARAM_META_size,
						SPA_POD_CHOICE_RANGE_Int( cursorMeta( 64, 64 ), cursorMeta( 1, 1 ), cursorMeta( 1024, 1024 ) )
				) );
				std::array<const spa_pod*, 1> params{ meta };
				self->pw_.stream_update_params( self->stream_, params.data(), static_cast<std::uint32_t>( params.size() ) );
			}

			static void onProcess( void* data )
			{
				auto* self   = static_cast<Stream*>( data );
				bool  notify = false;
				while ( pw_buffer* buffer = self->pw_.stream_dequeue_buffer( self->stream_ ) )
				{
					notify = self->take( *buffer->buffer ) || notify;
					self->pw_.stream_queue_buffer( self->stream_, buffer );
				}
				if ( notify && self->changed_ )
				{
					self->changed_();
				}
			}

			// Keeps the frame and the pointer a buffer carries; whether that is news for the backend.
			bool take( const spa_buffer& buffer )
			{
				bool news   = false;
				bool frames = false;
				{
					const std::scoped_lock lock( mutex_ );
					const spa_data&        plane = buffer.datas[0];
					if ( buffer.n_datas > 0 && plane.data != nullptr && plane.chunk->size > 0 && ( plane.chunk->flags & SPA_CHUNK_FLAG_CORRUPTED ) == 0 )
					{
						const auto* header = static_cast<const spa_meta_header*>( spa_buffer_find_meta_data( &buffer, SPA_META_Header, sizeof( spa_meta_header ) ) );
						if ( header == nullptr || ( header->flags & SPA_META_HEADER_FLAG_CORRUPTED ) == 0 )
						{
							news              = news || pixels_.empty();
							const auto  row   = plane.chunk->stride > 0 ? static_cast<std::size_t>( plane.chunk->stride ) : static_cast<std::size_t>( std::max( format_width_, 1 ) ) * 4;
							const auto  rows  = std::min( static_cast<std::size_t>( plane.chunk->size ) / row, static_cast<std::size_t>( plane.maxsize - plane.chunk->offset ) / row );
							const auto* video = static_cast<const std::uint8_t*>( plane.data ) + plane.chunk->offset;
							pixels_.assign( video, video + ( rows * row ) );
							stride_ = row;
							width_  = format_width_ > 0 ? std::min( format_width_, static_cast<int>( row / 4 ) ) : static_cast<int>( row / 4 );
							height_ = format_height_ > 0 ? std::min( format_height_, static_cast<int>( rows ) ) : static_cast<int>( rows );
						}
					}
					if ( const auto* meta = static_cast<const spa_meta_cursor*>( spa_buffer_find_meta_data( &buffer, SPA_META_Cursor, sizeof( spa_meta_cursor ) ) );
					     meta != nullptr && spa_meta_cursor_is_valid( meta ) )
					{
						const Point at{ .x = meta->position.x, .y = meta->position.y };
						if ( !cursor_ || cursor_->x != at.x || cursor_->y != at.y )
						{
							cursor_ = at;
							news    = true;
						}
					}
					frames = !pixels_.empty();
				}
				if ( frames )
				{
					arrived_.notify_all();
				}
				return news;
			}

			const Api&            pw_;
			std::function<void()> changed_;
			pw_thread_loop*       loop_    = nullptr;
			pw_context*           context_ = nullptr;
			pw_core*              core_    = nullptr;
			pw_stream*            stream_  = nullptr;
			spa_hook              listener_{};
			pw_stream_events      events_{};

			mutable std::mutex              mutex_;
			mutable std::condition_variable arrived_;
			std::vector<std::uint8_t>       pixels_;
			std::size_t                     stride_        = 0;
			int                             width_         = 0;
			int                             height_        = 0;
			int                             format_width_  = 0;
			int                             format_height_ = 0;
			spa_video_format                format_        = SPA_VIDEO_FORMAT_BGRx;
			std::optional<Point>            cursor_;
		};

	} // namespace

	std::string pipeWireProblem()
	{
		return loadApi() != nullptr ? std::string() : std::string( "PipeWire isn't installed (libpipewire-0.3.so.0 wasn't found)" );
	}

	Result<std::unique_ptr<PipeWireStream>> openPipeWireStream( int fd, std::uint32_t node, std::function<void()> changed )
	{
		const Api* api = loadApi();
		if ( api == nullptr )
		{
			::close( fd );
			return fail( "{}", pipeWireProblem() );
		}
		auto stream = std::make_unique<Stream>( *api, std::move( changed ) );
		if ( auto started = stream->start( fd, node ); !started )
		{
			return std::unexpected( started.error() );
		}
		return stream;
	}

} // namespace lexiglance::platform
