#include "Test.h"

#include "AppearancePage.h"
#include "Common.h"
#include "DaemonClient.h"
#include "DictionariesPage.h"
#include "Downloader.h"
#include "OcrInstall.h"
#include "Settings.h"
#include "VcRedist.h"

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/ipc/Protocol.h>
#include <lexiglance/language/Language.h>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QTextDocument>

#include <array>
#include <functional>
#include <memory>
#include <optional>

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
						answer = lg::ipc::response( id, R"({"order":[)" + dictionary + "]}" );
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
		QObject::connect( &answer, &QTimer::timeout, &answer, [&asked] {
			if ( auto* box = dynamic_cast<QMessageBox*>( QApplication::activeModalWidget() ); box != nullptr )
			{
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
