#include "Daemon.h"

#include <lexiglance/core/Interface.h>
#include <lexiglance/core/Log.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Process.h>
#include <lexiglance/core/Thread.h>
#include <lexiglance/core/Version.h>
#include <lexiglance/ipc/Socket.h>

#include <array>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <print>
#include <span>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
	#include "Elevation.h"

	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#include <windows.h>
#else
	#include <pthread.h>
	#ifdef __APPLE__
		#include <sys/event.h>
	#endif
#endif

namespace
{

	namespace lg = lexiglance;

	constexpr std::string_view daemon_name = "lexiglanced";
	// How long tearing down may take before the process simply ends.
	constexpr auto shutdown_limit = std::chrono::seconds( 4 );

#ifndef _WIN32
	// Takes one of `signals` once it arrives within `interval`.
	bool takeSignal( const sigset_t& signals, const timespec& interval )
	{
	#ifdef __APPLE__
		// macOS has no sigtimedwait, and its sigpending() sees only the calling thread's signals; a kqueue sees the
		// process's, blocked ones included.
		static const int queue = [&signals] {
			const int made = ::kqueue();
			for ( const int number : { SIGINT, SIGTERM, SIGHUP } )
			{
				if ( made >= 0 && sigismember( &signals, number ) == 1 )
				{
					struct kevent change{};
					EV_SET( &change, number, EVFILT_SIGNAL, EV_ADD, 0, 0, nullptr );
					( void )::kevent( made, &change, 1, nullptr, 0, nullptr );
				}
			}
			return made;
		}();
		struct kevent got{};
		return queue >= 0 && ::kevent( queue, nullptr, 0, &got, 1, &interval ) > 0;
	#else
		return sigtimedwait( &signals, nullptr, &interval ) > 0;
	#endif
	}
#endif

	void usage()
	{
		std::println( "lexiglanced {} - Lexiglance lookup daemon", lg::version );
		std::println( "" );
		std::println( "  --replace    stop a running daemon (ending it if it hangs) and take over" );
		std::println( "  --verbose    debug logging" );
		std::println( "  --version    print the version and exit" );
		std::println( "  --interface-language <code>" );
		std::println( "               set the language of the interface and exit; the system's own is not set, but followed" );
#ifdef _WIN32
		std::println( "  --run-as-administrator on|off|status" );
		std::println( "               set up (run as administrator), remove or show the scheduled task that starts" );
		std::println( "               Lexiglance as administrator, for programs that run so (Overview -> Startup)" );
#endif
	}

	// lexiglanced --interface-language <code>: the choice made in the Windows setup, which can leave the settings window out.
	int setInterfaceLanguage( const std::string& code )
	{
		// Any other code stands for English.
		if ( lg::text::resolve( code ) != code )
		{
			std::println( stderr, "no interface language \"{}\"", code );
			return 2;
		}
		auto config = lg::config::Config::load( lg::paths::configFile() );
		if ( config )
		{
			config->interface_language = code == lg::text::resolve( {} ) ? std::string() : code;
		}
		const auto saved = config ? config->save( lg::paths::configFile() ) : std::unexpected( config.error() );
		if ( !saved )
		{
			std::println( stderr, "{}", saved.error().message );
			return 1;
		}
		return 0;
	}

	template <typename Predicate>
	bool waitUntil( Predicate done, std::chrono::milliseconds timeout )
	{
		const auto until = std::chrono::steady_clock::now() + timeout;
		while ( !done() )
		{
			if ( std::chrono::steady_clock::now() >= until )
			{
				return false;
			}
			std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) );
		}
		return true;
	}

	bool socketAnswers()
	{
		return lg::ipc::connectTo( lg::paths::ipcEndpoint(), std::chrono::milliseconds( 300 ) ).has_value();
	}

	// Takes over from the running daemon of this home: asks it to exit, and ends it when it does not. Daemons of other
	// homes (LEXIGLANCE_HOME) are left alone.
	bool replaceRunning( lg::process::InstanceLock& lock )
	{
		if ( auto client = lg::ipc::Client::connect( lg::paths::ipcEndpoint(), std::chrono::milliseconds( 1500 ) ) )
		{
			( void )client->call( "shutdown" );
		}
		if ( !waitUntil( [&] { return lock.retry(); }, shutdown_limit + std::chrono::seconds( 1 ) ) )
		{
			const int holder = lock.holder();
			lg::log::warn( "the running daemon (pid {}) did not exit; ending it", holder );
			if ( holder > 0 )
			{
				( void )lg::process::terminate( holder, daemon_name, std::chrono::seconds( 2 ) );
			}
			if ( !waitUntil( [&] { return lock.retry(); }, std::chrono::seconds( 3 ) ) )
			{
				return false;
			}
		}
		// The socket goes with its daemon; a file left behind is replaced when listening.
		( void )waitUntil( [] { return !socketAnswers(); }, std::chrono::seconds( 2 ) );
		return true;
	}

#ifdef _WIN32
	// The daemon asked to quit when its console is closed or interrupted (logging off ends the desktop backend itself).
	std::atomic<lg::daemon::Daemon*> running{ nullptr };

	BOOL WINAPI onConsoleEvent( DWORD event )
	{
		auto* daemon = running.load();
		if ( daemon == nullptr )
		{
			// Tearing down already: another interruption ends the process at once.
			return FALSE;
		}
		daemon->requestQuit();
		// Windows ends the process as soon as this returns from these events: time for the teardown first.
		if ( event == CTRL_CLOSE_EVENT || event == CTRL_LOGOFF_EVENT || event == CTRL_SHUTDOWN_EVENT )
		{
			std::this_thread::sleep_for( shutdown_limit );
		}
		return TRUE;
	}

	// The daemon has no window of its own (no console pops up when it starts); its output goes to the terminal it was
	// started from, if any.
	void attachConsole()
	{
		if ( AttachConsole( ATTACH_PARENT_PROCESS ) != FALSE )
		{
			FILE* stream = nullptr;
			( void )freopen_s( &stream, "CONOUT$", "w", stdout );
			( void )freopen_s( &stream, "CONOUT$", "w", stderr );
		}
	}

	// lexiglanced --run-as-administrator on|off|status [<account>]: what Overview -> Startup -> Run as administrator does
	// (Elevation.h). "on" runs as administrator; <account> (a SID) is the user it is for, since Windows may have given
	// the rights to another account (an administrator's password typed in for a standard user). Exit code 0 once done,
	// 3 when the rights went to another account, 4 when it is off but deleting the copy takes administrator rights.
	int runAsAdministrator( std::string_view request, std::string_view account )
	{
		namespace elevation = lg::daemon::elevation;
		// The daemon that runs from the copy keeps its files in use.
		const auto quit = [] {
			if ( auto client = lg::ipc::Client::connect( lg::paths::ipcEndpoint(), std::chrono::milliseconds( 1500 ) ) )
			{
				( void )client->call( "shutdown" );
			}
		};
		if ( request == "status" )
		{
			const auto program = elevation::taskProgram();
			if ( !program )
			{
				std::println( stderr, "{}", program.error().message );
				return 1;
			}
			std::println( "{}", program->empty() ? std::string( "off" ) : std::format( "on: {}", program->string() ) );
			return 0;
		}
		if ( request == "off" )
		{
			auto            removed = elevation::remove();
			std::error_code ec;
			if ( removed )
			{
				elevation::forgetRetired();
			}
			if ( removed && std::filesystem::exists( elevation::copy().parent_path(), ec ) )
			{
				if ( !elevation::administrator() )
				{
					return 4;
				}
				quit();
				removed = elevation::removeCopy();
			}
			if ( !removed )
			{
				std::println( stderr, "{}", removed.error().message );
				return 1;
			}
			return 0;
		}
		if ( request == "on" )
		{
			if ( !account.empty() && account != elevation::userSid() )
			{
				std::println( stderr, "administrator rights were given to another account ({}), not to {}", elevation::userSid(), account );
				return 3;
			}
			if ( !elevation::administrator() )
			{
				std::println( stderr, "setting it up takes administrator rights: run this as administrator" );
				return 1;
			}
			quit();
			if ( const auto installed = elevation::install(); !installed )
			{
				std::println( stderr, "{}", installed.error().message );
				return 1;
			}
			return 0;
		}
		usage();
		return 2;
	}

	// Run as administrator is set up and this daemon runs without those rights (started at login, by the settings
	// application or a --replace): it starts the scheduled task and makes way for the daemon that starts.
	// True once that one runs; otherwise `problem` says why it did not, and this daemon runs as it is.
	bool handOver( lg::process::InstanceLock& lock, lg::text::Both& problem )
	{
		// The daemon the task starts takes the lock.
		lock               = lg::process::InstanceLock();
		const auto started = lg::daemon::elevation::start();
		// Quick as a rule; at login the Task Scheduler can take its time.
		if ( started && waitUntil( [] { return socketAnswers(); }, std::chrono::seconds( 20 ) ) )
		{
			// That one starts no program (process::guard()), so the look for a newer version is this one's.
			if ( const auto settings = lg::process::sibling( "lexiglance" ); !settings.empty() )
			{
				( void )lg::process::startDetached( settings, std::array<std::string, 1>{ "--background-update" } );
			}
			return true;
		}
		problem = started ? lg::text::both( "the scheduled task did not start it within 20 seconds" ) : started.error().message;
		lock    = lg::process::InstanceLock( lg::paths::runtimeDir() / "daemon.lock" );
		// Taken meanwhile: the daemon the task started is still getting ready.
		return !lock.held();
	}
#endif

	int run( std::span<char*> argv )
	{
#ifdef _WIN32
		namespace elevation = lg::daemon::elevation;
		// The copy Run as administrator's task starts (Elevation.h): with administrator rights, only to start itself
		// again without them. Before anything else, as its environment is still one other programs can change.
		std::error_code same_error;
		const bool      approved = std::filesystem::equivalent( elevation::copy(), lg::process::executable(), same_error );
		const bool      elevated = lg::process::elevated( static_cast<int>( GetCurrentProcessId() ) );
		// The user's own program, which the copy was made of.
		std::string program;
		if ( approved )
		{
			lg::process::guard();
			if ( argv.size() != 3 || std::string_view( argv[1] ) != "--from-task" || !elevated )
			{
				return 2;
			}
			program = argv[2];
			if ( elevation::administrator() )
			{
				return elevation::startLowered( std::array<std::string, 2>{ "--from-task", program } ) ? 0 : 1;
			}
			argv = argv.first( 1 );
		}
		attachConsole();
		// lexiglanced --run-as-administrator on|off|status [<account>] does only that.
		if ( argv.size() >= 3 && std::string_view( argv[1] ) == "--run-as-administrator" )
		{
			return runAsAdministrator( argv[2], argv.size() >= 4 ? std::string_view( argv[3] ) : std::string_view() );
		}
#endif
		if ( argv.size() == 3 && std::string_view( argv[1] ) == "--interface-language" )
		{
			return setInterfaceLanguage( argv[2] );
		}
		bool verbose = false;
		bool replace = false;
		for ( const std::string_view arg : argv.subspan( 1 ) )
		{
			if ( arg == "--verbose" || arg == "-v" )
			{
				verbose = true;
			}
			else if ( arg == "--replace" )
			{
				replace = true;
			}
			else if ( arg == "--version" )
			{
				std::println( "{}", lg::version );
				return 0;
			}
#ifdef _WIN32
			else if ( arg == "--from-task" )
			{
				// The task of a version before 1.7.0, which started this program itself.
			}
#endif
			else
			{
				usage();
				return arg == "--help" || arg == "-h" ? 0 : 2;
			}
		}
#ifdef _WIN32
		// Every program of the user can change this one, or steer it: it does not keep administrator rights that they
		// lack.
		if ( elevation::raised() )
		{
			std::vector<std::string> arguments;
			if ( replace )
			{
				arguments.emplace_back( "--replace" );
			}
			if ( verbose )
			{
				arguments.emplace_back( "--verbose" );
			}
			if ( !elevation::startUnelevated( lg::process::executable(), arguments ) )
			{
				std::println( stderr, "Lexiglance can't give up the administrator rights it was started with: start it without them" );
				return 1;
			}
			return 0;
		}
#endif

		// Tesseract parallelises with OpenMP; one thread keeps OCR from competing with games.
#ifdef _WIN32
		if ( std::getenv( "OMP_THREAD_LIMIT" ) == nullptr )
		{
			( void )_putenv_s( "OMP_THREAD_LIMIT", "1" );
		}
#else
		( void )::setenv( "OMP_THREAD_LIMIT", "1", 0 );
#endif

		auto           config = lg::config::Config::load( lg::paths::configFile() );
		lg::text::Both config_problem;
		if ( !config )
		{
			config_problem = config.error().message;
			config         = lg::config::Config{};
		}
		lg::text::use( config->interface_language );
		lg::thread::setName( "daemon" );
		lg::log::setLevel( verbose ? lg::log::Level::Debug : lg::log::parseLevel( config->log_level ).value_or( lg::log::Level::Info ) );
		const auto log_file = lg::paths::stateDir() / "daemon.log";
		lg::paths::keepPrivate();

		// One daemon per user, decided before anything touches the desktop.
#ifdef _WIN32
		( void )lg::paths::ensureDirectory( lg::paths::runtimeDir(), true );
#else
		if ( auto runtime = lg::paths::ensureDirectory( lg::paths::runtimeDir(), true ); !runtime )
		{
			lg::log::error( "{}", runtime.error().message );
			return 1;
		}
#endif
		lg::process::InstanceLock lock( lg::paths::runtimeDir() / "daemon.lock" );
		if ( replace )
		{
			if ( !replaceRunning( lock ) )
			{
				lg::log::error( "the running daemon (pid {}) could not be stopped", lock.holder() );
				return 1;
			}
		}
		else if ( !lock.held() )
		{
			lg::log::error( "Lexiglance is already running (pid {}); `lexiglanced --replace` restarts it", lock.holder() );
			return 1;
		}
#ifdef _WIN32
		// Run as administrator, set up (Elevation.h): a daemon without those rights makes way for the approved copy,
		// which does not know of a home other than the user's.
		lg::text::Both elevation_problem;
		bool           run_as_administrator = approved;
		if ( const auto task = elevation::taskProgram(); !approved && std::getenv( "LEXIGLANCE_HOME" ) == nullptr && task && ( !task->empty() || elevation::retired() ) )
		{
			run_as_administrator = task->empty() || *task == elevation::copy();
			if ( !run_as_administrator )
			{
				// A version before 1.7.0 set it up, to start a program that others can change with administrator rights.
				const auto removed   = elevation::remove();
				run_as_administrator = !removed;
				elevation_problem    = removed ? lg::text::both( "Run as administrator was turned off: from this version on it runs a protected copy of Lexiglance, which Windows asks about once. Click Run as administrator to turn it on again." )
				                               : lg::text::both( "Run as administrator was set up by an older version in a way that isn't safe, and couldn't be turned off ({}). Turn it off in Overview → Startup.", removed.error().message );
			}
			else if ( !elevated && ( task->empty() || !elevation::copyIsCurrent() ) )
			{
				if ( const auto done = elevation::retire(); !done )
				{
					lg::log::warn( "{}", done.error().message );
				}
				elevation_problem = lg::text::both( "Lexiglance was updated, so it doesn't run as administrator until Windows is asked about the new version. Click Run as administrator." );
			}
			else if ( !elevated )
			{
				elevation::forgetRetired();
				lg::text::Both problem;
				if ( handOver( lock, problem ) )
				{
					return 0;
				}
				elevation_problem = lg::text::both( "Run as administrator is on, but Lexiglance couldn't start as administrator ({}), so the trigger does nothing over programs that run as administrator. Click Run as administrator to set it up again.", problem );
			}
		}
#endif
		// Only the daemon that runs writes the log (and rotates it when it has grown too large).
		lg::log::setFile( log_file );
		lg::log::info( "---- lexiglanced {} ({} build{}) ----", lg::version, lg::channel, lg::commit.empty() ? std::string() : std::format( " {}", lg::commit ) );
		lg::log::info( "program {}, settings {}, dictionaries {}", lg::process::executable().string(), lg::paths::configFile().string(), lg::paths::dictionariesDir().string() );
		std::filesystem::path broken_config;
		if ( !config_problem.empty() )
		{
			lg::log::error( "{} (using defaults)", config_problem );
			// Kept aside: the first settings save would replace it with the defaults.
			broken_config = lg::paths::configFile();
			broken_config += ".broken";
			std::error_code moved;
			std::filesystem::rename( lg::paths::configFile(), broken_config, moved );
			if ( moved )
			{
				lg::log::error( "cannot move {} aside: {}", lg::paths::configFile().string(), moved.message() );
				broken_config.clear();
			}
		}
#ifdef _WIN32
		if ( elevated )
		{
			lg::log::info( "running as administrator{}", approved ? std::format( " (the copy of {} that Windows was asked about)", program ) : std::string() );
		}
		if ( !elevation_problem.empty() )
		{
			lg::log::warn( "{}", elevation_problem );
		}
#endif

#ifndef _WIN32
		// Signals are received by one dedicated thread instead of interrupting arbitrary ones.
		sigset_t signals{};
		sigemptyset( &signals );
		sigaddset( &signals, SIGINT );
		sigaddset( &signals, SIGTERM );
		sigaddset( &signals, SIGHUP );
		pthread_sigmask( SIG_BLOCK, &signals, nullptr );
		( void )std::signal( SIGPIPE, SIG_IGN );
#endif

		auto           backend = lg::platform::createBackend();
		lg::text::Both backend_problem;
		if ( !backend )
		{
			backend_problem = backend.error().message;
			lg::log::warn( "{}", backend_problem );
		}

		lg::daemon::Daemon daemon( backend ? std::move( *backend ) : nullptr, std::move( *config ) );
		if ( !config_problem.empty() )
		{
			auto problem = lg::text::both( "Lexiglance couldn't read the settings file ({}), so it's using the defaults.", config_problem );
			problem.add(
					broken_config.empty() ? lg::text::both( "Fix or delete the file, then restart Lexiglance." )
					                      : lg::text::both( "The file was moved to {}. To restore the settings, fix it, rename it back to config.json and restart Lexiglance.", broken_config.string() )
			);
			daemon.noteStartupProblem( std::move( problem ) );
		}
#ifdef _WIN32
		daemon.setAdministrator( elevated, run_as_administrator, program );
		if ( !elevation_problem.empty() )
		{
			daemon.noteStartupProblem( elevation_problem, "run-as-administrator" );
		}
#endif
		if ( !backend_problem.empty() )
		{
			daemon.noteStartupProblem( lg::text::both( "Lexiglance couldn't connect to the desktop: {}.", backend_problem ) );
		}

#ifdef _WIN32
		running.store( &daemon );
		SetConsoleCtrlHandler( &onConsoleEvent, TRUE );
		const int code = daemon.run();
		running.store( nullptr );

		// Tearing down is bounded: a thread stuck in a call to a hung application must not keep a dead daemon (and its
		// lock) around.
		std::thread( [] {
			std::this_thread::sleep_for( shutdown_limit );
			lg::log::warn( "shutting down took too long; exiting" );
			std::_Exit( 0 );
		} ).detach();
		return code;
#else
		const std::jthread signal_thread( [&daemon, signals]( const std::stop_token& stop ) {
			const timespec interval{ .tv_sec = 0, .tv_nsec = 200'000'000 };
			while ( !stop.stop_requested() )
			{
				if ( takeSignal( signals, interval ) )
				{
					daemon.requestQuit();
					return;
				}
			}
		} );

		const int code = daemon.run();

		// Tearing down is bounded: a thread stuck in a call to a hung application must not keep a dead daemon (and its
		// lock) around, and another termination signal meanwhile ends the process at once.
		std::thread( [signals] {
			const auto until = std::chrono::steady_clock::now() + shutdown_limit;
			while ( std::chrono::steady_clock::now() < until )
			{
				const timespec interval{ .tv_sec = 0, .tv_nsec = 100'000'000 };
				if ( takeSignal( signals, interval ) )
				{
					std::_Exit( 0 );
				}
			}
			lg::log::warn( "shutting down took too long; exiting" );
			std::_Exit( 0 );
		} ).detach();
		return code;
#endif
	}

} // namespace

int main( int argc, char** argv )
{
	lexiglance::process::forgetForeignAppImage();
	try
	{
		return run( std::span<char*>( argv, static_cast<std::size_t>( argc ) ) );
	}
	catch ( const std::exception& e )
	{
		( void )std::fputs( "fatal: ", stderr );
		( void )std::fputs( e.what(), stderr );
		( void )std::fputs( "\n", stderr );
	}
	catch ( ... )
	{
		( void )std::fputs( "fatal: unknown error\n", stderr );
	}
	return 1;
}
