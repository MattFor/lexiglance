#include "Portal.h"

#include <lexiglance/core/Log.h>

#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <format>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace lexiglance::platform
{

	namespace
	{

		constexpr const char* desktop_name        = "org.freedesktop.portal.Desktop";
		constexpr const char* desktop_path        = "/org/freedesktop/portal/desktop";
		constexpr const char* shortcuts_interface = "org.freedesktop.portal.GlobalShortcuts";
		constexpr const char* cast_interface      = "org.freedesktop.portal.ScreenCast";

		// A dialog waits for the user; everything else answers at once.
		constexpr guint dialog_timeout = 600;
		constexpr guint call_timeout   = 15;

		struct VariantUnref
		{
			void operator()( GVariant* value ) const noexcept
			{
				g_variant_unref( value );
			}
		};
		using Variant = std::unique_ptr<GVariant, VariantUnref>;

		// An a{sv} of these entries; the values are floating and taken.
		GVariant* vardict( std::initializer_list<std::pair<const char*, GVariant*>> entries )
		{
			GVariantBuilder builder;
			g_variant_builder_init( &builder, G_VARIANT_TYPE_VARDICT );
			for ( const auto& [key, value] : entries )
			{
				g_variant_builder_add_value( &builder, g_variant_new_dict_entry( g_variant_new_string( key ), g_variant_new_variant( value ) ) );
			}
			return g_variant_builder_end( &builder );
		}

		GVariant* tuple( std::initializer_list<GVariant*> items )
		{
			std::vector<GVariant*> values( items );
			return g_variant_new_tuple( values.data(), values.size() );
		}

		std::string stringIn( GVariant* dict, const char* key )
		{
			const Variant value( dict != nullptr ? g_variant_lookup_value( dict, key, nullptr ) : nullptr );
			if ( value && ( g_variant_is_of_type( value.get(), G_VARIANT_TYPE_STRING ) || g_variant_is_of_type( value.get(), G_VARIANT_TYPE_OBJECT_PATH ) ) )
			{
				return g_variant_get_string( value.get(), nullptr );
			}
			return {};
		}

		// The shortcuts of a BindShortcuts answer or a ShortcutsChanged signal: a(sa{sv}).
		std::vector<Portal::Bound> boundIn( GVariant* list )
		{
			std::vector<Portal::Bound> bound;
			const gsize                count = list != nullptr ? g_variant_n_children( list ) : 0;
			for ( gsize i = 0; i < count; ++i )
			{
				const Variant entry( g_variant_get_child_value( list, i ) );
				const Variant id( g_variant_get_child_value( entry.get(), 0 ) );
				const Variant properties( g_variant_get_child_value( entry.get(), 1 ) );
				bound.push_back( { .id = g_variant_get_string( id.get(), nullptr ), .keys = stringIn( properties.get(), "trigger_description" ) } );
			}
			return bound;
		}

		// The portal's answer to a request: 0 given, 1 cancelled by the user, 2 anything else.
		struct Answer
		{
			std::uint32_t code = 2;
			Variant       results;
			text::Both    error;
		};

		class DesktopPortal final : public Portal
		{
		public:
			DesktopPortal( GDBusConnection* connection, std::string app_id, std::filesystem::path token, Callbacks callbacks ) :
				connection_( connection ),
				context_( g_main_context_new() ),
				loop_( g_main_loop_new( context_, FALSE ) ),
				app_id_( std::move( app_id ) ),
				token_( std::move( token ) ),
				callbacks_( std::move( callbacks ) )
			{
				const char* unique = g_dbus_connection_get_unique_name( connection_ );
				sender_            = unique != nullptr && *unique == ':' ? unique + 1 : "";
				std::ranges::replace( sender_, '.', '_' );
				// No dialog for a cast nothing could receive, and the health check says so from the start.
				if ( text::Both problem = pipeWireProblem(); !problem.empty() )
				{
					log::warn( "portal: no screen cast: {}", problem );
					cast_final_.store( true, std::memory_order_relaxed );
					state_.cast         = Cast::Failed;
					state_.cast_consent = Consent::Unavailable;
					state_.cast_problem = std::move( problem );
				}
				thread_ = std::thread( [this] { run(); } );
			}

			~DesktopPortal() override
			{
				invoke( [this] {
					quitting_ = true;
					g_main_loop_quit( loop_ );
				} );
				thread_.join();
				g_main_loop_unref( loop_ );
				g_main_context_unref( context_ );
				g_object_unref( connection_ );
			}

			DesktopPortal( const DesktopPortal& )            = delete;
			DesktopPortal& operator=( const DesktopPortal& ) = delete;
			DesktopPortal( DesktopPortal&& )                 = delete;
			DesktopPortal& operator=( DesktopPortal&& )      = delete;

			void bindShortcuts( std::vector<Shortcut> shortcuts ) override
			{
				invoke( [this, shortcuts = std::move( shortcuts )]() mutable {
					wanted_shortcuts_ = std::move( shortcuts );
					reconcile();
				} );
			}

			void wantCast( bool wanted ) override
			{
				{
					const std::scoped_lock lock( mutex_ );
					if ( wanted && ( state_.cast == Cast::Off || ( state_.cast == Cast::Failed && !cast_final_.load( std::memory_order_relaxed ) ) ) )
					{
						state_.cast = Cast::Opening;
					}
				}
				want_cast_.store( wanted, std::memory_order_release );
				invoke( [this] { reconcile(); } );
			}

			[[nodiscard]] State state() const override
			{
				const std::scoped_lock lock( mutex_ );
				return state_;
			}

			[[nodiscard]] std::shared_ptr<PipeWireStream> stream() const override
			{
				const std::scoped_lock lock( mutex_ );
				return stream_;
			}

		private:
			// A request's answer, filled in by onResponse.
			struct Wait
			{
				bool          done      = false;
				bool          timed_out = false;
				std::uint32_t code      = 2;
				Variant       results;
			};

			// Runs `task` on the portal's thread.
			void invoke( std::function<void()> task )
			{
				g_main_context_invoke_full(
						context_,
						G_PRIORITY_DEFAULT,
						[]( gpointer data ) -> gboolean {
							( *static_cast<std::function<void()>*>( data ) )();
							return G_SOURCE_REMOVE;
						},
						new std::function<void()>( std::move( task ) ),
						[]( gpointer data ) { delete static_cast<std::function<void()>*>( data ); }
				);
			}

			void run()
			{
				g_main_context_push_thread_default( context_ );
				// A program outside a sandbox names itself, so that the desktop remembers the user's answers for it.
				GError*       error = nullptr;
				const Variant registered( g_dbus_connection_call_sync(
						connection_,
						desktop_name,
						desktop_path,
						"org.freedesktop.host.portal.Registry",
						"Register",
						tuple( { g_variant_new_string( app_id_.c_str() ), vardict( {} ) } ),
						nullptr,
						G_DBUS_CALL_FLAGS_NONE,
						-1,
						nullptr,
						&error
				) );
				if ( !registered )
				{
					log::debug( "portal: no host registry ({}); the desktop sees no application id", error != nullptr ? error->message : "" );
					// Without the application's menu entry KDE's dialog names an unidentifiable application.
					if ( error != nullptr && std::string_view( error->message ).contains( "App info not found" ) )
					{
						update( []( State& state ) { state.unknown_app = true; } );
					}
					g_clear_error( &error );
				}
				const guint signals = g_dbus_connection_signal_subscribe(
						connection_,
						desktop_name,
						shortcuts_interface,
						nullptr,
						desktop_path,
						nullptr,
						G_DBUS_SIGNAL_FLAGS_NONE,
						&DesktopPortal::onShortcutSignal,
						this,
						nullptr
				);
				g_main_loop_run( loop_ );
				g_dbus_connection_signal_unsubscribe( connection_, signals );
				// The sharing indicator goes with the cast; the shortcuts stay stored with the desktop.
				closeCast();
				closeSession( shortcut_session_ );
				g_dbus_connection_flush_sync( connection_, nullptr, nullptr );
				g_main_context_pop_thread_default( context_ );
			}

			// Brings the shortcuts and the cast to what was last asked for. A dialog waits inside; what is asked meanwhile
			// is done after it.
			void reconcile()
			{
				if ( busy_ )
				{
					again_ = true;
					return;
				}
				busy_ = true;
				do
				{
					again_ = false;
					reconcileShortcuts();
					reconcileCast();
				} while ( again_ && !quitting_ );
				busy_ = false;
			}

			void update( const std::function<void( State& )>& change )
			{
				{
					const std::scoped_lock lock( mutex_ );
					change( state_ );
				}
				if ( callbacks_.changed )
				{
					callbacks_.changed();
				}
			}

			void reconcileShortcuts()
			{
				const bool same = wanted_shortcuts_.size() == bound_shortcuts_.size() && std::ranges::equal( wanted_shortcuts_, bound_shortcuts_, []( const Shortcut& a, const Shortcut& b ) {
									  return a.id == b.id && a.trigger == b.trigger && a.description == b.description;
								  } );
				if ( same || quitting_ )
				{
					return;
				}
				// A session binds once: other shortcuts take a new one.
				closeSession( shortcut_session_ );
				bound_shortcuts_ = wanted_shortcuts_;
				if ( bound_shortcuts_.empty() )
				{
					update( []( State& state ) {
						state.shortcuts = Consent::NotAsked;
						state.bound.clear();
					} );
					return;
				}
				update( []( State& state ) { state.shortcuts = Consent::Asking; } );
				const Answer created = request( shortcuts_interface, "CreateSession", call_timeout, [this]( const std::string& token ) {
					return tuple( { vardict( { { "handle_token", g_variant_new_string( token.c_str() ) }, { "session_handle_token", g_variant_new_string( nextToken().c_str() ) } } ) } );
				} );
				if ( created.code != 0 )
				{
					update( [&]( State& state ) {
						state.shortcuts = Consent::Unavailable;
						// No such interface needs no words of D-Bus: the health check says what it means.
						state.shortcuts_problem = created.error.english.contains( "UnknownMethod" ) ? text::Both()
						                        : created.error.empty()                             ? text::both( "the desktop wouldn't open a shortcuts session" )
						                                                                            : created.error;
					} );
					return;
				}
				shortcut_session_    = stringIn( created.results.get(), "session_handle" );
				const Answer  answer = request( shortcuts_interface, "BindShortcuts", dialog_timeout, [this]( const std::string& token ) {
					GVariantBuilder list;
					g_variant_builder_init( &list, G_VARIANT_TYPE( "a(sa{sv})" ) );
					for ( const Shortcut& shortcut : bound_shortcuts_ )
					{
						g_variant_builder_add_value(
								&list,
								tuple( { g_variant_new_string( shortcut.id.c_str() ),
								         vardict( { { "description", g_variant_new_string( shortcut.description.c_str() ) }, { "preferred_trigger", g_variant_new_string( shortcut.trigger.c_str() ) } } ) } )
						);
					}
					return tuple( { g_variant_new_object_path( shortcut_session_.c_str() ), g_variant_builder_end( &list ), g_variant_new_string( "" ), vardict( { { "handle_token", g_variant_new_string( token.c_str() ) } } ) } );
				} );
				const Variant list( answer.results ? g_variant_lookup_value( answer.results.get(), "shortcuts", G_VARIANT_TYPE( "a(sa{sv})" ) ) : nullptr );
				// GNOME 51 answers 2, not 1, when its dialog is cancelled; a real failure comes with an error.
				const bool declined = answer.code == 1 || ( answer.code == 2 && answer.error.empty() );
				update( [&]( State& state ) {
					state.shortcuts         = answer.code == 0 ? Consent::Given : declined ? Consent::Refused
					                                                                       : Consent::Unavailable;
					state.shortcuts_problem = answer.error;
					state.bound             = boundIn( list.get() );
				} );
				log::info(
						"portal: shortcuts {}{}",
						answer.code == 0 ? "bound"
						: declined       ? "declined by the user"
						                 : "unavailable",
						answer.error.empty() ? "" : ": " + answer.error.english
				);
			}

			void reconcileCast()
			{
				const bool wanted = want_cast_.load( std::memory_order_acquire ) && !quitting_;
				if ( wanted && cast_session_.empty() && !cast_final_.load( std::memory_order_relaxed ) )
				{
					openCast();
				}
				// A start under way finished first; what is asked now decides.
				if ( !want_cast_.load( std::memory_order_acquire ) || quitting_ )
				{
					closeCast();
				}
			}

			void openCast()
			{
				update( []( State& state ) { state.cast = Cast::Opening; } );
				// Refused or Unavailable is the answer for this run: asked no more. Anything else is tried at the next press.
				const auto failed = [this]( text::Both problem, std::optional<Consent> answer ) {
					closeSession( cast_session_ );
					cast_final_.store( answer.has_value(), std::memory_order_relaxed );
					log::warn( "portal: no screen cast: {}", problem );
					update( [&]( State& state ) {
						state.cast         = Cast::Failed;
						state.cast_consent = answer.value_or( state.cast_consent );
						state.cast_problem = std::move( problem );
					} );
				};
				const Answer created = request( cast_interface, "CreateSession", call_timeout, [this]( const std::string& token ) {
					return tuple( { vardict( { { "handle_token", g_variant_new_string( token.c_str() ) }, { "session_handle_token", g_variant_new_string( nextToken().c_str() ) } } ) } );
				} );
				if ( created.code != 0 )
				{
					failed( created.error.empty() ? text::both( "the desktop has no screen cast" ) : created.error, created.error.english.contains( "UnknownMethod" ) ? std::optional( Consent::Unavailable ) : std::nullopt );
					return;
				}
				cast_session_ = stringIn( created.results.get(), "session_handle" );

				// One monitor, the pointer as metadata (not drawn into the frames), the answer kept until revoked.
				const std::string restore  = readToken();
				const Answer      selected = request( cast_interface, "SelectSources", call_timeout, [&]( const std::string& token ) {
					GVariantBuilder options;
					g_variant_builder_init( &options, G_VARIANT_TYPE_VARDICT );
					const std::initializer_list<std::pair<const char*, GVariant*>> entries{
						{ "handle_token", g_variant_new_string( token.c_str() ) },
						{ "types", g_variant_new_uint32( 1 ) },
						{ "multiple", g_variant_new_boolean( FALSE ) },
						{ "cursor_mode", g_variant_new_uint32( 4 ) },
						{ "persist_mode", g_variant_new_uint32( 2 ) }
					};
					for ( const auto& [key, value] : entries )
					{
						g_variant_builder_add_value( &options, g_variant_new_dict_entry( g_variant_new_string( key ), g_variant_new_variant( value ) ) );
					}
					if ( !restore.empty() )
					{
						g_variant_builder_add_value( &options, g_variant_new_dict_entry( g_variant_new_string( "restore_token" ), g_variant_new_variant( g_variant_new_string( restore.c_str() ) ) ) );
					}
					return tuple( { g_variant_new_object_path( cast_session_.c_str() ), g_variant_builder_end( &options ) } );
				} );
				if ( selected.code != 0 )
				{
					failed( selected.error.empty() ? text::both( "the desktop refused the screen" ) : selected.error, selected.code == 1 ? std::optional( Consent::Refused ) : std::nullopt );
					return;
				}
				if ( restore.empty() )
				{
					update( []( State& state ) { state.cast_consent = Consent::Asking; } );
				}
				const Answer started = request( cast_interface, "Start", dialog_timeout, [this]( const std::string& token ) {
					return tuple( { g_variant_new_object_path( cast_session_.c_str() ), g_variant_new_string( "" ), vardict( { { "handle_token", g_variant_new_string( token.c_str() ) } } ) } );
				} );
				if ( started.code != 0 )
				{
					failed( started.code == 1 ? text::both( "the user didn't share the screen" ) : started.error.empty() ? text::both( "the screen cast didn't start" )
					                                                                                                     : started.error,
					        started.code == 1 ? std::optional( Consent::Refused ) : std::nullopt );
					return;
				}
				// A token serves once: the next start needs the new one.
				if ( const std::string token = stringIn( started.results.get(), "restore_token" ); !token.empty() )
				{
					writeToken( token );
				}
				const Variant streams( g_variant_lookup_value( started.results.get(), "streams", G_VARIANT_TYPE( "a(ua{sv})" ) ) );
				if ( !streams || g_variant_n_children( streams.get() ) == 0 )
				{
					failed( text::both( "the screen cast has no stream" ), std::nullopt );
					return;
				}
				guint32 node = 0;
				{
					const Variant first( g_variant_get_child_value( streams.get(), 0 ) );
					const Variant id( g_variant_get_child_value( first.get(), 0 ) );
					node = g_variant_get_uint32( id.get() );
				}

				GError*       error = nullptr;
				GUnixFDList*  fds   = nullptr;
				const Variant remote( g_dbus_connection_call_with_unix_fd_list_sync(
						connection_,
						desktop_name,
						desktop_path,
						cast_interface,
						"OpenPipeWireRemote",
						tuple( { g_variant_new_object_path( cast_session_.c_str() ), vardict( {} ) } ),
						G_VARIANT_TYPE( "(h)" ),
						G_DBUS_CALL_FLAGS_NONE,
						-1,
						nullptr,
						&fds,
						nullptr,
						&error
				) );
				int           fd = -1;
				if ( remote && fds != nullptr )
				{
					gint32 index = -1;
					{
						const Variant handle( g_variant_get_child_value( remote.get(), 0 ) );
						index = g_variant_get_handle( handle.get() );
					}
					fd = g_unix_fd_list_get( fds, index, &error );
				}
				if ( fds != nullptr )
				{
					g_object_unref( fds );
				}
				if ( fd < 0 )
				{
					text::Both problem = error != nullptr ? text::Both( error->message ) : text::both( "no PipeWire connection" );
					g_clear_error( &error );
					failed( std::move( problem ), std::nullopt );
					return;
				}
				// The stream may outlive this portal for as long as a read holds it.
				auto opened = openPipeWireStream( fd, node, [changed = callbacks_.changed] {
					if ( changed )
					{
						changed();
					}
				} );
				if ( !opened )
				{
					// Without PipeWire there is never a cast.
					failed( opened.error().message, Consent::Unavailable );
					return;
				}
				{
					const std::scoped_lock lock( mutex_ );
					stream_ = std::move( *opened );
				}
				log::info( "portal: screen cast started (node {})", node );
				update( []( State& state ) {
					state.cast         = Cast::Live;
					state.cast_consent = Consent::Given;
					state.cast_problem = {};
				} );
			}

			void closeCast()
			{
				std::shared_ptr<PipeWireStream> stream;
				{
					const std::scoped_lock lock( mutex_ );
					stream = std::exchange( stream_, nullptr );
				}
				stream.reset();
				const bool was = !cast_session_.empty();
				closeSession( cast_session_ );
				if ( was )
				{
					log::debug( "portal: screen cast closed" );
					update( []( State& state ) {
						if ( state.cast != Cast::Failed )
						{
							state.cast = Cast::Off;
						}
					} );
				}
			}

			void closeSession( std::string& session )
			{
				if ( session.empty() )
				{
					return;
				}
				const Variant closed(
						g_dbus_connection_call_sync( connection_, desktop_name, session.c_str(), "org.freedesktop.portal.Session", "Close", nullptr, nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr )
				);
				session.clear();
			}

			std::string nextToken()
			{
				return std::format( "lexiglance{}", ++tokens_ );
			}

			// Calls a method that answers through a Request object's Response signal, and waits for that.
			Answer request( const char* interface, const char* method, guint timeout, const std::function<GVariant*( const std::string& )>& parameters )
			{
				Wait              wait;
				const std::string token = nextToken();
				const std::string path  = std::format( "{}/request/{}/{}", desktop_path, sender_, token );
				const guint       subscription =
						g_dbus_connection_signal_subscribe( connection_, desktop_name, "org.freedesktop.portal.Request", "Response", path.c_str(), nullptr, G_DBUS_SIGNAL_FLAGS_NONE, &DesktopPortal::onResponse, &wait, nullptr );

				Answer        answer;
				GError*       error = nullptr;
				const Variant reply( g_dbus_connection_call_sync( connection_, desktop_name, desktop_path, interface, method, parameters( token ), nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr, &error ) );
				if ( !reply )
				{
					answer.error = error != nullptr ? text::Both( error->message ) : text::both( "no answer" );
					g_clear_error( &error );
					g_dbus_connection_signal_unsubscribe( connection_, subscription );
					return answer;
				}
				GSource* timer = g_timeout_source_new_seconds( timeout );
				g_source_set_callback(
						timer,
						[]( gpointer data ) -> gboolean {
							static_cast<Wait*>( data )->timed_out = true;
							return G_SOURCE_REMOVE;
						},
						&wait,
						nullptr
				);
				g_source_attach( timer, context_ );
				while ( !wait.done && !wait.timed_out && !quitting_ )
				{
					g_main_context_iteration( context_, TRUE );
				}
				g_source_destroy( timer );
				g_source_unref( timer );
				g_dbus_connection_signal_unsubscribe( connection_, subscription );
				answer.code    = wait.done ? wait.code : 2;
				answer.results = std::move( wait.results );
				if ( !wait.done )
				{
					answer.error = text::both( "{} got no answer", method );
				}
				return answer;
			}

			static void onResponse( GDBusConnection* /*connection*/, const gchar* /*sender*/, const gchar* /*path*/, const gchar* /*interface*/, const gchar* /*signal*/, GVariant* parameters, gpointer data )
			{
				auto*         wait = static_cast<Wait*>( data );
				const Variant code( g_variant_get_child_value( parameters, 0 ) );
				wait->code = g_variant_get_uint32( code.get() );
				wait->results.reset( g_variant_get_child_value( parameters, 1 ) );
				wait->done = true;
			}

			static void onShortcutSignal( GDBusConnection* /*connection*/, const gchar* /*sender*/, const gchar* /*path*/, const gchar* /*interface*/, const gchar* signal, GVariant* parameters, gpointer data )
			{
				auto*                  self = static_cast<DesktopPortal*>( data );
				const Variant          session( g_variant_get_child_value( parameters, 0 ) );
				const std::string_view name( signal );
				if ( self->shortcut_session_ != g_variant_get_string( session.get(), nullptr ) )
				{
					return;
				}
				if ( name == "ShortcutsChanged" )
				{
					const Variant list( g_variant_get_child_value( parameters, 1 ) );
					self->update( [&]( State& state ) { state.bound = boundIn( list.get() ); } );
					return;
				}
				if ( ( name == "Activated" || name == "Deactivated" ) && self->callbacks_.shortcut )
				{
					const Variant id( g_variant_get_child_value( parameters, 1 ) );
					const Variant time( g_variant_get_child_value( parameters, 2 ) );
					self->callbacks_.shortcut( g_variant_get_string( id.get(), nullptr ), name == "Activated", g_variant_get_uint64( time.get() ) );
				}
			}

			[[nodiscard]] std::string readToken() const
			{
				std::ifstream in( token_ );
				std::string   token;
				std::getline( in, token );
				return token;
			}

			void writeToken( const std::string& token ) const
			{
				std::error_code ec;
				std::filesystem::create_directories( token_.parent_path(), ec );
				const auto fresh = std::filesystem::path( token_ ).concat( ".new" );
				// It shares the screen without asking: this user's only, from the first byte.
				// NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open(2) takes the mode as a variadic argument
				const int fd = ::open( fresh.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600 );
				if ( fd < 0 )
				{
					return;
				}
				::fchmod( fd, 0600 ); // a left-over file keeps its old mode otherwise
				const std::string line = token + '\n';
				const bool        done = ::write( fd, line.data(), line.size() ) == static_cast<ssize_t>( line.size() );
				::close( fd );
				if ( !done )
				{
					return;
				}
				std::filesystem::rename( fresh, token_, ec );
			}

			GDBusConnection*      connection_;
			GMainContext*         context_;
			GMainLoop*            loop_;
			std::string           app_id_;
			std::filesystem::path token_;
			Callbacks             callbacks_;
			std::string           sender_;
			std::thread           thread_;

			// The portal thread's own.
			std::vector<Shortcut> wanted_shortcuts_;
			std::vector<Shortcut> bound_shortcuts_;
			std::string           shortcut_session_;
			std::string           cast_session_;
			bool                  busy_     = false;
			bool                  again_    = false;
			bool                  quitting_ = false;
			unsigned              tokens_   = 0;

			std::atomic<bool>               want_cast_{ false };
			std::atomic<bool>               cast_final_{ false };
			mutable std::mutex              mutex_;
			State                           state_;
			std::shared_ptr<PipeWireStream> stream_;
		};

	} // namespace

#ifndef LEXIGLANCE_HAVE_PIPEWIRE
	text::Both pipeWireProblem()
	{
		return text::both( "this build of Lexiglance has no PipeWire support" );
	}

	// Takes `changed` by value like the real one, which keeps it.
	// NOLINTNEXTLINE(performance-unnecessary-value-param)
	Result<std::unique_ptr<PipeWireStream>> openPipeWireStream( int fd, std::uint32_t /*node*/, std::function<void()> /*changed*/ )
	{
		::close( fd );
		return fail( "{}", pipeWireProblem() );
	}
#endif

	std::unique_ptr<Portal> createPortal( std::string app_id, std::filesystem::path token, Portal::Callbacks callbacks )
	{
		GError* error   = nullptr;
		gchar*  address = g_dbus_address_get_for_bus_sync( G_BUS_TYPE_SESSION, nullptr, &error );
		if ( address == nullptr )
		{
			log::warn( "portal: no session bus: {}", error != nullptr ? error->message : "" );
			g_clear_error( &error );
			return nullptr;
		}
		GDBusConnection* connection = g_dbus_connection_new_for_address_sync(
				address,
				// NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): GDBusConnectionFlags is a set of bit flags
				static_cast<GDBusConnectionFlags>( G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION ),
				nullptr,
				nullptr,
				&error
		);
		g_free( address );
		if ( connection == nullptr )
		{
			log::warn( "portal: no session bus: {}", error != nullptr ? error->message : "" );
			g_clear_error( &error );
			return nullptr;
		}
		return std::make_unique<DesktopPortal>( connection, std::move( app_id ), std::move( token ), std::move( callbacks ) );
	}

} // namespace lexiglance::platform
