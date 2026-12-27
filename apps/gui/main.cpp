#include "DesktopEntry.h"
#include "InterfaceLanguage.h"
#include "MainWindow.h"
#include "Motion.h"
#include "UpdateGroup.h"

#include <lexiglance/config/Config.h>
#include <lexiglance/core/Log.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Process.h>
#include <lexiglance/core/Thread.h>
#include <lexiglance/core/Version.h>
#include <lexiglance/ipc/Socket.h>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSysInfo>
#include <QThread>
#include <QTimer>

#include <cstdio>
#include <exception>
#include <filesystem>
#include <functional>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#include <windows.h>
#else
	#include <sys/stat.h>
	#include <unistd.h>
#endif

namespace
{

#ifndef _WIN32
	// ponytail: windows of 1.3.6 and older listen in /tmp, where anyone can take the name; drop once they are gone.
	bool reachLegacy( QLocalSocket& socket )
	{
		const QString legacy = QDir::tempPath() + QStringLiteral( "/lexiglance-gui-%1" ).arg( ::getuid() );
		struct stat   info{};
		if ( ::lstat( QFile::encodeName( legacy ).constData(), &info ) != 0 || !S_ISSOCK( info.st_mode ) || info.st_uid != ::getuid() )
		{
			return false;
		}
		socket.abort();
		socket.connectToServer( legacy );
		if ( socket.waitForConnected( 250 ) && lexiglance::ipc::peerIsThisUser( static_cast<int>( socket.socketDescriptor() ) ) )
		{
			return true;
		}
		socket.abort();
		return false;
	}
#endif

	// Qt's own warnings go into the log too, so a window that misbehaves leaves a trace behind.
	void logQtMessage( QtMsgType type, const QMessageLogContext& context, const QString& message )
	{
		const std::string text = context.category != nullptr && std::string_view( context.category ) != "default" ? std::format( "qt {}: {}", context.category, message.toStdString() ) : std::format( "qt: {}", message.toStdString() );
		switch ( type )
		{
			case QtDebugMsg:
				lexiglance::log::debug( "{}", text );
				return;
			case QtInfoMsg:
				lexiglance::log::info( "{}", text );
				return;
			case QtWarningMsg:
				lexiglance::log::warn( "{}", text );
				return;
			case QtCriticalMsg:
			case QtFatalMsg:
				lexiglance::log::error( "{}", text );
				return;
		}
	}

	// This window keeps a log of its own beside the daemon's: what it did, what it downloaded and what went wrong, so a
	// problem here can be looked into afterwards as well.
	void startLogging( const QStringList& arguments )
	{
		namespace lg = lexiglance;
		lg::thread::setName( "settings" );
		lg::log::setLevel( arguments.contains( QStringLiteral( "--verbose" ) ) || arguments.contains( QStringLiteral( "-v" ) ) ? lg::log::Level::Debug : lg::log::Level::Info );
		lg::paths::keepPrivate();
		// Earlier builds called it settings.log; keep writing into the same file under the new name.
		const auto      log_file = lg::paths::stateDir() / "application.log";
		const auto      legacy   = lg::paths::stateDir() / "settings.log";
		std::error_code ec;
		if ( !std::filesystem::exists( log_file, ec ) && std::filesystem::exists( legacy, ec ) )
		{
			std::filesystem::rename( legacy, log_file, ec );
		}
		lg::log::setFile( log_file );
		lg::log::info( "---- lexiglance {} ({} build{}) ----", lg::version, lg::channel, lg::commit.empty() ? std::string() : std::format( " {}", lg::commit ) );
		lg::log::info(
				"program {}, {} ({}), Qt {}",
				lg::process::executable().string(),
				QSysInfo::prettyProductName().toStdString(),
				QSysInfo::currentCpuArchitecture().toStdString(),
				qVersion()
		);
		qInstallMessageHandler( &logQtMessage );
	}

	// lexiglance --daemon [arguments]: the daemon beside this program, in its place. An AppImage starts this program, so
	// that is how its login autostart starts the daemon; replacing the process keeps the AppImage mounted for it.
	int runDaemon( int argc, char** argv, int from )
	{
		namespace lg       = lexiglance;
		const auto program = lg::process::sibling( "lexiglanced" );
		if ( program.empty() )
		{
			std::println( stderr, "error: lexiglanced isn't next to {}", lg::process::executable().string() );
			return 1;
		}
		std::vector<std::string> arguments( argv + from, argv + argc );
#ifdef _WIN32
		return lg::process::startDetached( program, arguments ) ? 0 : 1;
#else
		const std::string  path = program.string();
		std::vector<char*> list{ const_cast<char*>( path.c_str() ) };
		for ( std::string& argument : arguments )
		{
			list.push_back( argument.data() );
		}
		list.push_back( nullptr );
		::execv( path.c_str(), list.data() );
		std::println( stderr, "error: couldn't start {}", path );
		return 1;
#endif
	}

	// Another start of Lexiglance reaching this window: it is told which copy this is, and may then ask it to come to the
	// front on a page, to search, or to make way for its own window.
	void serveRequests( QLocalServer& server, const std::unique_ptr<lexiglance::gui::MainWindow>& window )
	{
		while ( QLocalSocket* connection = server.nextPendingConnection() )
		{
			connection->write( QStringLiteral( "copy %1\n" ).arg( lexiglance::gui::desktop::thisCopy() ).toUtf8() );
			QObject::connect( connection, &QLocalSocket::disconnected, connection, &QObject::deleteLater );
			// A copy that only looks whether this window is open (--background-update, or --updated waiting for this one
			// to end) sends nothing: that is not a request to come to the front.
			const auto answer = [connection, &window] {
				if ( !connection->canReadLine() )
				{
					return;
				}
				const QString requested = QString::fromUtf8( connection->readLine() ).trimmed();
				connection->disconnectFromServer();
				if ( requested == QStringLiteral( "quit" ) )
				{
					lexiglance::log::info( "another copy's settings window takes the place of this one" );
					QApplication::quit();
				}
				else if ( requested.startsWith( QStringLiteral( "find " ) ) )
				{
					window->search( requested.mid( 5 ) );
				}
				else if ( requested.startsWith( QStringLiteral( "show" ) ) )
				{
					window->showPage( requested.mid( 5 ).trimmed() );
				}
			};
			QObject::connect( connection, &QLocalSocket::readyRead, connection, answer );
			answer();
		}
	}

	// Whether the settings window listening on `instance` answered.
	bool reachWindow( QLocalSocket& socket, const QString& instance )
	{
		socket.connectToServer( instance );
		if ( !socket.waitForConnected( 250 ) )
		{
			return false;
		}
		// On Windows another account can take the name first: its window is not asked for anything.
		if ( !lexiglance::ipc::peerIsThisUser( static_cast<int>( socket.socketDescriptor() ) ) )
		{
			lexiglance::log::warn( "{} is not served by this user's settings window", instance.toStdString() );
			socket.abort();
			return false;
		}
		return true;
	}

	int run( int argc, char** argv )
	{
		for ( int i = 1; i < argc; ++i )
		{
			if ( std::string_view( argv[i] ) == "--daemon" )
			{
				return runDaemon( argc, argv, i + 1 );
			}
		}
#ifdef _WIN32
		// A windowed program has no console; messages (--menu-entry) go to the terminal it was started from, if any.
		if ( AttachConsole( ATTACH_PARENT_PROCESS ) != FALSE )
		{
			FILE* stream = nullptr;
			( void )freopen_s( &stream, "CONOUT$", "w", stdout );
			( void )freopen_s( &stream, "CONOUT$", "w", stderr );
		}
#endif
		// lexiglance --claim-entries: the autostart and the menu entry start this copy from now on, as for the build
		// .github/scripts/dev-install puts in place (see DesktopEntry.h). Needs no display.
		for ( int i = 1; i < argc; ++i )
		{
			if ( std::string_view( argv[i] ) == "--claim-entries" )
			{
				const QCoreApplication app( argc, argv );
				startLogging( QCoreApplication::arguments() );
				lexiglance::gui::desktop::claim();
#ifdef Q_OS_MACOS
				// The LaunchAgent starts the settings application, which starts the daemon; an app has no menu entry.
				if ( lexiglance::gui::desktop::autostartEnabled() )
				{
					std::println( "The autostart starts {} in the menu bar", QFileInfo( QCoreApplication::applicationFilePath() ).canonicalFilePath().toStdString() );
				}
				else
				{
					std::println( "The autostart is off" );
				}
#else
				std::println( "The autostart and the menu entry now start {}", lexiglance::gui::desktop::thisCopy().toStdString() );
#endif
				return 0;
			}
		}
		// Qt reports two harmless things on every start: a second portal registration, and an AT-SPI method it does not
		// implement that accessibility clients (such as the daemon) ask for.
		if ( qEnvironmentVariableIsEmpty( "QT_LOGGING_RULES" ) )
		{
			QLoggingCategory::setFilterRules( QStringLiteral( "qt.qpa.services.warning=false\nqt.accessibility.atspi.warning=false" ) );
		}
		const QApplication app( argc, argv );
		QApplication::setApplicationName( QStringLiteral( "Lexiglance" ) );
		QApplication::setApplicationVersion( lexiglance::gui::qs( lexiglance::version ) );
		QApplication::setDesktopFileName( QStringLiteral( "io.github.mattfor.lexiglance" ) );
		QApplication::setStyle( QStringLiteral( "Fusion" ) );
		QApplication::setQuitOnLastWindowClosed( false );

		const QStringList arguments = QApplication::arguments();
		startLogging( arguments );
		lexiglance::gui::useInterfaceLanguage( lexiglance::config::Config::load( lexiglance::paths::configFile() ).value_or( lexiglance::config::Config{} ).interface_language );
		// In the Dock only once the window shows (macOS): never when started in the menu bar or to update in the background.
		lexiglance::gui::showInDock( false );

		// For documentation and checks: draws a page of the window into an image and exits (works offscreen, with
		// QT_QPA_PLATFORM=offscreen). --screenshot <page> <file.png> [milliseconds to wait for the daemon's data]
		if ( const auto shot = arguments.indexOf( QStringLiteral( "--screenshot" ) ); shot >= 0 && shot + 2 < arguments.size() )
		{
			lexiglance::gui::motion::setEnabled( false );
			lexiglance::gui::MainWindow window;
			window.resize( 1080, 780 );
			window.showPage( arguments[shot + 1] );
			// --search <text> along with it: the page is drawn with that looked up, as the documentation shows it.
			if ( const auto asked = arguments.indexOf( QStringLiteral( "--search" ) ); asked >= 0 && asked + 1 < arguments.size() )
			{
				window.search( arguments[asked + 1] );
			}
			const int wait = shot + 3 < arguments.size() ? arguments[shot + 3].toInt() : 3500;
			QTimer::singleShot( std::max( 100, wait ), &window, [&window, file = arguments[shot + 2]] {
				window.grab().save( file );
				QApplication::quit();
			} );
			return QApplication::exec();
		}

		// lexiglance --menu-entry on|off: adds this program to the applications menu or takes it out (for scripts).
		if ( const auto menu = arguments.indexOf( QStringLiteral( "--menu-entry" ) ); menu >= 0 && menu + 1 < arguments.size() )
		{
			QString    error;
			const bool shown = arguments[menu + 1] != QStringLiteral( "off" );
			if ( !lexiglance::gui::desktop::setMenuEntry( shown, &error ) )
			{
				std::println( stderr, "error: {}", error.toStdString() );
				return 1;
			}
			std::println( "Lexiglance is {} the applications menu", shown ? "in" : "no longer in" );
			return 0;
		}

		const auto page_flag = arguments.indexOf( QStringLiteral( "--page" ) );
		QString    page      = page_flag >= 0 && page_flag + 1 < arguments.size() ? arguments[page_flag + 1] : QString();
		// lexiglance --developer: developer mode on, its page in front.
		if ( arguments.contains( QStringLiteral( "--developer" ) ) )
		{
			page = QStringLiteral( "developer" );
		}
		const auto    search_flag = arguments.indexOf( QStringLiteral( "--search" ) );
		const QString query       = search_flag >= 0 && search_flag + 1 < arguments.size() ? arguments[search_flag + 1] : QString();

		// A second launch brings the running window to the front instead. One started by an update (--updated) waits
		// for the version it replaces to end, and so does a release copy started while another copy's window is open
		// (a build tree's, another AppImage's): it asks that one to make way, as starting it makes it the copy that runs
		// (DesktopEntry.h). A window says which copy it is as soon as it is reached, then reads one request.
#ifdef _WIN32
		// The daemon pipe's name after "lexiglance-": the user, and the home when it has one of its own.
		const QString instance    = QStringLiteral( "lexiglance-gui-%1" ).arg( lexiglance::gui::qs( lexiglance::paths::usualEndpoint() ).section( QLatin1Char( '-' ), 1 ) );
		const bool    private_dir = true;
#else
		// Beside the daemon's socket: a bare name would be in the shared /tmp, where another user can take it first.
		const auto    folder      = std::filesystem::path( lexiglance::paths::ipcEndpoint() ).parent_path();
		const auto    owned       = lexiglance::paths::ensureDirectory( folder, true );
		const bool    private_dir = owned.has_value();
		const QString instance    = lexiglance::gui::qs( ( folder / "gui.sock" ).string() );
		if ( !owned )
		{
			lexiglance::log::warn( "settings window: no single-instance socket: {}", owned.error().message );
		}
#endif
		// Never connects into a folder that is not this user's.
		const auto reach = [&]( QLocalSocket& socket ) {
			if ( private_dir && reachWindow( socket, instance ) )
			{
				return true;
			}
#ifdef _WIN32
			return false;
#else
			return reachLegacy( socket );
#endif
		};

		// lexiglance --background-update: started by the daemon now and then, so a copy updates itself even when this
		// window is never opened. It shows nothing, and leaves updating to a window that is open (which updates on its
		// own); it does not count as one either, so opening the window meanwhile opens it as usual.
		if ( arguments.contains( QStringLiteral( "--background-update" ) ) )
		{
			QLocalSocket existing;
			if ( reach( existing ) )
			{
				lexiglance::log::info( "update: the settings window is open and updates by itself" );
				return 0;
			}
			const lexiglance::gui::UpdateGroup updater( nullptr, true );
			return QApplication::exec();
		}
		const bool updated    = arguments.contains( QStringLiteral( "--updated" ) );
		const bool replaces   = !lexiglance::gui::desktop::inBuildTree() && qEnvironmentVariableIsEmpty( "LEXIGLANCE_HOME" ) && QGuiApplication::platformName() != QStringLiteral( "offscreen" );
		bool       making_way = false;
		for ( int waited = 0;; ++waited )
		{
			QLocalSocket existing;
			if ( !reach( existing ) )
			{
				break;
			}
			// Windows before 1.3.4 say nothing, and give up on a request that takes 200 ms to come.
			if ( replaces && !making_way && existing.waitForReadyRead( 150 ) && existing.canReadLine() )
			{
				const QString theirs = QString::fromUtf8( existing.readLine() ).trimmed();
				if ( theirs.startsWith( QStringLiteral( "copy " ) ) && !lexiglance::gui::desktop::sameCopy( theirs.mid( 5 ), lexiglance::gui::desktop::thisCopy() ) )
				{
					lexiglance::log::info( "the settings window open is another copy's ({}): asked it to make way for this one", theirs.mid( 5 ).toStdString() );
					existing.write( "quit\n" );
					existing.waitForBytesWritten( 250 );
					making_way = true;
				}
			}
			if ( !( updated || making_way ) || waited >= 40 )
			{
				const QString request = query.isEmpty() ? QStringLiteral( "show %1\n" ).arg( page ) : QStringLiteral( "find %1\n" ).arg( query );
				lexiglance::log::info( "another settings window is open: asked it to come forward" );
#ifdef _WIN32
				// This start is what the user just did: the window asked to come forward may, rather than flash in the
				// taskbar.
				AllowSetForegroundWindow( ASFW_ANY );
#endif
				existing.write( request.toUtf8() );
				existing.waitForBytesWritten( 250 );
				return 0;
			}
			existing.disconnectFromServer();
			QThread::msleep( 250 );
		}
		QLocalServer server;
		if ( private_dir )
		{
			QLocalServer::removeServer( instance );
#ifdef _WIN32
			// A pipe's default security lets every account read it.
			server.setSocketOptions( QLocalServer::UserAccessOption );
#endif
			if ( !server.listen( instance ) )
			{
				lexiglance::log::warn( "settings window: cannot listen on {}: {}", instance.toStdString(), server.errorString().toStdString() );
			}
		}

		// The autostart and the menu entry (DesktopEntry.h); not for the offscreen runs of checks and tests. Before the
		// window, whose Startup options show them.
		const bool installed = QGuiApplication::platformName() != QStringLiteral( "offscreen" ) && lexiglance::gui::desktop::maintain();
		auto       window    = std::make_unique<lexiglance::gui::MainWindow>();
		if ( installed )
		{
			window->replaceOtherDaemon();
		}
		const std::function<void()> renew = [&window, &renew] {
			auto next = window->renewed();
			next->onOtherLanguage( renew );
			// The old one is still in the handler that called this.
			window.release()->deleteLater();
			window = std::move( next );
		};
		window->onOtherLanguage( renew );
		QObject::connect( &server, &QLocalServer::newConnection, &server, [&server, &window] { serveRequests( server, window ); } );

		if ( !arguments.contains( QStringLiteral( "--tray" ) ) )
		{
			if ( query.isEmpty() )
			{
				window->showPage( page );
			}
			else
			{
				window->search( query );
			}
			window->welcome();
		}
		return QApplication::exec();
	}

} // namespace

int main( int argc, char** argv )
{
	lexiglance::process::forgetForeignAppImage();
	try
	{
		return run( argc, argv );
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
