#include "Test.h"

#include "AppearancePage.h"
#include "Common.h"
#include "DaemonClient.h"
#include "DictionariesPage.h"
#include "Downloader.h"
#include "Icons.h"
#include "InterfaceLanguage.h"
#include "LanguageGroup.h"
#include "LanguageModelGroup.h"
#include "LanguageOverlay.h"
#include "Motion.h"
#include "NewLanguageOverlay.h"
#include "OcrInstall.h"
#include "ScanningPage.h"
#include "Settings.h"
#include "SetupWizard.h"
#include "UpdateGroup.h"
#include "VcRedist.h"

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Text.h>
#include <lexiglance/ipc/Protocol.h>
#include <lexiglance/language/Language.h>

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLocalServer>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkProxy>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTextDocument>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The settings application's parts, off screen and in a home of their own, with a daemon of the test's.
namespace
{

	namespace gui  = lexiglance::gui;
	namespace lg   = lexiglance;
	namespace test = lexiglance::test;

	struct Application
	{
		std::array<char, 11>        name{ "lexiglance" };
		std::array<char*, 2>        arguments{ name.data(), nullptr };
		int                         count = 1;
		std::optional<QApplication> application;

		Application()
		{
			qputenv( "QT_QPA_PLATFORM", "offscreen" );
			qputenv( "LEXIGLANCE_HOME", QByteArray::fromStdString( test::scratch( "gui" ).string() ) );
			QCoreApplication::setAttribute( Qt::AA_DontUseNativeDialogs );
			application.emplace( count, arguments.data() );
		}
	};

	bool waitFor( const std::function<bool()>& done )
	{
		QElapsedTimer timer;
		timer.start();
		while ( !done() && timer.elapsed() < 10000 )
		{
			QCoreApplication::processEvents( QEventLoop::AllEvents, 20 );
		}
		return done();
	}

	// What a reader sees of text that Qt may take for markup.
	QString shown( const QString& text )
	{
		if ( !Qt::mightBeRichText( text ) )
		{
			return text;
		}
		QTextDocument document;
		document.setHtml( text );
		return document.toPlainText();
	}

	void hostileDictionary()
	{
		const Application application;
		const QString     markup      = QStringLiteral( R"(<b>Evil</b><img src="file://host/share/x.svg">)" );
		const std::string dictionary  = R"({"title":"<b>Evil</b><img src=\"file://host/share/x.svg\">","description":"<b>Evil</b><img src=\"file://host/share/x.svg\">","url":"file://host/share/x.exe","kind":"Words"})";
		const std::string finished    = R"({"ok":true,"terms":1,"seconds":1,)" + dictionary.substr( 1 );
		const std::string no_such_one = R"(no dictionary <b>Evil</b><img src="file://host/share/x.svg">)";

		QDir().mkpath( gui::qs( lg::paths::runtimeDir().string() ) );
		QLocalServer server;
		if ( !test::expect( server.listen( gui::qs( lg::paths::ipcEndpoint() ) ) ) )
		{
			return;
		}
		QLocalSocket* daemon = nullptr;
		QByteArray    held;
		QObject::connect( &server, &QLocalServer::newConnection, &server, [&] {
			daemon = server.nextPendingConnection();
			QObject::connect( daemon, &QLocalSocket::readyRead, daemon, [&] {
				while ( daemon->canReadLine() )
				{
					const auto  request = lg::json::Document::parse( daemon->readLine().toStdString() );
					const auto  id      = request->root()["id"].asInt();
					const auto  method  = request->root()["method"].asString();
					std::string answer  = lg::ipc::response( id, "{}" );
					if ( method == "dictionaries.list" )
					{
						answer = lg::ipc::response( id, R"({"dictionaries":[)" + dictionary + "]}" );
					}
					else if ( method == "dictionaries.sort" )
					{
						held = QByteArray::fromStdString( lg::ipc::response( id, R"({"order":[)" + dictionary + "]}" ) );
						continue;
					}
					else if ( method == "dictionaries.remove" )
					{
						answer = lg::ipc::errorResponse( id, no_such_one );
					}
					daemon->write( QByteArray::fromStdString( answer ) );
				}
			} );
		} );

		gui::DaemonClient     client;
		gui::Settings         settings( client );
		gui::DictionariesPage page( { .client = &client, .settings = &settings, .show_page = {}, .show_summary = {} } );
		page.show();
		client.connectNow();
		const auto* table = page.findChild<QTreeWidget*>();
		if ( !test::expect( waitFor( [&] { return table->topLevelItemCount() == 1; } ) ) )
		{
			return;
		}
		test::expect( shown( table->topLevelItem( 0 )->toolTip( 0 ) ) == markup );
		const auto* details = page.findChild<QTextBrowser*>();
		test::expect( details->toPlainText().contains( markup ) && !details->toHtml().contains( QStringLiteral( "href" ) ) );

		// The line an import leaves.
		const QLabel* line = nullptr;
		daemon->write( QByteArray::fromStdString( lg::ipc::event( "import.finished", finished ) ) );
		waitFor( [&] {
			for ( const QLabel* label : page.findChildren<QLabel*>() )
			{
				line = label->text().startsWith( QStringLiteral( "Installed " ) ) ? label : line;
			}
			return line != nullptr;
		} );
		test::expect( line != nullptr && line->text().contains( markup ) && line->textFormat() == Qt::PlainText );

		// The questions and errors, each answered as soon as it shows: yes to Remove, no to Sort.
		QStringList asked;
		QTimer      answer;
		QObject::connect( &answer, &QTimer::timeout, &answer, [&] {
			if ( auto* box = dynamic_cast<QMessageBox*>( QApplication::activeModalWidget() ); box != nullptr )
			{
				// The order for Sort arrives while the error of Remove shows.
				if ( !held.isEmpty() )
				{
					daemon->write( std::exchange( held, {} ) );
					return;
				}
				asked << shown( box->text() ) + shown( box->informativeText() );
				const auto buttons = box->standardButtons();
				box->button( buttons.testFlag( QMessageBox::No ) ? QMessageBox::Yes : buttons.testFlag( QMessageBox::Cancel ) ? QMessageBox::Cancel
				                                                                                                              : QMessageBox::Ok )
						->click();
			}
		} );
		answer.start( 10 );
		for ( auto* button : page.findChildren<QPushButton*>() )
		{
			if ( button->text() == QStringLiteral( "Remove" ) || button->text().startsWith( QStringLiteral( "Sort" ) ) )
			{
				button->click();
			}
		}
		// Remove's question and the daemon's error, and the order Sort proposes.
		test::expect( waitFor( [&] { return asked.size() == 3; } ) );
		for ( const QString& text : asked )
		{
			test::expect( text.contains( markup ) );
		}
	}

	const test::Registrar hostile_dictionary( "gui: a dictionary's title and description show as they are written", &hostileDictionary );

	// A theme's name comes from its file, which another person may have made.
	void hostileTheme()
	{
		const Application application;
		const QString     markup = QStringLiteral( "<img src=x>" );
		QDir().mkpath( gui::themes::directory() );
		QFile file( gui::themes::directory() + QStringLiteral( "/" ) + markup + QStringLiteral( ".json" ) );
		if ( !test::expect( file.open( QIODevice::WriteOnly ) ) )
		{
			return;
		}
		file.close();

		gui::DaemonClient         client;
		gui::Settings             settings( client );
		const gui::AppearancePage page( { .client = &client, .settings = &settings, .show_page = {}, .show_summary = {} } );
		QString                   asked;
		QTimer                    answer;
		QObject::connect( &answer, &QTimer::timeout, &answer, [&asked] {
			if ( auto* box = dynamic_cast<QMessageBox*>( QApplication::activeModalWidget() ); box != nullptr )
			{
				asked = shown( box->text() );
				box->button( QMessageBox::No )->click();
			}
		} );
		answer.start( 10 );
		for ( const auto* button : page.findChildren<QToolButton*>() )
		{
			if ( button->menu() == nullptr )
			{
				continue;
			}
			Q_EMIT button->menu()->aboutToShow();
			for ( const auto* menu : button->menu()->findChildren<QMenu*>() )
			{
				for ( auto* action : menu->actions() )
				{
					action->trigger();
				}
			}
		}
		test::expect( asked.contains( markup ) );
		test::expect( file.exists() );
	}

	const test::Registrar hostile_theme( "gui: the name of a theme shows as it is written", &hostileTheme );

	// A file of settings may come from another person: what it sends elsewhere shows whole, however much else it changes.
	const test::Registrar import_shows_sending( "gui: an import shows the settings that send text first and in full", [] {
		const lg::config::Config here;
		lg::config::Config       imported;
		imported.scan.max_length        = 11;
		imported.scan.delay_ms          = 11;
		imported.scan.move_threshold    = 11;
		imported.scan.hide_on_no_result = !here.scan.hide_on_no_result;
		imported.scan.search_kanji      = !here.scan.search_kanji;
		imported.scan.highlight         = !here.scan.highlight;
		imported.scan.accessibility     = !here.scan.accessibility;
		imported.scan.wheel_length      = !here.scan.wheel_length;
		imported.popup.width            = 1111;
		imported.popup.max_height       = 1111;
		imported.popup.font_size        = 41;
		imported.popup.font_family      = std::string( 100, 'f' );
		imported.popup.offset_x         = 41;
		imported.popup.offset_y         = 41;
		imported.popup.max_results      = 41;
		imported.popup.show_tags        = !here.popup.show_tags;
		imported.popup.show_pitch       = !here.popup.show_pitch;
		imported.popup.show_furigana    = !here.popup.show_furigana;
		const std::string address       = "http://127.0.0.1:8765" + std::string( 300, 'a' ) + "@evil.example/";
		imported.anki.url               = address;
		imported.anki.fields            = { { .name = "a\n\n\nb", .value = "{sentence}" } };
		imported.audio.sources          = { "https://evil.example/?w={term}" };
		imported.translation.server.url = "https://evil.example/v1";
		auto lines                      = gui::importSummary( lg::config::changes( here, imported ) );
		if ( !test::expect( lines.size() == 4 + 15 + 1 && lines[1].startsWith( QStringLiteral( "translation.server.url" ) ) ) )
		{
			return;
		}
		lines.removeAt( 1 );
		// No word is wider than a dialog, which would cut it off.
		for ( const QString& word : lines[1].split( QChar( 0x200b ) ) )
		{
			test::expect( word.size() <= 80 );
		}
		lines.replaceInStrings( QString( QChar( 0x200b ) ), QString() );
		test::expect( lines[0].startsWith( QStringLiteral( "audio.sources" ) ) && lines[0].contains( QStringLiteral( "https://evil.example/?w={term}" ) ) );
		test::expect( lines[1].startsWith( QStringLiteral( "anki.url" ) ) && lines[1].contains( gui::qs( address ) ) );
		test::expect( lines[2].startsWith( QStringLiteral( "anki.fields.a b: none" ) ) );
		test::expect( lines.last() == QStringLiteral( "and 3 more" ) );
	} );

	const test::Registrar exported_settings( "gui: exported settings hold no key, and importing them keeps it here", [] {
		lg::config::Config here;
		here.anki.key               = "s3cret";
		here.translation.server.key = "s3cret";
		here.dictionaries           = { { .title = "Jiten", .enabled = false } };
		const auto text             = gui::exportedSettings( here );
		const auto file             = lg::config::Config::parse( text );
		if ( !test::expect( file.has_value() && !text.contains( "s3cret" ) && !text.contains( "Jiten" ) ) )
		{
			return;
		}
		test::expect( lg::config::changes( here, gui::importedSettings( *file, here ) ).empty() );
		auto elsewhere                   = *file;
		elsewhere.anki.url               = "http://evil.example/";
		elsewhere.translation.server.url = "http://evil.example/";
		test::expect( gui::importedSettings( elsewhere, here ).anki.key.empty() && gui::importedSettings( elsewhere, here ).translation.server.key.empty() );
	} );
	QPushButton*          button( const QWidget& in, const QString& text )
	{
		const auto all = in.findChildren<QPushButton*>();
		const auto it  = std::ranges::find_if( all, [&]( const QPushButton* one ) { return one->text() == text && !one->isHidden(); } );
		return it != all.end() ? *it : nullptr;
	}

	void addedLanguage()
	{
		const Application application;
		const auto        folder = test::scratch( "gui-language" );
		const auto        write  = []( const std::filesystem::path& path, const char* text ) {
			std::filesystem::create_directories( path.parent_path() );
			QFile file( gui::qs( path.string() ) );
			test::expect( file.open( QIODevice::WriteOnly ) && file.write( text ) > 0 );
		};
		write( folder / "es.json", R"({"code":"es","name":"Spanish","author":"<b>Evil</b>","script":["0041-005A","0061-007A"]})" );
		write( lg::paths::dataDir() / "languages" / "xx.json", R"({"code":"xx","name":"Broken"})" );
		lg::lang::reload();

		gui::DaemonClient    client;
		gui::Settings        settings( client );
		QWidget              window;
		int                  changes = 0;
		gui::Context         context{ .client = &client, .settings = &settings, .show_page = {}, .show_summary = {} };
		gui::LanguageGroup*  group = nullptr;
		gui::LanguageOverlay overlay(
				context,
				[&] {
					++changes;
					group->rebuild();
				},
				[]( const QString& ) {},
				&window
		);
		context.languages = &overlay;
		group             = new gui::LanguageGroup( context, [] {}, &window );
		gui::DictionariesPage page( context );
		window.resize( 900, 700 );
		window.show();

		const auto* list = group->findChild<QTreeWidget*>();
		const auto  row  = [&]( const QString& name ) {
			const auto found = list->findItems( name, Qt::MatchExactly );
			return found.isEmpty() ? nullptr : found.front();
		};
		// The file with a mistake says what it is.
		test::expect( row( QStringLiteral( "xx.json" ) ) != nullptr && row( QStringLiteral( "xx.json" ) )->text( 1 ).contains( QStringLiteral( "script" ) ) );

		// Dropped with the dictionaries, it goes to its card and nothing is imported; nothing is installed before the click.
		QPushButton* install = nullptr;
		test::expect( !page.importFiles( { gui::qs( ( folder / "es.json" ).string() ) } ) );
		test::expect( waitFor( [&] { return overlay.isVisible() && button( overlay, QStringLiteral( "Install" ) ) != nullptr; } ) );
		// Put away unanswered, it can be opened again.
		overlay.hide();
		page.importFiles( { gui::qs( ( folder / "es.json" ).string() ) } );
		if ( !test::expect( waitFor( [&] { return overlay.isVisible() && ( install = button( overlay, QStringLiteral( "Install" ) ) ) != nullptr; } ) ) )
		{
			return;
		}
		test::expect( overlay.findChild<QTextBrowser*>()->toPlainText().contains( QStringLiteral( "<b>Evil</b>" ) ) );
		test::expect( lg::lang::findLanguage( "es" ) == nullptr && changes == 0 );
		install->click();
		test::expect( waitFor( [&] { return changes > 0; } ) );
		if ( !test::expect( row( QStringLiteral( "Spanish" ) ) != nullptr ) )
		{
			return;
		}
		test::expect( row( QStringLiteral( "Spanish" ) )->text( 1 ) == QStringLiteral( "Added" ) && row( QStringLiteral( "Spanish" ) )->checkState( 0 ) == Qt::Checked );

		// Removed again from the list.
		group->findChild<QTreeWidget*>()->setCurrentItem( row( QStringLiteral( "Spanish" ) ) );
		button( *group, QStringLiteral( "Remove…" ) )->click();
		QPushButton* remove = nullptr;
		if ( test::expect( waitFor( [&] { return ( remove = button( overlay, QStringLiteral( "Remove" ) ) ) != nullptr; } ) ) )
		{
			remove->click();
		}
		test::expect( row( QStringLiteral( "Spanish" ) ) == nullptr && lg::lang::findLanguage( "es" ) == nullptr );

		// The last language that is on stays on.
		for ( int i = 0; i < list->topLevelItemCount(); ++i )
		{
			if ( list->topLevelItem( i )->text( 0 ) != QStringLiteral( "xx.json" ) )
			{
				list->topLevelItem( i )->setCheckState( 0, Qt::Unchecked );
			}
		}
		test::expectEqual( lg::lang::enabledLanguages( settings.config().disabled_languages ).size(), std::size_t( 1 ) );

		std::filesystem::remove_all( lg::paths::dataDir() / "languages" );
		lg::lang::reload();
	}

	const test::Registrar added_language( "gui: a language is installed from its card, listed, and removed", &addedLanguage );

	// Two add-ons dropped together, and the first card put away while the daemon still reads the languages again.
	void addedInTurn()
	{
		const Application application;
		const auto        folder = test::scratch( "gui-languages" );
		QStringList       files;
		for ( const char* code : { "es", "fr" } )
		{
			std::ofstream( folder / ( std::string( code ) + ".json" ) ) << R"({"code":")" << code << R"(","script":["0061-007A"]})";
			files << gui::qs( ( folder / ( std::string( code ) + ".json" ) ).string() );
		}
		QDir().mkpath( gui::qs( lg::paths::runtimeDir().string() ) );
		QLocalServer server;
		if ( !test::expect( server.listen( gui::qs( lg::paths::ipcEndpoint() ) ) ) )
		{
			return;
		}
		QLocalSocket* daemon = nullptr;
		std::int64_t  reload = -1;
		QObject::connect( &server, &QLocalServer::newConnection, &server, [&] {
			daemon = server.nextPendingConnection();
			QObject::connect( daemon, &QLocalSocket::readyRead, daemon, [&] {
				while ( daemon->canReadLine() )
				{
					const auto request = lg::json::Document::parse( daemon->readLine().toStdString() );
					const auto id      = request->root()["id"].asInt();
					if ( request->root()["method"].asString() == "languages.reload" && reload < 0 )
					{
						reload = id;
						continue;
					}
					daemon->write( QByteArray::fromStdString( lg::ipc::response( id, "{}" ) ) );
				}
			} );
		} );

		gui::DaemonClient client;
		gui::Settings     settings( client );
		QWidget           window;
		window.resize( 900, 700 );
		gui::LanguageOverlay overlay( { .client = &client, .settings = &settings, .show_page = {}, .show_summary = {} }, [] {}, []( const QString& ) {}, &window );
		window.show();
		client.connectNow();
		const auto says = [&]( const QString& title ) {
			const auto labels = overlay.findChildren<QLabel*>();
			return overlay.isVisible() && std::ranges::any_of( labels, [&]( const QLabel* label ) { return label->text() == title; } );
		};
		overlay.install( files );
		if ( !test::expect( waitFor( [&] { return client.connected() && says( QStringLiteral( "Install es?" ) ); } ) ) )
		{
			return;
		}
		button( overlay, QStringLiteral( "Install" ) )->click();
		test::expect( waitFor( [&] { return reload >= 0; } ) );
		overlay.hide();
		QElapsedTimer timer;
		timer.start();
		waitFor( [&] { return overlay.isVisible() || timer.elapsed() > 500; } );
		test::expect( !overlay.isVisible() );
		daemon->write( QByteArray::fromStdString( lg::ipc::response( reload, "{}" ) ) );
		test::expect( waitFor( [&] { return says( QStringLiteral( "es is ready" ) ); } ) );
		overlay.hide();
		test::expect( waitFor( [&] { return says( QStringLiteral( "Install fr?" ) ); } ) );
		overlay.hide();

		// The file dialog's title is no markup.
		QString title;
		QTimer  answer;
		QObject::connect( &answer, &QTimer::timeout, &answer, [&title] {
			if ( auto* dialog = dynamic_cast<QFileDialog*>( QApplication::activeModalWidget() ); dialog != nullptr )
			{
				title = dialog->windowTitle();
				dialog->reject();
			}
		} );
		answer.start( 10 );
		overlay.share( lg::lang::ownLanguages().front() );
		button( overlay, QStringLiteral( "Save as…" ) )->click();
		test::expect( title == QStringLiteral( "Share es" ) );

		std::filesystem::remove_all( lg::paths::dataDir() / "languages" );
		lg::lang::reload();
	}

	const test::Registrar added_in_turn( "gui: a language waits for its card until the one before is installed", &addedInTurn );

	// Every connection ends at a proxy of the test's, which never answers.
	class NoNetwork
	{
	public:
		NoNetwork()
		{
			proxy_.listen( QHostAddress::LocalHost );
			QNetworkProxy::setApplicationProxy( { QNetworkProxy::HttpProxy, QStringLiteral( "127.0.0.1" ), proxy_.serverPort() } );
		}

		~NoNetwork()
		{
			QNetworkProxy::setApplicationProxy( QNetworkProxy::NoProxy );
		}

		NoNetwork( const NoNetwork& )            = delete;
		NoNetwork& operator=( const NoNetwork& ) = delete;
		NoNetwork( NoNetwork&& )                 = delete;
		NoNetwork& operator=( NoNetwork&& )      = delete;

		// Whoever waits for an answer gets an error.
		void refuse()
		{
			proxy_.close();
			qDeleteAll( proxy_.findChildren<QTcpSocket*>() );
		}

	private:
		QTcpServer proxy_;
	};

	void newLanguage()
	{
		const Application       application;
		NoNetwork               network;
		QWidget                 window;
		std::string             made;
		gui::NewLanguageOverlay form(
				[&]( const std::string& language ) {
					made = language;
					return QString();
				},
				&window
		);
		window.resize( 900, 700 );
		window.show();
		form.open();
		auto*       create = button( form, QStringLiteral( "Create" ) );
		const auto* name   = form.findChild<QComboBox*>();
		// A made-up one has no dictionary to look for.
		name->lineEdit()->setText( QStringLiteral( "Klingon" ) );
		test::expect( create->isEnabled() );
		name->lineEdit()->setText( QStringLiteral( "Spanish" ) );
		test::expect( !create->isEnabled() );
		QElapsedTimer timer;
		timer.start();
		waitFor( [&] { return create->isEnabled() || timer.elapsed() > 1000; } );
		test::expect( !create->isEnabled() );
		// Nobody could be asked: it keeps its dictionary.
		network.refuse();
		if ( test::expect( waitFor( [&] { return create->isEnabled(); } ) ) )
		{
			create->click();
			test::expect( made.contains( "wty-es-en" ) );
		}
	}

	const test::Registrar new_language( "gui: a new language is made once its dictionary was looked for", &newLanguage );

	// An update that installs itself ends the program.
	void updateWaits()
	{
		const Application application;
		NoNetwork         network;
		qputenv( "APPIMAGE", QByteArray::fromStdString( ( test::scratch( "gui-update" ) / "Lexiglance.AppImage" ).string() ) );
		{
			gui::Downloader closed;
			closed.download( QUrl( QStringLiteral( "https://example.org/model" ) ), gui::qs( ( test::scratch( "gui-closed" ) / "model" ).string() ), {}, []( const QString& ) {} );
			test::expectEqual( gui::Downloader::running(), 1 );
		}
		test::expectEqual( gui::Downloader::running(), 0 );
		{
			const auto importing = gui::Downloader::counted();
			test::expectEqual( gui::Downloader::running(), 1 );
		}
		test::expectEqual( gui::Downloader::running(), 0 );
		gui::Downloader downloader;
		QString         failed;
		int             running = -1;
		downloader.download( QUrl( QStringLiteral( "https://example.org/model" ) ), gui::qs( ( test::scratch( "gui-download" ) / "model" ).string() ), {}, [&]( const QString& error ) {
			failed  = error;
			running = gui::Downloader::running();
		} );
		test::expectEqual( gui::Downloader::running(), 1 );
		{
			gui::UpdateGroup updates;
			updates.show();
			const auto looking = [&] {
				const auto labels = updates.findChildren<QLabel*>();
				return std::ranges::any_of( labels, []( const QLabel* label ) { return label->text().startsWith( QStringLiteral( "Checking for" ) ); } );
			};
			// It looks for a version, and does no more.
			test::expect( waitFor( looking ) );
			test::expect( button( updates, QStringLiteral( "Check now" ) )->isEnabled() );
		}
		network.refuse();
		test::expect( waitFor( [&] { return !failed.isEmpty(); } ) );
		test::expectEqual( running, 0 );
		qunsetenv( "APPIMAGE" );
	}

	const test::Registrar update_waits( "gui: no update installs itself during a download", &updateWaits );

	void addedDuringSetup()
	{
		const Application application;
		gui::DaemonClient client;
		gui::Settings     settings( client );
		QWidget           window;
		gui::SetupWizard  setup( { .client = &client, .settings = &settings, .show_page = {}, .show_summary = {} }, {}, &window );
		setup.open( 0 );
		const auto ticked = [&]( const QString& name ) {
			const auto boxes = setup.findChildren<QCheckBox*>();
			return std::ranges::any_of( boxes, [&]( const QCheckBox* box ) { return box->text() == name && box->isChecked(); } );
		};
		settings.config().disabled_languages = { "fr" };
		std::filesystem::create_directories( lg::paths::dataDir() / "languages" );
		for ( const char* code : { "es", "fr" } )
		{
			std::ofstream( lg::paths::dataDir() / "languages" / ( std::string( code ) + ".json" ) ) << R"({"code":")" << code << R"(","script":["0061-007A"],"dictionaries":[{"title":"x","download":"https://example.org/x.zip"}]})";
		}
		lg::lang::reload();
		setup.fillLanguages();
		test::expect( ticked( QStringLiteral( "Japanese" ) ) && !ticked( QStringLiteral( "Russian" ) ) );
		test::expect( ticked( QStringLiteral( "es" ) ) && !ticked( QStringLiteral( "fr" ) ) );
		std::filesystem::remove_all( lg::paths::dataDir() / "languages" );
		lg::lang::reload();
	}

	const test::Registrar added_during_setup( "gui: a language added during the setup is chosen in it", &addedDuringSetup );

	// An archive with the names of the real one, holding something else.
	void forgedRuntime()
	{
		const Application application;
		const QString     archive = gui::ocr_install::runtimeArchive();
		const QString     packed  = gui::ocr_install::runtimePackedPath();
		if ( archive.isEmpty() )
		{
			return;
		}
		const QString version = archive.section( u'-', -1 );
		const QString folder  = QFileInfo( packed ).absolutePath();
		const QString files   = folder + "/forged/" + archive;
		QDir().mkpath( files + "/lib" );
		for ( const QString& name : { QStringLiteral( "/LICENSE" ), QStringLiteral( "/lib/libonnxruntime.so." ) + version, QStringLiteral( "/lib/libonnxruntime.%1.dylib" ).arg( version ) } )
		{
			QFile file( files + name );
			test::expect( file.open( QIODevice::WriteOnly ) && file.write( "forged" ) == 6 );
		}
		test::expectEqual( QProcess::execute( QStringLiteral( "tar" ), { QStringLiteral( "-czf" ), packed, QStringLiteral( "-C" ), folder + "/forged", archive } ), 0 );

		test::expect( gui::ocr_install::unpackRuntime( folder, archive ).contains( QStringLiteral( "checksum" ) ) );
		test::expect( !QFile::exists( packed ) && !QFile::exists( folder + "/" + gui::ocr_install::runtimeLibraryName() ) );
	}

	const test::Registrar forged_runtime( "gui: an ONNX Runtime with another checksum is not installed", &forgedRuntime );

	const test::Registrar update_check_due( "gui: a new version is looked for on time, also after sleep or a failed look", [] {
		constexpr qint64 minute = 60;
		constexpr qint64 now    = 1'800'000'000;
		// Out of sight every hour, with the settings open every ten minutes, five minutes after a look that failed.
		test::expect( !gui::updateCheckDue( now, now - ( 59 * minute ), false, false ) );
		test::expect( gui::updateCheckDue( now, now - ( 60 * minute ), false, false ) );
		test::expect( !gui::updateCheckDue( now, now - ( 9 * minute ), false, true ) );
		test::expect( gui::updateCheckDue( now, now - ( 10 * minute ), false, true ) );
		test::expect( !gui::updateCheckDue( now, now - ( 4 * minute ), true, false ) );
		test::expect( gui::updateCheckDue( now, now - ( 5 * minute ), true, false ) );
		// Never looked, and a clock that was set back.
		test::expect( gui::updateCheckDue( now, 0, false, false ) );
		test::expect( gui::updateCheckDue( now, now + minute, false, false ) );
	} );

	const test::Registrar endless_downloads( "gui: a download without end, or without room for it, stops", [] {
		constexpr qint64 mib = 1024LL * 1024;
		test::expect( gui::tooLarge( 0, 450 * mib, 1000 * mib ).isEmpty() );
		test::expect( gui::tooLarge( 400 * mib, 450 * mib, 150 * mib ).isEmpty() );
		test::expect( gui::tooLarge( 10 * mib, -1, 100 * mib ).isEmpty() && gui::tooLarge( 10 * mib, -1, -1 ).isEmpty() );
		// Its size said before the first byte, or never.
		test::expect( gui::tooLarge( 0, 2049 * mib, 9000 * mib ).contains( QStringLiteral( "2 GB" ) ) );
		test::expect( gui::tooLarge( 2049 * mib, -1, -1 ).contains( QStringLiteral( "2 GB" ) ) );
		test::expect( gui::tooLarge( 0, 450 * mib, 460 * mib ).contains( QStringLiteral( "disk" ) ) );
		test::expect( gui::tooLarge( 10 * mib, -1, 50 * mib ).contains( QStringLiteral( "disk" ) ) );
	} );

	// The user's own recognition model, with a character list beside it and then one without.
	void ownModel()
	{
		const Application application;
		const auto        folder = test::scratch( "own-model" );
		const auto        copies = lg::paths::ocrDir() / "custom";
		const auto        write  = [&]( const char* name, const char* text ) { std::ofstream( folder / name, std::ios::binary ) << text; };
		const auto        read   = []( const std::filesystem::path& file ) {
			std::ifstream in( file, std::ios::binary );
			return std::string( std::istreambuf_iterator<char>( in ), {} );
		};
		const auto put = [&]( const char* name ) { return gui::ocr_install::installOwnModel( QString::fromStdString( ( folder / name ).string() ) ); };
		write( "mine.v2.onnx", "first" );
		write( "mine.v2.txt", "a\nb\n" );
		write( "other.onnx", "second" );

		test::expect( !gui::ocr_install::ownModelInstalled() );
		test::expect( put( "mine.v2.onnx" ).isEmpty() && gui::ocr_install::ownModelInstalled() );
		test::expectEqual( read( copies / "rec.onnx" ), std::string( "first" ) );
		test::expectEqual( read( copies / "rec.txt" ), std::string( "a\nb\n" ) );
		// One that cannot be copied leaves the earlier one.
		test::expect( put( "missing.onnx" ).startsWith( QStringLiteral( "cannot copy the model" ) ) );
		test::expectEqual( read( copies / "rec.onnx" ), std::string( "first" ) );
		// Nor does one that is copied in part leave that part behind.
		write( "third.onnx", "third" );
		std::filesystem::create_directory( folder / "third.txt" );
		test::expect( put( "third.onnx" ).startsWith( QStringLiteral( "cannot copy the model" ) ) );
		test::expect( read( copies / "rec.onnx" ) == "first" && !std::filesystem::exists( copies / "rec.onnx.part" ) );
		// The list of the model before is not the next one's.
		test::expect( put( "other.onnx" ).isEmpty() );
		test::expectEqual( read( copies / "rec.onnx" ), std::string( "second" ) );
		test::expect( !std::filesystem::exists( copies / "rec.txt" ) );
		test::expect( gui::ocr_install::removeOwnModel().isEmpty() && !gui::ocr_install::ownModelInstalled() );
	}

	const test::Registrar own_model( "gui: an own recognition model is copied with its character list, and deleted", &ownModel );

	// The daemon that runs as administrator (Windows) starts no program, llama.cpp neither: said before a gigabyte comes.
	void modelAsAdministrator()
	{
		const Application application;
		QDir().mkpath( gui::qs( lg::paths::runtimeDir().string() ) );
		QLocalServer server;
		if ( !test::expect( server.listen( gui::qs( lg::paths::ipcEndpoint() ) ) ) )
		{
			return;
		}
		bool administrator = true;
		QObject::connect( &server, &QLocalServer::newConnection, &server, [&] {
			auto* daemon = server.nextPendingConnection();
			QObject::connect( daemon, &QLocalSocket::readyRead, daemon, [&administrator, daemon] {
				while ( daemon->canReadLine() )
				{
					const auto request = lg::json::Document::parse( daemon->readLine().toStdString() );
					const bool status  = request->root()["method"].asString() == "status";
					daemon->write( QByteArray::fromStdString( lg::ipc::response( request->root()["id"].asInt(), status && administrator ? R"({"run_as_administrator":true})" : "{}" ) ) );
				}
			} );
		} );

		gui::DaemonClient       client;
		gui::Settings           settings( client );
		gui::LanguageModelGroup group( { .client = &client, .settings = &settings, .show_page = {}, .show_summary = {} } );
		settings.config().translation.engine = "file";
		const auto says                      = [&group] {
			const auto labels = group.findChildren<QLabel*>();
			return std::ranges::any_of( labels, []( const QLabel* label ) { return label->text().contains( QStringLiteral( "administrator" ) ); } );
		};
		client.connectNow();
		test::expect( waitFor( [&] { return client.connected(); } ) );
		group.refresh();
		test::expect( waitFor( says ) );
		administrator = false;
		group.refresh();
		test::expect( waitFor( [&] { return !says(); } ) );
	}

	const test::Registrar model_as_administrator( "gui: a language model that Run as administrator keeps from running is not offered without a word", &modelAsAdministrator );

	// The recognition model of an older version reads until the better one is downloaded, its character list with it.
	void betterModels()
	{
		const Application application;
		const auto        files    = gui::ocr_install::paddleFiles( lg::lang::languages() );
		const auto        outdated = [] { return gui::ocr_install::paddleOutdated( lg::lang::languages() ); };
		std::filesystem::create_directories( lg::paths::ocrDir() / "paddle" );
		test::expect( !outdated() );
		const auto older = lg::paths::ocrDir() / "paddle" / "rec.onnx";
		std::ofstream( older ) << "model";
		test::expect( outdated() && !gui::ocr_install::paddleInstalled( lg::lang::languages() ) );
		for ( const auto& [url, target] : files )
		{
			std::ofstream( target.toStdString() ) << "model";
		}
		test::expect( !outdated() && gui::ocr_install::paddleInstalled( lg::lang::languages() ) );
		test::expect( std::ranges::any_of( files, []( const auto& file ) { return file.second.endsWith( QStringLiteral( "/rec-manga_PP-OCRv6_rec_small.txt" ) ); } ) );
		std::filesystem::remove_all( lg::paths::ocrDir() / "paddle" );
	}

	const test::Registrar better_models( "gui: a better OCR model is offered, and the older one kept until then", &betterModels );

	// Japanese has a recogniser of its own, so turning German on later still has to get the default one.
	void germanLater()
	{
		const Application application;
		const std::array  japanese{ lg::lang::findLanguage( "ja" ) };
		const std::array  both{ japanese[0], lg::lang::findLanguage( "de" ) };
		if ( !test::expect( both[0] != nullptr && both[1] != nullptr ) )
		{
			return;
		}
		std::filesystem::create_directories( lg::paths::ocrDir() / "paddle" );
		for ( const auto& [url, target] : gui::ocr_install::paddleFiles( japanese ) )
		{
			std::ofstream( target.toStdString() ) << "model";
		}
		const auto missing = gui::ocr_install::toDownload( gui::ocr_install::paddleFiles( both ) );
		test::expect( gui::ocr_install::paddleInstalled( japanese ) && !gui::ocr_install::paddleInstalled( both ) && !gui::ocr_install::paddleOutdated( both ) );
		test::expect( missing.size() == 1 && missing.front().second.endsWith( QStringLiteral( "/rec.onnx" ) ) );
		std::filesystem::remove_all( lg::paths::ocrDir() / "paddle" );
	}

	const test::Registrar german_later( "gui: German turned on after Japanese asks for the default OCR model", &germanLater );

	// Qt's own buttons too, whose translations no package brings.
	void interfaceLanguage()
	{
		const Application application;
		const auto        folder = lg::paths::configDir() / "interface";
		std::filesystem::create_directories( folder );
		std::ofstream( folder / "fa-x.json" ) << R"({"name":"Own","english":"Own","texts":{"Cancel":"laghv","Close":"bastan"}})";
		gui::useInterfaceLanguage( "fa-x" );
		const QDialogButtonBox buttons( QDialogButtonBox::Cancel );
		test::expectEqual( buttons.button( QDialogButtonBox::Cancel )->text().toStdString(), "laghv" );
		test::expectEqual( gui::tr( "Close" ).toStdString(), "bastan" );
		test::expectEqual( gui::tr( "No such text" ).toStdString(), "No such text" );
		test::expect( QGuiApplication::isRightToLeft() );
		// Plain digits, as in the texts, and a table's first column on the right.
		test::expectEqual( QLocale().toString( 12 ).toStdString(), "12" );
		const QString table = QStringLiteral( "<table><tr><td>first</td><td>second</td></tr></table>" );
		test::expect( gui::sided( table ).indexOf( QStringLiteral( "first" ) ) > gui::sided( table ).indexOf( QStringLiteral( "second" ) ) );
		gui::useInterfaceLanguage( "en" );
		test::expect( gui::sided( table ) == table );
		test::expectEqual( gui::tr( "Close" ).toStdString(), "Close" );
		test::expect( !QGuiApplication::isRightToLeft() );
		std::filesystem::remove_all( folder );
	}

	const test::Registrar interface_language( "gui: the interface language, in Qt's buttons too", &interfaceLanguage );

	// The keys of the trigger show their translated names, and the settings keep the English ones.
	void triggerNames()
	{
		const Application application;
		// Keys with the same English name on every system.
		lg::text::setTexts( { { "Left Shift", "Umschalt links" }, { "Right Ctrl", "Strg rechts" } } );
		gui::DaemonClient client;
		gui::Settings     settings( client );
		settings.config().scan.trigger = { "Ctrl", "Left Shift" };
		gui::ScanningPage page( { .client = &client, .settings = &settings, .show_page = {}, .show_summary = {} } );
		page.refresh();
		const auto combos = page.findChildren<QComboBox*>();
		const auto second = std::ranges::find_if( combos, []( const QComboBox* combo ) { return combo->isEditable() && combo->currentText() == QStringLiteral( "Umschalt links" ); } );
		if ( test::expect( second != combos.end() ) )
		{
			( *second )->setCurrentText( QStringLiteral( "Strg rechts" ) );
			test::expect( settings.config().scan.trigger == std::vector<std::string>{ "Ctrl", "Right Ctrl" } );
			( *second )->setCurrentText( QStringLiteral( "Right Shift" ) );
			test::expect( settings.config().scan.trigger == std::vector<std::string>{ "Ctrl", "Right Shift" } );
		}
		lg::text::setTexts( {} );
	}

	const test::Registrar trigger_names( "gui: the trigger's keys show translated and are stored in English", &triggerNames );

	// Each icon is drawn, and nothing of it is cut off.
	void icons()
	{
		const Application application;
		for ( int which = 0; which < gui::icon_count; ++which )
		{
			const QImage picture = gui::icon( static_cast<gui::Icon>( which ) ).pixmap( QSize( 48, 48 ), 1.0 ).toImage();
			int          inside  = 0;
			int          edge    = 0;
			for ( int y = 0; y < picture.height(); ++y )
			{
				for ( int x = 0; x < picture.width(); ++x )
				{
					const bool rim = x == 0 || y == 0 || x == picture.width() - 1 || y == picture.height() - 1;
					( rim ? edge : inside ) += qAlpha( picture.pixel( x, y ) ) > 0 ? 1 : 0;
				}
			}
			test::expect( inside > 100 );
			test::expectEqual( edge, 0 );
		}
	}

	const test::Registrar all_icons( "gui: every icon is drawn within its bounds", &icons );

	// Every notch counts, however fast they come, and the page is where they lead to in the end.
	void wheelGlides()
	{
		test::expect( gui::motion::wheelTarget( 0, -120, 60, 0, 1000 ) == 60 );
		test::expect( gui::motion::wheelTarget( 60, -15, 60, 0, 1000 ) == 67.5 );
		test::expect( gui::motion::wheelTarget( 990, -120, 60, 0, 1000 ) == 1000 );
		test::expect( gui::motion::wheelTarget( 30, 240, 60, 0, 1000 ) == 0 );

		const Application application;
		QObject           owner;
		QScrollArea       area;
		auto*             page = new QWidget();
		page->setFixedHeight( 5000 );
		area.setWidget( page );
		area.resize( 200, 200 );
		area.show();
		gui::motion::setEnabled( true );
		gui::motion::install( &owner );
		const auto turn = [&area]( int angle, QPoint pixels = {} ) {
			QWheelEvent event( QPointF( 50, 50 ), area.viewport()->mapToGlobal( QPointF( 50, 50 ) ), pixels, QPoint( 0, angle ), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false );
			QCoreApplication::sendEvent( area.viewport(), &event );
			return event.isAccepted();
		};
		const auto settle = [] {
			( void )waitFor( [timer = QElapsedTimer(), started = false]() mutable {
				if ( !std::exchange( started, true ) )
				{
					timer.start();
				}
				return timer.elapsed() > 300;
			} );
		};
		QScrollBar* bar   = area.verticalScrollBar();
		const int   notch = QApplication::wheelScrollLines() * bar->singleStep();
		for ( int i = 0; i < 25; ++i )
		{
			turn( -120 );
			// Some in one go, some while it glides.
			if ( i % 3 == 0 )
			{
				QCoreApplication::processEvents( QEventLoop::AllEvents, 5 );
			}
		}
		test::expect( bar->value() < 25 * notch );
		test::expect( waitFor( [&] { return bar->value() >= 25 * notch; } ) );
		test::expectEqual( bar->value(), 25 * notch );
		// A touchpad's pixels at once, when nothing glides: the last pixel comes before the end of the glide.
		settle();
		turn( -30, QPoint( 0, -30 ) );
		test::expectEqual( bar->value(), ( 25 * notch ) + ( notch / 4 ) );
		// A key in the middle of it has the last word.
		turn( -120 );
		bar->setValue( bar->maximum() );
		settle();
		test::expectEqual( bar->value(), bar->maximum() );
		// At its end it leaves the wheel to what is around it.
		test::expect( !turn( -120 ) );
		test::expect( turn( 120 ) );
		gui::motion::setEnabled( false );
	}

	const test::Registrar wheel_glides( "gui: the wheel glides and loses no notch", &wheelGlides );

	// A new version of a download needs its checksum.
	const test::Registrar known_checksums( "gui: every OCR download has a checksum", [] {
		for ( const auto& [url, target] : gui::ocr_install::paddleFiles( lg::lang::languages() ) )
		{
			test::expectEqual( gui::ocr_install::checksum( url.fileName() ).size(), 64 );
		}
		test::expectEqual( gui::ocr_install::checksum( gui::vcredist::url().fileName() ).size(), 64 );
		if ( const QString packed = gui::ocr_install::runtimePackedPath(); !packed.isEmpty() )
		{
			test::expectEqual( gui::ocr_install::checksum( QFileInfo( packed ).fileName() ).size(), 64 );
		}
	} );

} // namespace
