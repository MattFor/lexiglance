#include "AtspiCapture.h"

#include "AskAgain.h"
#include "LinkedText.h"
#include "TerminalCells.h"

#include <lexiglance/core/Log.h>
#include <lexiglance/core/Utf8.h>

#include <atspi/atspi.h>
#include <gio/gio.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <limits>
#include <memory>
#include <ranges>
#include <string>
#include <unordered_map>
#include <vector>

namespace lexiglance::platform
{

	namespace
	{

		using Clock = std::chrono::steady_clock;

		// How long one capture may keep asking applications; a hung one otherwise stalls every lookup after it.
		constexpr auto capture_budget = std::chrono::milliseconds( 1200 );
		// Upkeep between captures: how often, and for how long at most each time.
		constexpr auto upkeep_interval = std::chrono::milliseconds( 200 );
		constexpr auto upkeep_budget   = std::chrono::milliseconds( 20 );
		// How long a window that answers a hit test with itself is asked again.
		constexpr auto hit_test_patience = std::chrono::milliseconds( 500 );
		// Links of one sentence that are read; each takes about a millisecond.
		constexpr int max_links = 32;

		template <typename T>
		struct Unref
		{
			void operator()( T* object ) const noexcept
			{
				if ( object != nullptr )
				{
					g_object_unref( object );
				}
			}
		};

		template <typename T>
		using Ref = std::unique_ptr<T, Unref<T>>;

		// Owns a GError out-parameter and clears it after every call.
		class ErrorSink
		{
		public:
			ErrorSink() = default;
			~ErrorSink()
			{
				clear();
			}

			ErrorSink( const ErrorSink& )            = delete;
			ErrorSink& operator=( const ErrorSink& ) = delete;
			ErrorSink( ErrorSink&& )                 = delete;
			ErrorSink& operator=( ErrorSink&& )      = delete;

			GError** out() noexcept
			{
				clear();
				return &error_;
			}

			[[nodiscard]] bool failed() const noexcept
			{
				return error_ != nullptr;
			}

			void clear() noexcept
			{
				g_clear_error( &error_ );
			}

		private:
			GError* error_ = nullptr;
		};

		std::optional<Rect> toRect( AtspiRect* box )
		{
			if ( box == nullptr )
			{
				return std::nullopt;
			}
			const Rect rect{ .x = box->x, .y = box->y, .width = box->width, .height = box->height };
			g_free( box );
			return rect.empty() ? std::nullopt : std::optional<Rect>( rect );
		}

		// Where an application measures places from: the screen, or (native Wayland windows) the window's top-left
		// corner, which Firefox counts in device pixels.
		struct Space
		{
			AtspiCoordType type = ATSPI_COORD_TYPE_SCREEN;
			Point          origin;
			double         scale = 1.0;

			[[nodiscard]] Point in( Point p ) const noexcept
			{
				return { .x = static_cast<int>( std::lround( ( p.x - origin.x ) * scale ) ), .y = static_cast<int>( std::lround( ( p.y - origin.y ) * scale ) ) };
			}

			[[nodiscard]] std::optional<Rect> out( std::optional<Rect> r ) const noexcept
			{
				if ( !r || type == ATSPI_COORD_TYPE_SCREEN )
				{
					return r;
				}
				const int x0 = static_cast<int>( std::floor( r->x / scale ) );
				const int y0 = static_cast<int>( std::floor( r->y / scale ) );
				const int x1 = static_cast<int>( std::ceil( ( r->x + r->width ) / scale ) );
				const int y1 = static_cast<int>( std::ceil( ( r->y + r->height ) / scale ) );
				return Rect{ .x = origin.x + x0, .y = origin.y + y0, .width = x1 - x0, .height = y1 - y0 };
			}
		};

		Space spaceOf( const WindowInfo& window, AtspiAccessible* application )
		{
			if ( !window.native )
			{
				return {};
			}
			gchar*     toolkit = atspi_accessible_get_toolkit_name( application, nullptr );
			const bool device  = toolkit != nullptr && std::string_view( toolkit ) == "Gecko";
			g_free( toolkit );
			return { .type = ATSPI_COORD_TYPE_WINDOW, .origin = window.origin, .scale = device ? window.scale : 1.0 };
		}

		// GTK 4 answers no to every point in window coordinates: those are checked against the extents.
		bool contains( AtspiComponent* component, Point point, AtspiCoordType type, ErrorSink& error )
		{
			if ( type == ATSPI_COORD_TYPE_SCREEN )
			{
				return atspi_component_contains( component, point.x, point.y, type, error.out() ) != 0;
			}
			const auto extents = toRect( atspi_component_get_extents( component, type, error.out() ) );
			return extents && extents->contains( point );
		}

		// What bounds() needs of a capture.
		struct Handle
		{
			std::shared_ptr<AtspiText> text;
			Space                      space;
			// From cellWidth().
			int cell = 0;
			// Where the sentence comes from, and which of its characters is the one under the pointer.
			std::vector<TextPiece<std::shared_ptr<AtspiText>>> pieces;
			int                                                origin = 0;
		};

		struct Passage
		{
			std::string text;
			int         start = 0;
			int         end   = 0;
		};

		// The sentence or line that holds a character.
		std::optional<Passage> passageAt( AtspiText* text, int offset, AtspiTextGranularity granularity, ErrorSink& error )
		{
			AtspiTextRange* range = atspi_text_get_string_at_offset( text, offset, granularity, error.out() );
			if ( range == nullptr )
			{
				return std::nullopt;
			}
			std::optional<Passage> passage;
			if ( range->content != nullptr && range->start_offset <= offset && range->end_offset > offset )
			{
				passage = { .text = range->content, .start = range->start_offset, .end = range->end_offset };
			}
			g_free( range->content );
			g_free( range );
			return passage;
		}

		std::optional<Rect> characterBox( AtspiText* text, const Space& space, int offset, ErrorSink& error )
		{
			return space.out( toRect( atspi_text_get_character_extents( text, offset, space.type, error.out() ) ) );
		}

		// Where characters of one element are.
		std::optional<Rect> rangeBox( AtspiText* text, const Space& space, int start, int end )
		{
			ErrorSink error;
			if ( auto range = space.out( toRect( atspi_text_get_range_extents( text, start, end, space.type, error.out() ) ) ) )
			{
				return range;
			}
			// Some toolkits do not implement range extents: join the first and last character boxes.
			const auto first = characterBox( text, space, start, error );
			const auto last  = characterBox( text, space, end - 1, error );
			if ( !first || !last || last->y != first->y )
			{
				return first;
			}
			return Rect{ .x = first->x, .y = first->y, .width = last->x + last->width - first->x, .height = std::max( first->height, last->height ) };
		}

		// The element that stands at a U+FFFC of a text, when it has text itself.
		std::optional<LinkedText<std::shared_ptr<AtspiText>>::Link> linkAt( AtspiText* text, int offset )
		{
			ErrorSink                  error;
			const Ref<AtspiHypertext>  hypertext( atspi_accessible_get_hypertext_iface( ATSPI_ACCESSIBLE( text ) ) );
			const int                  index = hypertext ? atspi_hypertext_get_link_index( hypertext.get(), offset, error.out() ) : -1;
			const Ref<AtspiHyperlink>  link( index >= 0 ? atspi_hypertext_get_link( hypertext.get(), index, error.out() ) : nullptr );
			const Ref<AtspiAccessible> object( link ? atspi_hyperlink_get_object( link.get(), 0, error.out() ) : nullptr );
			Ref<AtspiText>             inner( object ? atspi_accessible_get_text_iface( object.get() ) : nullptr );
			gchar*                     content = inner ? atspi_text_get_text( inner.get(), 0, -1, error.out() ) : nullptr;
			if ( content == nullptr )
			{
				return std::nullopt;
			}
			LinkedText<std::shared_ptr<AtspiText>>::Link out{ .element = std::move( inner ), .text = content };
			g_free( content );
			return out;
		}

		// VTE (seen in 0.84) takes character n of a row to be in cell n, for the point as for the boxes, whatever the
		// characters before it fill. The width of a cell where cellStarts() is to be used instead; 0 where each character
		// fills one, or the terminal places them in a way of its own, which it knows better.
		int cellWidth( AtspiText* text, const Space& space, const Passage& row, ErrorSink& error )
		{
			const auto starts = cellStarts( row.text );
			const int  count  = row.end - row.start;
			if ( std::ssize( starts ) != count + 1 || std::ranges::equal( starts, std::views::iota( 0, count + 1 ) ) )
			{
				return 0;
			}
			// How wide a cell is only a narrow character tells: a row can be of wide ones alone.
			gchar*     content = atspi_text_get_text( text, 0, -1, error.out() );
			const auto letters = utf8::toUtf32( content != nullptr ? content : "" );
			const auto narrow  = std::ranges::find_if( letters, []( char32_t c ) { return c >= U' ' && c <= U'~'; } );
			g_free( content );
			const auto cell  = characterBox( text, space, narrow != letters.end() ? static_cast<int>( narrow - letters.begin() ) : row.start, error );
			const auto first = characterBox( text, space, row.start, error );
			const auto last  = characterBox( text, space, row.end - 1, error );
			if ( !cell || !first || !last )
			{
				return 0;
			}
			const int  x      = last->x - first->x;
			const bool taken  = x == ( count - 1 ) * cell->width;
			const bool agreed = x == starts[static_cast<std::size_t>( count - 1 )] * cell->width;
			return taken || agreed ? cell->width : 0;
		}

		// Where a terminal draws the characters from `start` to `end`: a box for each row.
		std::vector<Rect> cellBoxes( AtspiText* text, const Space& space, int cell, int start, int end )
		{
			ErrorSink         error;
			std::vector<Rect> boxes;
			while ( start < end )
			{
				const auto row   = passageAt( text, start, ATSPI_TEXT_GRANULARITY_LINE, error );
				const auto first = row ? characterBox( text, space, row->start, error ) : std::nullopt;
				if ( !first )
				{
					break;
				}
				const auto starts  = cellStarts( row->text );
				const auto cell_of = [&]( int offset ) { return starts[std::min( static_cast<std::size_t>( offset - row->start ), starts.size() - 1 )]; };
				const int  stop    = std::min( end, row->end );
				const int  left    = cell_of( start );
				const int  right   = cell_of( stop );
				boxes.push_back( { .x = first->x + ( left * cell ), .y = first->y, .width = ( right - left ) * cell, .height = first->height } );
				start = stop;
			}
			return boxes;
		}

		// Screen readers set org.a11y.Status.IsEnabled; toolkits such as Qt and Chromium only export their accessibility tree
		// once it is true.
		bool enableToolkitAccessibility()
		{
			ErrorSink                  error;
			const Ref<GDBusConnection> bus( g_bus_get_sync( G_BUS_TYPE_SESSION, nullptr, error.out() ) );
			if ( !bus )
			{
				log::warn( "accessibility: no session bus" );
				return false;
			}

			std::array<GVariant*, 3> arguments{
				g_variant_new_string( "org.a11y.Status" ),
				g_variant_new_string( "IsEnabled" ),
				g_variant_new_variant( g_variant_new_boolean( TRUE ) ),
			};
			GVariant* reply = g_dbus_connection_call_sync(
					bus.get(),
					"org.a11y.Bus",
					"/org/a11y/bus",
					"org.freedesktop.DBus.Properties",
					"Set",
					g_variant_new_tuple( arguments.data(), arguments.size() ),
					nullptr,
					G_DBUS_CALL_FLAGS_NONE,
					1000,
					nullptr,
					error.out()
			);
			if ( reply != nullptr )
			{
				g_variant_unref( reply );
				return true;
			}
			log::warn( "accessibility: cannot enable the accessibility bus" );
			return false;
		}

		class AtspiCapture final : public TextCapture
		{
		public:
			AtspiCapture( bool enable_accessibility, bool x11_windows_only ) :
				toolkits_asked_( enable_accessibility ),
				x11_windows_only_( x11_windows_only )
			{
				// Once per process: a second call says it is done already even when the first failed, and using the library
				// then ends the program.
				static const bool available = atspi_init() <= 1;
				if ( !available )
				{
					log::warn( "accessibility: AT-SPI initialisation failed" );
					return;
				}
				// A hung application must never stall scanning for long.
				atspi_set_timeout( 300, 3000 );
				if ( enable_accessibility )
				{
					toolkits_enabled_ = enableToolkitAccessibility();
				}
				desktop_.reset( atspi_get_desktop( 0 ) );
			}

			~AtspiCapture() override
			{
				pids_.clear();
				proxies_.clear();
				desktop_.reset();
			}

			AtspiCapture( const AtspiCapture& )            = delete;
			AtspiCapture& operator=( const AtspiCapture& ) = delete;
			AtspiCapture( AtspiCapture&& )                 = delete;
			AtspiCapture& operator=( AtspiCapture&& )      = delete;

			[[nodiscard]] std::string_view name() const noexcept override
			{
				return "at-spi";
			}

			std::optional<CapturedText> capture( Point point, const WindowInfo& window, CaptureScope scope ) override
			{
				const std::size_t max_chars = scope.characters;
				if ( !desktop_ || ( x11_windows_only_ && window.id == 0 ) )
				{
					return std::nullopt;
				}

				// Apply pending cache updates (children added, windows closed) delivered as D-Bus signals. Usually little is
				// left: idle() takes them in between captures.
				( void )drain( std::chrono::milliseconds( 30 ) );
				deadline_ = Clock::now() + capture_budget;

				// Without a PID any application's window under the point would match, even one hidden behind this one.
				Space space;
				auto  target = window.pid != 0 || window.id == 0 ? windowAt( point, window, space ) : Ref<AtspiAccessible>();
				if ( !target && window.active )
				{
					// Flatpak: _NET_WM_PID is the sandbox's PID (or missing), and the bus reports that of xdg-dbus-proxy; a window
					// without a PID is matched by being active. Only then: another window over it would read the text it hides.
					target = windowAt( point, window, space, true );
				}
				if ( !target )
				{
					return std::nullopt;
				}
				const Point at = space.in( point );

				ErrorSink error;
				target = deepest( target.get(), point, space );

				std::shared_ptr<AtspiText> text = Ref<AtspiText>( atspi_accessible_get_text_iface( target.get() ) );
				if ( !text )
				{
					// Qt's text views (QTextEdit, QTextBrowser) hit-test to their viewport, a child of the text.
					if ( const Ref<AtspiAccessible> parent( atspi_accessible_get_parent( target.get(), error.out() ) ); parent )
					{
						text = Ref<AtspiText>( atspi_accessible_get_text_iface( parent.get() ) );
					}
				}
				if ( !text )
				{
					// GTK notebooks (tabbed editors and terminals) do not hit-test their pages.
					int budget = 256;
					if ( const auto found = searchText( target.get(), at, space.type, 0, budget ) )
					{
						text = Ref<AtspiText>( atspi_accessible_get_text_iface( found.get() ) );
					}
				}
				if ( !text )
				{
					return std::nullopt;
				}
				if ( expired() )
				{
					log::debug( "accessibility: gave up on the application under the pointer after {} ms", capture_budget.count() );
					return std::nullopt;
				}

				int offset = atspi_text_get_offset_at_point( text.get(), at.x, at.y, space.type, error.out() );
				if ( offset < 0 || error.failed() )
				{
					return std::nullopt;
				}

				int        cell     = 0;
				const bool terminal = atspi_accessible_get_role( ATSPI_ACCESSIBLE( text.get() ), error.out() ) == ATSPI_ROLE_TERMINAL;
				if ( const auto row = terminal ? passageAt( text.get(), offset, ATSPI_TEXT_GRANULARITY_LINE, error ) : std::nullopt )
				{
					cell = cellWidth( text.get(), space, *row, error );
					if ( const auto first = cell > 0 ? characterBox( text.get(), space, row->start, error ) : std::nullopt )
					{
						offset = row->start + characterAt( cellStarts( row->text ), ( point.x - first->x ) / cell );
					}
				}
				const auto extents = [&]( int index ) {
					if ( cell == 0 )
					{
						return characterBox( text.get(), space, index, error );
					}
					const auto boxes = cellBoxes( text.get(), space, cell, index, index + 1 );
					return boxes.empty() ? std::nullopt : std::optional<Rect>( boxes.front() );
				};

				// Toolkits report the nearest character even past the end of a line; require the pointer to be on it. GTK 4 at
				// fractional scales hit-tests a few pixels beside the boxes it gives: a neighbour under the pointer counts.
				const auto widened = []( const std::optional<Rect>& r ) {
					return r ? std::optional<Rect>( Rect{ .x = r->x - 2, .y = r->y - 2, .width = r->width + 4, .height = r->height + 4 } ) : r;
				};
				auto character = extents( offset );
				if ( const auto slack = widened( character ); slack && !slack->contains( point ) )
				{
					std::optional<int> neighbour;
					for ( const int index : { offset - 1, offset + 1 } )
					{
						if ( const auto other = index >= 0 && space.type != ATSPI_COORD_TYPE_SCREEN ? widened( extents( index ) ) : std::nullopt; other && other->contains( point ) )
						{
							neighbour = index;
							break;
						}
					}
					if ( !neighbour )
					{
						return std::nullopt;
					}
					offset    = *neighbour;
					character = extents( offset );
				}

				// Firefox reads nothing at all when asked for more than there is: the end of every short paragraph went unread.
				const gint count   = atspi_text_get_character_count( text.get(), error.out() );
				const gint end     = offset + static_cast<gint>( max_chars );
				gchar*     content = atspi_text_get_text( text.get(), offset, count > offset && !error.failed() ? std::min( end, count ) : end, error.out() );
				if ( content == nullptr )
				{
					return std::nullopt;
				}
				CapturedText captured{ .text = content, .offset = offset, .character = character.value_or( Rect{ .x = point.x, .y = point.y, .width = 1, .height = 1 } ) };
				g_free( content );

				auto handle = std::make_shared<Handle>( Handle{ .text = text, .space = space, .cell = cell, .pieces = { { .element = text, .length = std::numeric_limits<int>::max() } }, .origin = offset } );
				// The sentence around the lookup (or at least its line), for Anki notes.
				for ( const auto granularity : { ATSPI_TEXT_GRANULARITY_SENTENCE, ATSPI_TEXT_GRANULARITY_LINE } )
				{
					if ( auto passage = passageAt( text.get(), offset, granularity, error ); passage && !passage->text.empty() )
					{
						captured.sentence_offset = utf8::prefix( passage->text, static_cast<std::size_t>( offset - passage->start ) ).size();
						captured.sentence        = std::move( passage->text );
						if ( captured.sentence.contains( "\uFFFC" ) )
						{
							readLinks( captured, *handle, passage->start, passage->end, max_chars );
						}
						break;
					}
				}
				captured.handle = std::move( handle );
				return captured;
			}

			std::optional<Rect> bounds( const CapturedText& captured, std::size_t length ) override
			{
				const auto* handle = static_cast<const Handle*>( captured.handle.get() );
				if ( handle == nullptr || length == 0 )
				{
					return std::nullopt;
				}
				AtspiText*   text  = handle->text.get();
				const Space& space = handle->space;

				std::optional<Rect> all;
				const auto          join = [&all]( const Rect& box ) { all = all ? all->united( box ) : box; };
				if ( handle->cell > 0 )
				{
					const auto start = std::max( 0, captured.offset - static_cast<gint>( captured.rewound ) );
					std::ranges::for_each( cellBoxes( text, space, handle->cell, start, start + static_cast<gint>( length ) ), join );
					return all;
				}
				for ( const auto& piece : cut( handle->pieces, std::max( 0, handle->origin - static_cast<int>( captured.rewound ) ), static_cast<int>( length ) ) )
				{
					if ( const auto box = rangeBox( piece.element.get(), space, piece.start, piece.start + piece.length ) )
					{
						join( *box );
					}
				}
				return all;
			}

			std::vector<Rect> lineBounds( const CapturedText& captured, std::size_t length ) override
			{
				const auto* handle = static_cast<const Handle*>( captured.handle.get() );
				if ( handle == nullptr || handle->cell == 0 )
				{
					return TextCapture::lineBounds( captured, length );
				}
				const int start = std::max( 0, captured.offset - static_cast<int>( captured.rewound ) );
				return cellBoxes( handle->text.get(), handle->space, handle->cell, start, start + static_cast<int>( length ) );
			}

			// Messages from the accessibility bus are only taken in while its connection is dispatched. Left alone they
			// pile up, in the bus daemon and in our socket: every call then waits behind megabytes of events from busy
			// applications (browsers, Electron, Steam) and times out, and the cache of windows goes stale.
			std::optional<std::chrono::milliseconds> idle() override
			{
				if ( !desktop_ )
				{
					return std::nullopt;
				}
				return drain( upkeep_budget ) ? upkeep_interval : std::chrono::milliseconds( 5 );
			}

			void diagnose( std::vector<health::Check>& out ) override
			{
				health::Check check{ .id = "accessibility", .title = text::both( "Text in applications (accessibility)" ) };
				if ( !desktop_ )
				{
					check.status = health::Severity::Error;
					check.detail = text::both( "Lexiglance can't reach the accessibility bus (AT-SPI), so it can't read text in ordinary applications. Check that at-spi2-core is installed and that the session starts at-spi-bus-launcher, then restart Lexiglance." );
					check.fix    = "restart";
					out.push_back( std::move( check ) );
					return;
				}

				const bool kept_up = drain( std::chrono::milliseconds( 200 ) );
				ErrorSink  error;
				const auto started      = Clock::now();
				const int  applications = atspi_accessible_get_child_count( desktop_.get(), error.out() );
				const bool listed       = applications >= 0 && !error.failed();
				// A round trip through the bus daemon, which queues behind everything waiting for this connection.
				( void )atspi_accessible_get_process_id( desktop_.get(), error.out() );
				const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>( Clock::now() - started ).count();

				if ( !listed )
				{
					check.status = health::Severity::Error;
					check.detail = text::both( "The accessibility registry isn't responding, so text in ordinary applications can't be read. Restart Lexiglance to "
					                           "reconnect." );
					check.fix    = "restart";
				}
				else
				{
					check.status = elapsed > 250 || !kept_up ? health::Severity::Warning : health::Severity::Ok;
					check.detail = text::both( "Applications that expose their text: {}. The accessibility bus answered in {} ms (events handled: {}).", applications, elapsed, dispatched_ );
					if ( !kept_up )
					{
						check.detail.add( text::both( "Applications are sending accessibility events faster than Lexiglance can handle them." ) );
					}
					else if ( elapsed > 250 )
					{
						check.detail.add( text::both( "That is slow, so lookups in applications take longer." ) );
					}
				}
				if ( toolkits_asked_ && !toolkits_enabled_ )
				{
					check.detail.add( text::both( "Lexiglance couldn't ask Qt and Chromium applications to expose their text (no session bus)." ) );
				}
				out.push_back( std::move( check ) );
			}

		private:
			// Dispatches the accessibility bus's pending messages for at most `budget`; false when some are still waiting.
			bool drain( std::chrono::milliseconds budget )
			{
				const auto until = Clock::now() + budget;
				while ( g_main_context_iteration( nullptr, FALSE ) != 0 )
				{
					++dispatched_;
					if ( Clock::now() >= until )
					{
						return false;
					}
				}
				return true;
			}

			[[nodiscard]] bool expired() const
			{
				return Clock::now() >= deadline_;
			}

			// The deepest element under the point. Firefox answers the first hit test in a new page with the window, and only
			// then fetches where things are: 210 ms for 4,000 paragraphs.
			Ref<AtspiAccessible> deepest( AtspiAccessible* window, Point point, const Space& space ) const
			{
				const Point at  = space.in( point );
				const auto  hit = [&] {
					ErrorSink            error;
					Ref<AtspiAccessible> target( static_cast<AtspiAccessible*>( g_object_ref( window ) ) );
					for ( int depth = 0; depth < 64 && !expired(); ++depth )
					{
						const Ref<AtspiComponent> component( atspi_accessible_get_component_iface( target.get() ) );
						if ( !component )
						{
							break;
						}
						Ref<AtspiAccessible> child( atspi_component_get_accessible_at_point( component.get(), at.x, at.y, space.type, error.out() ) );
						if ( !child || child.get() == target.get() )
						{
							break;
						}
						target = std::move( child );
					}
					return target;
				};
				return askAgain( hit, [&]( const Ref<AtspiAccessible>& target ) { return target.get() != window || !holdsPart( window, point, space ); }, std::min( deadline_, Clock::now() + hit_test_patience ) );
			}

			// Whether a window says itself that one of its parts, each a U+FFFC of its text, is at the point.
			static bool holdsPart( AtspiAccessible* window, Point point, const Space& space )
			{
				ErrorSink            error;
				const Point          at = space.in( point );
				const Ref<AtspiText> text( atspi_accessible_get_text_iface( window ) );
				const int            offset  = text ? atspi_text_get_offset_at_point( text.get(), at.x, at.y, space.type, error.out() ) : -1;
				gchar*               content = offset >= 0 ? atspi_text_get_text( text.get(), offset, offset + 1, error.out() ) : nullptr;
				const bool           part    = content != nullptr && std::string_view( content ) == "\uFFFC";
				g_free( content );
				const auto box = part ? characterBox( text.get(), space, offset, error ) : std::nullopt;
				return box && box->contains( point );
			}

			// Puts the text of the links in the sentence, which is from character `start` to `end` of its element, in their
			// place, and so in what is looked up: up to `characters` of it.
			void readLinks( CapturedText& captured, Handle& handle, int start, int end, std::size_t characters ) const
			{
				LinkedText<std::shared_ptr<AtspiText>> linked( [this]( const std::shared_ptr<AtspiText>& text, int at ) { return expired() ? std::nullopt : linkAt( text.get(), at ); }, max_links );
				const std::string_view                 sentence = captured.sentence;
				const std::string_view                 rest     = sentence.substr( captured.sentence_offset );
				linked.addOpened( handle.text, sentence.substr( 0, captured.sentence_offset ), start );
				const std::size_t offset = linked.text().size();
				handle.origin            = static_cast<int>( utf8::length( linked.text() ) );
				// The character under the pointer is no link: the hit test would have found that.
				const std::string_view under = utf8::prefix( rest, 1 );
				linked.add( handle.text, under, captured.offset );
				linked.addOpened( handle.text, rest.substr( under.size() ), captured.offset + 1 );
				captured.sentence        = linked.text();
				captured.sentence_offset = offset;
				// What was read past the end of the sentence.
				linked.add( handle.text, std::string_view( captured.text ).substr( utf8::offsetOf( captured.text, static_cast<std::size_t>( end - captured.offset ) ) ), end );
				captured.text = utf8::prefix( std::string_view( linked.text() ).substr( offset ), characters );
				handle.pieces = linked.pieces();
			}

			std::uint32_t pidOf( AtspiAccessible* application )
			{
				if ( const auto it = pids_.find( application ); it != pids_.end() )
				{
					return it->second;
				}
				ErrorSink  error;
				const auto pid = static_cast<std::uint32_t>( atspi_accessible_get_process_id( application, error.out() ) );
				pids_.emplace( application, pid );
				return pid;
			}

			bool proxied( AtspiAccessible* application )
			{
				if ( const auto it = proxies_.find( application ); it != proxies_.end() )
				{
					return it->second;
				}
				std::ifstream comm( std::format( "/proc/{}/comm", pidOf( application ) ) );
				std::string   name;
				std::getline( comm, name );
				return proxies_.emplace( application, name == "xdg-dbus-proxy" ).first->second;
			}

			// The showing element with text under the point, found by walking the tree where hit-testing stops. Page tabs are
			// entered regardless of their extents, which cover only the tab label (or nothing).
			Ref<AtspiAccessible> searchText( AtspiAccessible* node, Point point, AtspiCoordType type, int depth, int& budget )
			{
				ErrorSink  error;
				const auto count = std::min( atspi_accessible_get_child_count( node, error.out() ), 64 );
				for ( int i = 0; i < count && budget > 0 && !expired(); ++i )
				{
					--budget;
					Ref<AtspiAccessible>     child( atspi_accessible_get_child_at_index( node, i, error.out() ) );
					const Ref<AtspiStateSet> states( child ? atspi_accessible_get_state_set( child.get() ) : nullptr );
					if ( !states || atspi_state_set_contains( states.get(), ATSPI_STATE_SHOWING ) == 0 )
					{
						continue;
					}
					const Ref<AtspiComponent> component( atspi_accessible_get_component_iface( child.get() ) );
					const bool                inside = component && contains( component.get(), point, type, error );
					if ( !inside && atspi_accessible_get_role( child.get(), error.out() ) != ATSPI_ROLE_PAGE_TAB )
					{
						continue;
					}
					if ( inside && Ref<AtspiText>( atspi_accessible_get_text_iface( child.get() ) ) )
					{
						return child;
					}
					if ( depth < 12 )
					{
						if ( auto found = searchText( child.get(), point, type, depth + 1, budget ) )
						{
							return found;
						}
					}
				}
				return {};
			}

			// The showing top-level window containing the point, preferring the active one. With `proxy`, only an active window
			// is taken, and with a `pid` only one of an application behind xdg-dbus-proxy. `space`: where its application
			// measures from.
			Ref<AtspiAccessible> windowAt( Point point, const WindowInfo& info, Space& space, bool proxy = false )
			{
				const std::uint32_t pid = info.pid;
				ErrorSink           error;
				const auto          applications = atspi_accessible_get_child_count( desktop_.get(), error.out() );
				if ( applications != known_applications_ )
				{
					pids_.clear();
					proxies_.clear();
					known_applications_ = applications;
				}

				Ref<AtspiAccessible> best;
				bool                 best_active = false;
				for ( int i = 0; i < applications && !expired(); ++i )
				{
					const Ref<AtspiAccessible> application( atspi_accessible_get_child_at_index( desktop_.get(), i, error.out() ) );
					if ( !application || ( proxy ? pid != 0 && !proxied( application.get() ) : pid != 0 && pidOf( application.get() ) != pid ) )
					{
						continue;
					}

					// A native window's application only knows places in its windows, so they can't be told apart by the point
					// (Firefox even sizes them in other units than their content): its active window is taken, else the first.
					const Space here    = spaceOf( info, application.get() );
					const Point at      = here.in( point );
					const auto  windows = atspi_accessible_get_child_count( application.get(), error.out() );
					for ( int j = 0; j < windows; ++j )
					{
						Ref<AtspiAccessible>     window( atspi_accessible_get_child_at_index( application.get(), j, error.out() ) );
						const Ref<AtspiStateSet> states( window ? atspi_accessible_get_state_set( window.get() ) : nullptr );
						if ( !states || atspi_state_set_contains( states.get(), ATSPI_STATE_SHOWING ) == 0 )
						{
							continue;
						}
						// Before the hit test, so inactive proxied windows cost no round trip.
						const bool active = atspi_state_set_contains( states.get(), ATSPI_STATE_ACTIVE ) != 0;
						if ( proxy && !active )
						{
							continue;
						}
						const Ref<AtspiComponent> component( atspi_accessible_get_component_iface( window.get() ) );
						if ( !component || ( here.type == ATSPI_COORD_TYPE_SCREEN && !contains( component.get(), at, here.type, error ) ) )
						{
							continue;
						}
						if ( !best || ( active && !best_active ) )
						{
							best        = std::move( window );
							best_active = active;
							space       = here;
						}
					}
				}
				return best;
			}

			Ref<AtspiAccessible>                                desktop_;
			std::unordered_map<AtspiAccessible*, std::uint32_t> pids_;
			std::unordered_map<AtspiAccessible*, bool>          proxies_;
			int                                                 known_applications_ = -1;
			Clock::time_point                                   deadline_;
			std::uint64_t                                       dispatched_       = 0;
			bool                                                toolkits_asked_   = false;
			bool                                                toolkits_enabled_ = false;
			bool                                                x11_windows_only_ = false;
		};

	} // namespace

	std::unique_ptr<TextCapture> createAtspiCapture( bool enable_accessibility, bool x11_windows_only )
	{
		return std::make_unique<AtspiCapture>( enable_accessibility, x11_windows_only );
	}

} // namespace lexiglance::platform
