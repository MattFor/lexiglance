#include "OverviewPage.h"

#include "DaemonClient.h"
#include "DesktopEntry.h"
#include "Icons.h"
#include "InterfaceLanguage.h"
#include "Motion.h"
#include "RunAsAdministrator.h"
#include "Settings.h"
#include "TranslationInstall.h"
#include "UpdateGroup.h"
#include "VcRedist.h"

#include <lexiglance/core/Log.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Process.h>
#include <lexiglance/core/Version.h>

#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLocale>
#include <QMessageBox>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStyle>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace lexiglance::gui
{

	namespace
	{

		constexpr auto green = "#3fa45b";
		constexpr auto amber = "#d19a1f";
		constexpr auto red   = "#e0605a";
		constexpr auto grey  = "gray";

		QString coloured( const char* colour, const QString& html )
		{
			return QStringLiteral( "<span style=\"color:%1\">%2</span>" ).arg( QLatin1String( colour ), html );
		}

		// A figure with its caption, for the status overview.
		QFrame* tile( QLabel* value, QLabel* caption )
		{
			auto* frame = new QFrame();
			frame->setObjectName( QStringLiteral( "tile" ) );
			auto* layout = new QVBoxLayout( frame );
			layout->setContentsMargins( 12, 8, 12, 8 );
			layout->setSpacing( 2 );
			value->setObjectName( QStringLiteral( "tileValue" ) );
			value->setWordWrap( true );
			value->setTextFormat( Qt::RichText );
			alignToSide( value );
			caption->setObjectName( QStringLiteral( "tileCaption" ) );
			layout->addWidget( value );
			layout->addWidget( caption );
			layout->addStretch( 1 );
			return frame;
		}

		QLabel* heading( const QString& text )
		{
			auto* label = new QLabel( text );
			QFont font  = label->font();
			font.setPointSizeF( font.pointSizeF() * 1.9 );
			font.setBold( true );
			label->setFont( font );
			return label;
		}

		// How each kind of result is marked.
		struct Mark
		{
			QString symbol;
			QString colour;
		};

		Mark markOf( health::Severity status )
		{
			switch ( status )
			{
				case health::Severity::Info:
					return { .symbol = QStringLiteral( "ℹ" ), .colour = QStringLiteral( "#5b8def" ) };
				case health::Severity::Warning:
					return { .symbol = QStringLiteral( "▲" ), .colour = QStringLiteral( "#d19a1f" ) };
				case health::Severity::Error:
					return { .symbol = QStringLiteral( "✕" ), .colour = QStringLiteral( "#e0605a" ) };
				case health::Severity::Ok:
					break;
			}
			return { .symbol = QStringLiteral( "✓" ), .colour = QStringLiteral( "#3fa45b" ) };
		}

		QString fixLabel( const QString& action, bool connected )
		{
			if ( action == QStringLiteral( "restart" ) )
			{
				return connected ? tr( "Restart" ) : tr( "Start Lexiglance" );
			}
			if ( action == QStringLiteral( "install-vcredist" ) )
			{
				return tr( "Download and install" );
			}
			if ( action == QStringLiteral( "download-translation" ) || action == QStringLiteral( "update-translation" ) )
			{
				return tr( "Download" );
			}
			if ( action == QStringLiteral( "resume" ) )
			{
				return tr( "Resume scanning" );
			}
			if ( action == QStringLiteral( "quit-others" ) )
			{
				return tr( "Quit the other copies" );
			}
			if ( action == QStringLiteral( "enable-ocr" ) )
			{
				return tr( "Turn OCR on" );
			}
			if ( action == QStringLiteral( "enable-accessibility" ) )
			{
				return tr( "Turn it on" );
			}
			if ( action == QStringLiteral( "open-dictionaries" ) )
			{
				return tr( "Open Dictionaries" );
			}
			if ( action == QStringLiteral( "open-scanning" ) )
			{
				return tr( "Open Scanning" );
			}
			if ( action == QStringLiteral( "open-anki" ) )
			{
				return tr( "Open Anki" );
			}
			if ( action == QStringLiteral( "run-as-administrator" ) )
			{
				return tr( "Run as administrator" );
			}
			if ( action.startsWith( QStringLiteral( "open-privacy-" ) ) )
			{
				return tr( "Open System Settings" );
			}
			return tr( "Fix" );
		}

		// Whether Fix issues can carry the action out on its own. Opening a page is a hand-off to the user, who still
		// has to choose a dictionary or a deck there, so it is not one of these; nor is running as administrator, which
		// Windows asks the user about.
		// Nor a large download that nothing depends on.
		bool automatic( const QString& action )
		{
			return !action.isEmpty() && !action.startsWith( QStringLiteral( "open-" ) ) && action != QStringLiteral( "run-as-administrator" ) && action != QStringLiteral( "update-translation" );
		}

		// The line under Run as administrator, from what the daemon says.
		QString administratorNote( bool set_up, bool elevated )
		{
			if ( set_up && elevated )
			{
				return tr( "Lexiglance runs as administrator." );
			}
			if ( set_up )
			{
				return coloured( amber, tr( "This is on, but Lexiglance isn't running as administrator. See Health." ) );
			}
			if ( elevated )
			{
				return tr( "Lexiglance runs as administrator because it was started that way." );
			}
			return tr( "Only needed for games and programs that run as administrator. Windows asks when it is turned on, and again after each update." );
		}

		// The daemon's own last words: its latest warnings and errors.
		QStringList logProblems( int count )
		{
			QFile file( qs( ( paths::stateDir() / "daemon.log" ).string() ) );
			if ( !file.open( QIODevice::ReadOnly ) )
			{
				return {};
			}
			file.seek( std::max<qint64>( 0, file.size() - ( qint64{ 64 } * 1024 ) ) );
			const QStringList lines = QString::fromUtf8( file.readAll() ).split( QLatin1Char( '\n' ), Qt::SkipEmptyParts );
			QStringList       found;
			for ( auto it = lines.rbegin(); it != lines.rend() && found.size() < count; ++it )
			{
				if ( it->contains( QStringLiteral( "] [error] " ) ) || it->contains( QStringLiteral( "] [warn] " ) ) )
				{
					found.prepend( *it );
				}
			}
			return found;
		}

		// Said on the button for a moment: done, or why not.
		void tell( QPushButton* button, const QString& text )
		{
			const QString label = button->text();
			button->setText( text );
			QTimer::singleShot( 2500, button, [button, label] { button->setText( label ); } );
		}

		// The settings in a file, for another computer.
		void exportSettings( QPushButton* button, config::Config config )
		{
			const QString path = QFileDialog::getSaveFileName( button, tr( "Export settings" ), QStandardPaths::writableLocation( QStandardPaths::DownloadLocation ) + QStringLiteral( "/lexiglance-settings.json" ), tr( "Lexiglance settings (*.json)" ) );
			if ( path.isEmpty() )
			{
				return;
			}
			const std::string text = exportedSettings( std::move( config ) );
			QFile             file( path );
			if ( !file.open( QIODevice::WriteOnly | QIODevice::Truncate ) || file.write( text.data(), static_cast<qint64>( text.size() ) ) != static_cast<qint64>( text.size() ) )
			{
				QMessageBox::warning( button, tr( "Export settings" ), plain( tr( "%1 could not be written: %2" ).arg( QDir::toNativeSeparators( path ), file.errorString() ) ) );
				return;
			}
			tell( button, tr( "Exported" ) );
		}

		// The settings of an exported file, once what they change was shown and accepted.
		void importSettings( QPushButton* button, Settings& settings )
		{
			const QString path = QFileDialog::getOpenFileName( button, tr( "Import settings" ), QStandardPaths::writableLocation( QStandardPaths::DownloadLocation ), tr( "Lexiglance settings (*.json)" ) );
			if ( path.isEmpty() )
			{
				return;
			}
			QFile file( path );
			auto  imported = file.open( QIODevice::ReadOnly ) ? config::Config::parse( file.readAll().toStdString() ) : std::unexpected( Error{ ss( file.errorString() ) } );
			if ( !imported )
			{
				QMessageBox::warning( button, tr( "Import settings" ), plain( tr( "%1 cannot be read as Lexiglance's settings: %2" ).arg( QDir::toNativeSeparators( path ), qs( imported.error().message ) ) ) );
				return;
			}
			auto       taken   = importedSettings( std::move( *imported ), settings.config() );
			const auto changed = config::changes( settings.config(), taken );
			if ( changed.empty() )
			{
				tell( button, tr( "Nothing changes" ) );
				return;
			}
			if ( !confirm( button, tr( "Import settings" ), tr( "These settings change:\n\n%1" ).arg( importSummary( changed ).join( '\n' ) ), tr( "Import" ) ) )
			{
				return;
			}
			settings.replace( std::move( taken ) );
			tell( button, tr( "Imported" ) );
		}

	} // namespace

	OverviewPage::OverviewPage( Context context, QWidget* parent ) :
		Page( std::move( context ), parent ),
		state_( new QLabel() ),
		details_( new QLabel() ),
		trigger_( new QLabel() ),
		pause_( new QPushButton() ),
		restart_( new QPushButton( tr( "Restart" ) ) ),
		autostart_( new QCheckBox( tr( "Start Lexiglance at login" ) ) ),
		autostart_tray_( new QCheckBox( tr( "Also start this window, hidden in the tray" ) ) ),
		test_text_( new QLineEdit() ),
		test_result_( new QLabel() ),
		dictionaries_value_( new QLabel( QStringLiteral( "–" ) ) ),
		lookups_value_( new QLabel( QStringLiteral( "–" ) ) ),
		speed_value_( new QLabel( QStringLiteral( "–" ) ) ),
		capture_value_( new QLabel( QStringLiteral( "–" ) ) ),
		capture_caption_( new QLabel( tr( "Text capture" ) ) ),
		check_( new QPushButton( tr( "Check health" ) ) ),
		fix_all_( new QPushButton( tr( "Fix problems" ) ) ),
		health_summary_( new QLabel() ),
		health_progress_( new QProgressBar() ),
		show_passed_( new QCheckBox() ),
		health_rows_( new QVBoxLayout() ),
		trigger_state_( new QLabel() ),
		last_capture_( new QLabel() ),
		health_box_( new QGroupBox( tr( "Health" ) ) ),
		scroll_( new QScrollArea() ),
		downloader_( new Downloader( this ) ),
		restart_timer_( new QTimer( this ) ),
		health_timer_( new QTimer( this ) )
	{
		auto* content = new QWidget();
		auto* layout  = new QVBoxLayout( content );
		layout->setContentsMargins( 28, 24, 28, 24 );
		layout->setSpacing( 14 );

		auto* title = new QHBoxLayout();
		title->setSpacing( 12 );
		title->addWidget( heading( QStringLiteral( "Lexiglance" ) ), 0, Qt::AlignBaseline );
		auto* tagline = new QLabel( tr( "Popup dictionary for every program, version %1" ).arg( qs( version ) ) );
		tagline->setEnabled( false );
		title->addWidget( tagline, 0, Qt::AlignBaseline );
		title->addStretch( 1 );
		title->addWidget( iconLabel( Icon::Language, 18 ), 0, Qt::AlignVCenter );
		title->addWidget( interfaceLanguageBox( settings() ), 0, Qt::AlignVCenter );
		layout->addLayout( title );

		auto* status_box    = new QGroupBox( tr( "Status" ) );
		auto* status_layout = new QVBoxLayout( status_box );
		QFont state_font    = state_->font();
		state_font.setPointSizeF( state_font.pointSizeF() * 1.25 );
		state_font.setBold( true );
		state_->setFont( state_font );
		restart_->setToolTip( tr( "Starts Lexiglance again: a new copy takes over and ends the old one if it doesn't answer." ) );
		trigger_->setWordWrap( true );
		auto* state_row = new QHBoxLayout();
		state_row->addWidget( state_ );
		state_row->addSpacing( 10 );
		state_row->addWidget( trigger_, 1 );
		state_row->addWidget( pause_ );
		state_row->addWidget( restart_ );
		status_layout->addLayout( state_row );
		auto* tiles = new QHBoxLayout();
		tiles->setSpacing( 10 );
		tiles->addWidget( tile( dictionaries_value_, new QLabel( tr( "Dictionaries enabled" ) ) ), 1 );
		tiles->addWidget( tile( lookups_value_, new QLabel( tr( "Lookups since start" ) ) ), 1 );
		tiles->addWidget( tile( speed_value_, new QLabel( tr( "Average lookup" ) ) ), 1 );
		tiles->addWidget( tile( capture_value_, capture_caption_ ), 1 );
		status_layout->addLayout( tiles );
		details_->setTextInteractionFlags( Qt::TextSelectableByMouse );
		details_->setWordWrap( true );
		details_->setTextFormat( Qt::PlainText );
		details_->setEnabled( false );
		status_layout->addWidget( details_ );
		layout->addWidget( status_box );

		// Health: every part a lookup depends on, checked, with what fixes what is wrong.
		auto* health_layout = new QVBoxLayout( health_box_ );
		auto* check_row     = new QHBoxLayout();
		check_->setProperty( "primary", true );
		check_row->addWidget( check_ );
		fix_all_->setToolTip( tr( "Applies every fix below that needs no choice: resume scanning, turn a setting on, install what is missing, restart Lexiglance." ) );
		fix_all_->hide();
		check_row->addWidget( fix_all_ );
		health_summary_->setWordWrap( true );
		check_row->addWidget( health_summary_, 1 );
		auto* report = new QPushButton( tr( "Report a problem…" ) );
		report->setToolTip( tr( "Saves a report without secrets on this computer and opens a GitHub issue to attach it to. Nothing is sent before that." ) );
		connect( report, &QPushButton::clicked, this, [this] { showPage( QStringLiteral( "report" ) ); } );
		check_row->addWidget( report, 0, Qt::AlignTop );
		health_layout->addLayout( check_row );
		health_progress_->hide();
		health_layout->addWidget( health_progress_ );
		trigger_state_->setWordWrap( true );
		health_layout->addWidget( trigger_state_ );
		last_capture_->setWordWrap( true );
		last_capture_->setTextInteractionFlags( Qt::TextSelectableByMouse );
		last_capture_->setText( tr( "Last lookup: none yet." ) );
		health_layout->addWidget( last_capture_ );
		// Above the rows: toggling it grows the list below and the checkbox stays where it was.
		show_passed_->hide();
		health_layout->addWidget( show_passed_ );
		health_rows_->setSpacing( 6 );
		health_layout->addLayout( health_rows_ );
		layout->addWidget( health_box_ );

		auto* test_box    = new QGroupBox( tr( "Try it" ) );
		auto* test_layout = new QVBoxLayout( test_box );
		auto* hint        = new QLabel( tr( "Hold the trigger and point at a word in any program. The popup closes when the trigger is released, unless the pointer is on it. Or show a popup for this text:" ) );
		hint->setWordWrap( true );
		test_layout->addWidget( hint );
		auto* test_row  = new QHBoxLayout();
		auto* show_test = new QPushButton( tr( "Show popup" ) );
		test_text_->setPlaceholderText( tr( "A word or a sentence (empty: a word from the dictionaries)" ) );
		test_row->addWidget( test_text_, 1 );
		test_row->addWidget( show_test );
		test_layout->addLayout( test_row );
		test_result_->setEnabled( false );
		test_result_->setTextFormat( Qt::PlainText );
		test_result_->hide();
		test_layout->addWidget( test_result_ );
		layout->addWidget( test_box );

		auto* startup_box    = new QGroupBox( tr( "Startup" ) );
		auto* startup_layout = new QVBoxLayout( startup_box );
		autostart_->setChecked( desktop::autostartEnabled() );
		startup_layout->addWidget( autostart_ );
		// Under the option it belongs to.
		auto* tray_row = new QHBoxLayout();
		tray_row->addSpacing( 24 );
		tray_row->addWidget( autostart_tray_, 1 );
		startup_layout->addLayout( tray_row );
#ifdef Q_OS_MACOS
		autostart_tray_->hide();
		autostart_->setToolTip( tr( "Lexiglance starts in the menu bar at login. Its icon there opens this window or pauses scanning." ) );
#else
		// Without the daemon's autostart this window's would start the daemon anyway, so it goes too.
		if ( !autostart_->isChecked() && desktop::trayAutostartEnabled() )
		{
			desktop::setTrayAutostart( false );
		}
		autostart_tray_->setChecked( autostart_->isChecked() && desktop::trayAutostartEnabled() );
		autostart_tray_->setEnabled( autostart_->isChecked() );
		autostart_tray_->setToolTip( tr( "This window starts as a tray icon at login. Click the icon to open the window, right-click it to pause scanning." ) );
#endif
		if ( administrator::available() )
		{
			administrator_      = new QCheckBox( tr( "Run as administrator" ) );
			administrator_note_ = new QLabel( administratorNote( false, false ) );
			administrator_->setToolTip( tr( "Windows hides the keys and clicks in programs that run as administrator, such as many games, so the trigger does nothing there. With this on, Lexiglance runs as administrator too." ) );
			// Until the daemon says how it runs.
			administrator_->setEnabled( false );
			administrator_note_->setWordWrap( true );
			administrator_note_->setEnabled( false );
			startup_layout->addWidget( administrator_ );
			auto* note_row = new QHBoxLayout();
			note_row->addSpacing( 24 );
			note_row->addWidget( administrator_note_, 1 );
			startup_layout->addLayout( note_row );
			connect( administrator_, &QCheckBox::toggled, this, [this]( bool on ) { setRunAsAdministrator( on ); } );
		}
#if !defined( Q_OS_WIN ) && !defined( Q_OS_MACOS )
		auto* menu_entry = new QCheckBox( tr( "Show Lexiglance in the applications menu" ) );
		menu_entry->setChecked( desktop::menuEntryShown() );
		menu_entry->setToolTip( tr( "The entry opens this window. Its right-click menu has Check health and Search." ) );
		startup_layout->addWidget( menu_entry );
		connect( menu_entry, &QCheckBox::toggled, this, [this, menu_entry]( bool shown ) {
			QString error;
			if ( !desktop::setMenuEntry( shown, &error ) )
			{
				const QSignalBlocker blocker( menu_entry );
				menu_entry->setChecked( !shown );
				QMessageBox::warning( this, tr( "Applications menu" ), plain( error ) );
			}
		} );
#endif
		layout->addWidget( startup_box );
		layout->addWidget( new UpdateGroup() );

		auto* reset_box    = new QGroupBox( tr( "Settings" ) );
		auto* reset_layout = new QHBoxLayout( reset_box );
		auto* reset_note   = new QLabel( tr( "Export saves all settings, without the dictionaries, in a file to import on another computer. Reset puts every setting back to its default; dictionaries and their order stay." ) );
		reset_note->setWordWrap( true );
		reset_note->setEnabled( false );
		auto* export_settings = new QPushButton( tr( "Export…" ) );
		auto* import_settings = new QPushButton( tr( "Import…" ) );
		import_settings->setToolTip( tr( "Shows what changes first. This computer's dictionaries stay as they are." ) );
		reset_all_ = new QPushButton( tr( "Reset all settings…" ) );
		// Until the daemon's settings are here there are no dictionaries to keep (refresh() enables it).
		reset_all_->setEnabled( false );
		reset_layout->addWidget( reset_note, 1 );
		reset_layout->addWidget( export_settings );
		reset_layout->addWidget( import_settings );
		reset_layout->addWidget( reset_all_ );
		layout->addWidget( reset_box );
		connect( export_settings, &QPushButton::clicked, this, [this, export_settings] {
			if ( settings().loaded() )
			{
				exportSettings( export_settings, settings().config() );
			}
		} );
		connect( import_settings, &QPushButton::clicked, this, [this, import_settings] {
			if ( settings().loaded() )
			{
				importSettings( import_settings, settings() );
			}
		} );

		auto* uninstall_box    = new QGroupBox( tr( "Uninstall" ) );
		auto* uninstall_layout = new QHBoxLayout( uninstall_box );
		auto* uninstall_note   = new QLabel( tr( "Removes Lexiglance and what it set up on this computer, such as the autostart. Settings, dictionaries and downloaded models can be kept." ) );
		uninstall_note->setWordWrap( true );
		uninstall_note->setEnabled( false );
		auto* uninstall = new QPushButton( tr( "Uninstall Lexiglance…" ) );
		uninstall_layout->addWidget( uninstall_note, 1 );
		uninstall_layout->addWidget( uninstall );
		layout->addWidget( uninstall_box );
		connect( uninstall, &QPushButton::clicked, this, [this] {
			if ( uninstall_ == nullptr )
			{
				uninstall_ = new UninstallOverlay( &client(), window() );
			}
			uninstall_->open();
		} );
		connect( reset_all_, &QPushButton::clicked, this, [this] {
			if ( !settings().loaded() )
			{
				return;
			}
			if ( !confirm( this, tr( "Reset all settings" ), tr( "Every setting goes back to its default: the trigger, scanning, OCR, the popup's look, audio and Anki. Dictionaries and their order stay." ), tr( "Reset all" ) ) )
			{
				return;
			}
			clearDiagnosisZip();
			config::Config defaults;
			defaults.dictionaries = settings().config().dictionaries;
			settings().replace( std::move( defaults ) );
		} );
		layout->addStretch( 1 );

		scroll_->setWidget( content );
		scroll_->setWidgetResizable( true );
		scroll_->setFrameShape( QFrame::NoFrame );
		scroll_->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
		auto* outer = new QVBoxLayout( this );
		outer->setContentsMargins( 0, 0, 0, 0 );
		outer->addWidget( scroll_ );

		// The capture tile points at the health report; following that brings it into view rather than opening a page.
		connect( capture_caption_, &QLabel::linkActivated, this, [this]( const QString& ) {
			motion::reveal( scroll_, health_box_ );
			check_->setFocus( Qt::MouseFocusReason );
			// An empty list under it would make the click look like it did nothing.
			if ( checks_.empty() )
			{
				checkHealth( true );
			}
		} );

		connect( pause_, &QPushButton::clicked, this, [this] { client().call( "scan.pause", paused_ ? "{\"paused\":false}" : "{\"paused\":true}" ); } );
		connect( restart_, &QPushButton::clicked, this, [this] { restart(); } );
		connect( check_, &QPushButton::clicked, this, [this] { checkHealth( true ); } );
		connect( fix_all_, &QPushButton::clicked, this, [this] { fixAll(); } );
		connect( show_passed_, &QCheckBox::toggled, this, [this] { showChecks( checks_ ); } );
		connect( autostart_, &QCheckBox::toggled, this, [this]( bool enabled ) {
			desktop::setAutostart( enabled );
			autostart_tray_->setEnabled( enabled );
			if ( !enabled )
			{
				autostart_tray_->setChecked( false );
			}
		} );
#ifndef Q_OS_MACOS
		connect( autostart_tray_, &QCheckBox::toggled, this, []( bool enabled ) { desktop::setTrayAutostart( enabled ); } );
#endif

		restart_timer_->setInterval( 300 );
		connect( restart_timer_, &QTimer::timeout, this, [this] {
			// Longer than a daemon waits for Run as administrator's task (20 s) before it runs without those rights.
			if ( QDateTime::currentMSecsSinceEpoch() - restart_started_ > 30000 )
			{
				finishRestart( false, tr( "Lexiglance didn't start within 30 seconds." ) );
				return;
			}
			if ( !client().connected() )
			{
				return;
			}
			client().call(
					"status",
					"{}",
					[this]( const json::Value* status, const QString& ) {
						if ( !restarting_ || status == nullptr )
						{
							return;
						}
						// The old daemon may still answer for a moment; only a new one counts.
						const auto pid = ( *status )["pid"].asInt();
						if ( pid != 0 && pid != restart_from_ )
						{
							client().setDaemonPid( pid );
							finishRestart( true, tr( "Restarted: Lexiglance now runs as process %1." ).arg( pid ) );
							setStatus( *status );
						}
					},
					2000
			);
		} );

		const auto show = [this] {
			// Delay so the pointer can be moved away from the button and the popup lands next to it.
			test_result_->setText( tr( "The popup appears at the mouse pointer…" ) );
			test_result_->show();
			QTimer::singleShot( 250, this, [this] {
				json::Writer params;
				params.beginObject().field( "text", ss( test_text_->text() ) ).endObject();
				client().call( "popup.show", params.take(), [this]( const json::Value*, const QString& error ) {
					test_result_->setText( error );
					test_result_->setVisible( !error.isEmpty() );
				} );
			} );
		};
		connect( show_test, &QPushButton::clicked, this, show );
		connect( test_text_, &QLineEdit::returnPressed, this, show );

		client().onEvent( [this]( std::string_view name, const json::Value& params ) { onDaemonEvent( name, params ); } );
		// Back from System Settings with a permission granted (macOS): checked again.
		connect( qApp, &QGuiApplication::applicationStateChanged, this, [this]( Qt::ApplicationState state ) {
			if ( state == Qt::ApplicationActive && isVisible() && std::ranges::any_of( checks_, []( const health::Check& check ) { return check.fix.starts_with( "open-privacy-" ); } ) )
			{
				health_timer_->start();
			}
		} );
		health_timer_->setSingleShot( true );
		health_timer_->setInterval( 1200 );
		connect( health_timer_, &QTimer::timeout, this, [this] {
			if ( checking_ || restarting_ || fixing_ )
			{
				health_timer_->start();
				return;
			}
			checkHealth( false );
		} );

		state_->setText( tr( "Connecting…" ) );
		setTrigger( false );
		client().onConnection( [this]( bool connected ) {
			if ( !connected && !restarting_ )
			{
				state_->setText( coloured( grey, tr( "Not running" ) ) );
				details_->setText( tr( "Lexiglance isn't running, so nothing is looked up. Start it with the Start button here or in the status bar." ) );
				QTimer::singleShot( 2500, this, [this] {
					if ( !client().connected() && !restarting_ )
					{
						showChecks( localChecks() );
					}
				} );
			}
			pause_->setEnabled( connected );
			restart_->setText( connected ? tr( "Restart" ) : tr( "Start" ) );
			if ( connected && !restarting_ )
			{
				// A quiet first check, so problems show without asking.
				QTimer::singleShot( 1500, this, [this] {
					if ( checks_.empty() )
					{
						checkHealth( false );
					}
				} );
			}
		} );
	}

	void OverviewPage::refresh()
	{
		trigger_->setText( tr( "Trigger: <b>%1</b>" ).arg( chordText( settings().config().scan.trigger ).toHtmlEscaped() ) );
		setTrigger( false );
		reset_all_->setEnabled( settings().loaded() );
	}

	void OverviewPage::showEvent( QShowEvent* event )
	{
		Page::showEvent( event );
		if ( health_stale_ )
		{
			health_stale_ = false;
			health_timer_->start();
		}
	}

	void OverviewPage::setTrigger( bool held )
	{
		const QString chord = chordText( settings().config().scan.trigger ).toHtmlEscaped();
		if ( held )
		{
			trigger_state_->setText( coloured( green, QStringLiteral( "●" ) ) + " " + tr( "<b>%1</b> is held: Lexiglance sees the trigger." ).arg( chord ) );
		}
		else
		{
			trigger_state_->setText( coloured( grey, QStringLiteral( "○" ) ) + " " + tr( "Test the trigger: hold <b>%1</b> and this turns green." ).arg( chord ) );
		}
	}

	void OverviewPage::setStatus( const json::Value& status )
	{
		// While restarting, the old daemon's last answers do not change the state.
		if ( restarting_ )
		{
			return;
		}
		paused_ = status["paused"].asBool();
		state_->setText( paused_ ? coloured( amber, tr( "Paused" ) ) : coloured( green, tr( "Scanning" ) ) );
		pause_->setText( paused_ ? tr( "Resume scanning" ) : tr( "Pause scanning" ) );
		pause_->setProperty( "primary", paused_ );
		pause_->style()->unpolish( pause_ );
		pause_->style()->polish( pause_ );

		const auto lookups = status["lookups"].asInt();
		dictionaries_value_->setText( QString::number( status["dictionaries"].asInt() ) );
		lookups_value_->setText( QLocale().toString( static_cast<qlonglong>( lookups ) ) );
		speed_value_->setText( lookups > 0 ? QStringLiteral( "%1 µs" ).arg( status["average_lookup_us"].asDouble(), 0, 'f', 1 ) : QStringLiteral( "–" ) );
		// "at-spi + OCR (PaddleOCR: Japanese)": what it is made of can be a long list, which has room under the tiles.
		const QString capture = qs( json::bothIn( status, "capture" ) );
		const auto    made_of = capture.indexOf( QStringLiteral( " (" ) );
		capture_value_->setText( capture.left( made_of ).toHtmlEscaped() );
		// The reason is in the health report; from here it is a link there rather than the whole explanation.
		const bool ailing = !status["capture_problem"].asString().empty();
		capture_caption_->setText( ailing ? QStringLiteral( "%1 · <a href=\"health\">%2</a>" ).arg( tr( "Text capture" ), tr( "See Health" ) ) : tr( "Text capture" ) );
		const bool  elevated = status["administrator"].asBool();
		QStringList running{ tr( "Version %1" ).arg( qs( status["version"].asString() ) ), tr( "process %1" ).arg( status["pid"].asInt() ) };
		if ( elevated )
		{
			running << tr( "as administrator" );
		}
		running << qs( status["backend"].asString() ) << tr( "scale %1×" ).arg( status["scale"].asDouble(), 0, 'g', 3 );
		if ( made_of >= 0 && capture.endsWith( QLatin1Char( ')' ) ) )
		{
			running << capture.sliced( made_of + 2 ).chopped( 1 );
		}
		details_->setText( running.join( QStringLiteral( " · " ) ) );
		// Daemons before 1.3.4 do not say.
		if ( administrator_ != nullptr && !administrator_busy_ && status["run_as_administrator"].isBool() )
		{
			const QSignalBlocker blocker( administrator_ );
			administrator_->setChecked( status["run_as_administrator"].asBool() );
			administrator_->setEnabled( true );
			administrator_note_->setText( administratorNote( administrator_->isChecked(), elevated ) );
		}
	}

	void OverviewPage::setRunAsAdministrator( bool on )
	{
		if ( administrator_busy_ )
		{
			return;
		}
		administrator_busy_ = true;
		administrator_->setEnabled( false );
		administrator_note_->setText( on ? tr( "Windows asks for permission…" ) : tr( "Turning it off…" ) );
		administrator::set( this, on, [this, on]( const QString& error ) {
			administrator_busy_ = false;
			administrator_->setEnabled( true );
			if ( !error.isEmpty() )
			{
				const QSignalBlocker blocker( administrator_ );
				administrator_->setChecked( !on );
				administrator_note_->setText( coloured( red, error.toHtmlEscaped() ) );
				return;
			}
			// The daemon keeps the rights it started with: the one that takes over from it starts as now set up.
			administrator_note_->setText( on ? tr( "Turned on. Lexiglance is restarting as administrator…" ) : tr( "Turned off. Lexiglance is restarting without administrator rights…" ) );
			restart();
		} );
	}

	// What the daemon says while the page is open: the trigger going down, a lookup made, how far the health check has
	// come, and what makes the check worth running again.
	void OverviewPage::onDaemonEvent( std::string_view name, const json::Value& params )
	{
		if ( name == "trigger.changed" )
		{
			setTrigger( params["held"].asBool() );
		}
		else if ( name == "health.progress" )
		{
			if ( checking_ )
			{
				health_summary_->setText( tr( "%1 (%2 of %3)" ).arg( qs( json::bothIn( params, "checking" ) ) ).arg( params["done"].asInt() ).arg( params["total"].asInt() ) );
			}
		}
		else if ( name == "capture.result" )
		{
			const bool found = params["found"].asBool();
			saw_lookup_      = true;
			last_capture_->setText( tr( "Last lookup: %1" ).arg( coloured( found ? green : amber, qs( json::bothIn( params, "summary" ) ).toHtmlEscaped() ) + " " + coloured( grey, "(" + qs( json::bothIn( params, "where" ) ).toHtmlEscaped() + ")" ) ) );
		}
		// What the health depends on changed: checked again once it settles, or when the page is next shown.
		else if ( name == "dictionaries.changed" || name == "config.changed" || name == "status.changed" )
		{
			if ( isVisible() )
			{
				health_timer_->start();
			}
			else
			{
				health_stale_ = true;
			}
		}
	}

	void OverviewPage::checkHealth( bool interactive )
	{
		// While a fix is being carried out the summary says what is happening; checking again would talk over it.
		if ( checking_ || fixing_ )
		{
			return;
		}
		if ( !client().connected() )
		{
			showChecks( localChecks() );
			return;
		}
		checking_ = true;
		check_->setEnabled( false );
		health_summary_->setText( tr( "Checking…" ) );
		client().call(
				"health",
				interactive ? R"({"interactive":true})" : "{}",
				[this]( const json::Value* result, const QString& error ) {
					checking_ = false;
					check_->setEnabled( true );
					if ( result == nullptr )
					{
						auto checks = localChecks();
						checks.insert( checks.begin(), { .id = "health", .title = text::both( "Health check" ), .status = health::Severity::Error, .detail = text::both( "Lexiglance didn't answer the health check ({}).", ss( error ) ), .fix = "restart" } );
						showChecks( checks );
						return;
					}
					auto checks = health::read( *result );
					// Allowed since this daemon started (macOS's own Quit & Reopen restarts only this window): a new one gets
					// it. Once a run, in case the daemon was started some other way.
					// A simulated one only looks like it (developer mode): the restart would end the simulation.
					if ( !privacy_restart_ && std::ranges::any_of( checks, []( const health::Check& check ) { return !check.simulated && privacyAllowed( check.fix ); } ) )
					{
						privacy_restart_ = true;
						restart();
						return;
					}
					if ( lexiglance::channel != "stable" && !applicationMemory().value( QStringLiteral( "setup/completed" ) ).toBool() )
					{
						checks.push_back(
								{ .id     = "setup",
								  .title  = text::both( "First-run setup" ),
								  .status = health::Severity::Info,
								  .detail = text::both( "The first-run setup is not finished. Open Help to run it again." ) }
						);
					}
					if ( !QFileInfo( qs( paths::stateDir().string() ) ).isWritable() )
					{
						checks.push_back(
								{ .id     = "application-log",
								  .title  = text::both( "Settings window log" ),
								  .status = health::Severity::Warning,
								  .detail = text::both( "The settings window can't write its log to {}.", paths::stateDir().string() ) }
						);
					}
					showChecks( checks );
				},
				30000
		);
	}

	std::vector<health::Check> OverviewPage::localChecks()
	{
		std::vector<health::Check> checks;
		const QString              program = daemonExecutable();
		if ( !QFileInfo( program ).isExecutable() && QStandardPaths::findExecutable( program ).isEmpty() )
		{
			checks.push_back(
					{ .id     = "program",
					  .title  = text::both( "Daemon program" ),
					  .status = health::Severity::Error,
					  .detail = text::both( "The program lexiglanced was not found next to the settings window's program or on PATH ({}).", ss( program ) ) }
			);
		}
		// This home's daemon is the one holding its lock, whose file names it; other homes' daemons are not this window's.
		QFile     lock( qs( ( paths::runtimeDir() / "daemon.lock" ).string() ) );
		const int pid = lock.open( QIODevice::ReadOnly ) ? lock.readAll().trimmed().toInt() : 0;
		if ( !process::isRunning( pid, "lexiglanced" ) )
		{
			checks.push_back( { .id = "daemon", .title = "Lexiglance", .status = health::Severity::Error, .detail = text::both( "Lexiglance isn't running, so nothing is looked up." ), .fix = "restart" } );
		}
		else
		{
			checks.push_back(
					{ .id     = "daemon",
					  .title  = "Lexiglance",
					  .status = health::Severity::Error,
					  .detail = text::both( "Lexiglance is running (process {}) but doesn't answer. Restart ends it and starts a new one.", pid ),
					  .fix    = "restart" }
			);
		}
		const QStringList problems = logProblems( 3 );
		if ( !problems.isEmpty() )
		{
			checks.push_back( { .id = "log", .title = text::both( "Lexiglance log" ), .status = health::Severity::Info, .detail = ss( problems.join( QLatin1Char( '\n' ) ) ) } );
		}
		if ( lexiglance::channel != "stable" && !applicationMemory().value( QStringLiteral( "setup/completed" ) ).toBool() )
		{
			checks.push_back(
					{ .id     = "setup",
					  .title  = text::both( "First-run setup" ),
					  .status = health::Severity::Info,
					  .detail = text::both( "The first-run setup is not finished. Open Help to run it again." ) }
			);
		}
		if ( !QDir( qs( paths::cacheDir().string() ) ).mkpath( QStringLiteral( "." ) ) || !QFileInfo( qs( paths::cacheDir().string() ) ).isWritable() )
		{
			checks.push_back(
					{ .id     = "cache",
					  .title  = text::both( "Download cache" ),
					  .status = health::Severity::Warning,
					  .detail = text::both( "Can't save downloads to {}.", paths::cacheDir().string() ) }
			);
		}
		return checks;
	}

	void OverviewPage::showChecks( const std::vector<health::Check>& checks )
	{
		checks_ = checks;
		while ( QLayoutItem* item = health_rows_->takeAt( 0 ) )
		{
			delete item->widget();
			delete item;
		}

		int errors   = 0;
		int warnings = 0;
		int passed   = 0;
		int fixable  = 0;
		for ( const auto& check : checks )
		{
			errors += check.status == health::Severity::Error ? 1 : 0;
			warnings += check.status == health::Severity::Warning ? 1 : 0;
			passed += check.status == health::Severity::Ok ? 1 : 0;
			fixable += check.status != health::Severity::Ok && automatic( qs( check.fix ) ) ? 1 : 0;
			// The last lookup has a line of its own above, kept current as lookups happen, so it gets no row as well.
			// Until one happens while this window is open, that line is what the daemon remembers.
			if ( check.id == "last-capture" )
			{
				if ( !saw_lookup_ )
				{
					last_capture_->setText( tr( "Last lookup: %1" ).arg( qs( check.detail ).toHtmlEscaped() ) );
				}
				continue;
			}
			if ( check.status == health::Severity::Ok && !show_passed_->isChecked() )
			{
				continue;
			}

			auto* row    = new QFrame();
			auto* layout = new QHBoxLayout( row );
			row->setObjectName( QStringLiteral( "healthRow" ) );
			layout->setContentsMargins( 10, 6, 10, 6 );
			const Mark mark = markOf( check.status );
			auto*      icon = new QLabel( mark.symbol );
			icon->setStyleSheet( QStringLiteral( "QLabel { color: %1; font-weight: 700; }" ).arg( mark.colour ) );
			icon->setFixedWidth( 18 );
			icon->setAlignment( Qt::AlignTop | Qt::AlignHCenter );
			layout->addWidget( icon, 0, Qt::AlignTop );
			auto* text = new QLabel( QStringLiteral( "<b>%1</b><br>%2" ).arg( qs( check.title ).toHtmlEscaped(), withLinks( qs( check.detail ).toHtmlEscaped() ).replace( QLatin1Char( '\n' ), QStringLiteral( "<br>" ) ) ) );
			text->setWordWrap( true );
			// Details name where to download what is missing; TextBrowserInteraction keeps the text selectable too.
			text->setTextInteractionFlags( Qt::TextBrowserInteraction );
			text->setOpenExternalLinks( true );
			layout->addWidget( text, 1 );
			if ( !check.fix.empty() )
			{
				const QString action = qs( check.fix );
				auto*         button = new QPushButton( fixLabel( action, client().connected() ) );
				connect( button, &QPushButton::clicked, this, [this, action] { fix( action ); } );
				layout->addWidget( button, 0, Qt::AlignVCenter );
			}
			health_rows_->addWidget( row );
		}

		QString summary;
		if ( errors > 0 )
		{
			summary = coloured( red, "<b>✕ " + tr( "Problems: %1" ).arg( errors ) + "</b>" );
		}
		else if ( warnings > 0 )
		{
			summary = coloured( amber, "<b>▲ " + tr( "Warnings: %1" ).arg( warnings ) + "</b>" );
		}
		else if ( !checks.empty() )
		{
			summary = coloured( green, "<b>✓ " + tr( "Everything works" ) + "</b>" );
		}
		if ( passed > 0 )
		{
			summary += " " + coloured( grey, QStringLiteral( "· %1 · %2" ).arg( tr( "Checks passed: %1" ).arg( passed ), QDateTime::currentDateTime().toString( QStringLiteral( "HH:mm:ss" ) ) ) );
		}
		health_summary_->setText( summary );
		fix_all_->setVisible( fixable > 0 );
		fix_all_->setEnabled( !fixing_ );
		fix_all_->setText( tr( "Fix problems (%1)" ).arg( fixable ) );
		show_passed_->setVisible( passed > 0 );
		show_passed_->setText( tr( "Show passed checks (%1)" ).arg( passed ) );
	}

	void OverviewPage::fix( const QString& action )
	{
		log::info( "health: fixing \"{}\"", ss( action ) );
		const auto recheck = [this] { QTimer::singleShot( 2000, this, [this] { checkHealth( true ); } ); };
		if ( action == QStringLiteral( "restart" ) )
		{
			restart();
		}
		else if ( action == QStringLiteral( "resume" ) )
		{
			client().call( "scan.pause", R"({"paused":false})", [recheck]( const json::Value*, const QString& ) { recheck(); } );
		}
		else if ( action == QStringLiteral( "quit-others" ) )
		{
			quitOthers();
		}
		else if ( action == QStringLiteral( "enable-ocr" ) )
		{
			settings().config().scan.ocr = config::OcrMode::Fallback;
			settings().commit();
			recheck();
		}
		else if ( action == QStringLiteral( "enable-accessibility" ) )
		{
			settings().config().scan.accessibility = true;
			settings().commit();
			recheck();
		}
		else if ( action == QStringLiteral( "install-vcredist" ) )
		{
			installRuntime();
		}
		else if ( action == QStringLiteral( "download-translation" ) )
		{
			downloadTranslation( translation_install::wanted( lang::enabledLanguages( settings().config().disabled_languages ), settings().config().translation ), recheck );
		}
		else if ( action == QStringLiteral( "update-translation" ) )
		{
			downloadTranslation( translation_install::outdated( lang::enabledLanguages( settings().config().disabled_languages ), settings().config().translation ), recheck );
		}
		else if ( action == QStringLiteral( "run-as-administrator" ) && administrator_ != nullptr )
		{
			motion::reveal( scroll_, administrator_ );
			// Set up already, but not running so: set up again.
			if ( administrator_->isChecked() )
			{
				setRunAsAdministrator( true );
			}
			else
			{
				administrator_->setChecked( true );
			}
		}
		else if ( action.startsWith( QStringLiteral( "open-" ) ) && !openPrivacySettings( action ) )
		{
			showPage( action.mid( 5 ) );
		}
	}

	void OverviewPage::fixAll()
	{
		if ( fixing_ || restarting_ )
		{
			return;
		}
		QStringList actions;
		for ( const auto& check : checks_ )
		{
			const QString action = qs( check.fix );
			if ( check.status != health::Severity::Ok && automatic( action ) && !actions.contains( action ) )
			{
				actions.append( action );
			}
		}
		if ( actions.isEmpty() )
		{
			return;
		}
		fixing_ = true;
		fix_all_->setEnabled( false );
		log::info( "health: fixing {} problem(s) ({})", actions.size(), ss( actions.join( QStringLiteral( ", " ) ) ) );

		// Settings first: they are what a daemon started further down reads.
		bool changed = false;
		if ( actions.contains( QStringLiteral( "enable-ocr" ) ) )
		{
			settings().config().scan.ocr = config::OcrMode::Fallback;
			changed                      = true;
		}
		if ( actions.contains( QStringLiteral( "enable-accessibility" ) ) )
		{
			settings().config().scan.accessibility = true;
			changed                                = true;
		}
		if ( changed )
		{
			settings().commit();
		}
		if ( actions.contains( QStringLiteral( "resume" ) ) )
		{
			client().call( "scan.pause", R"({"paused":false})" );
		}
		if ( actions.contains( QStringLiteral( "quit-others" ) ) )
		{
			quitOthers();
		}
		// Installing the runtime ends in a restart of its own, which is what anything else that asked for one wanted.
		if ( actions.contains( QStringLiteral( "install-vcredist" ) ) )
		{
			installRuntime();
			return;
		}
		// A download takes a while: the rest is done once it is.
		if ( actions.contains( QStringLiteral( "download-translation" ) ) )
		{
			downloadTranslation( translation_install::wanted( lang::enabledLanguages( settings().config().disabled_languages ), settings().config().translation ), [this, restart_after = actions.contains( QStringLiteral( "restart" ) )] {
				fixing_ = false;
				if ( restart_after )
				{
					restart();
					return;
				}
				QTimer::singleShot( 2000, this, [this] { checkHealth( true ); } );
			} );
			return;
		}
		fixing_ = false;
		if ( actions.contains( QStringLiteral( "restart" ) ) )
		{
			restart();
			return;
		}
		// The daemon needs a moment to act on what changed before checking again says anything.
		QTimer::singleShot( 2000, this, [this] { checkHealth( true ); } );
	}

	void OverviewPage::downloadTranslation( std::vector<translation_install::Wanted> models, std::function<void()> then )
	{
		if ( translation_ == nullptr )
		{
			translation_ = new translation_install::Installer( &client(), this );
		}
		fixing_ = true;
		fix_all_->setEnabled( false );
		health_progress_->show();
		health_summary_->setText( tr( "Downloading the translation models…" ) );
		translation_->install(
				std::move( models ),
				false,
				[this]( qint64 received, qint64 total ) { showProgress( health_progress_, received, total ); },
				[this, then = std::move( then )]( const QString& error ) {
					health_progress_->hide();
					fixing_ = false;
					fix_all_->setEnabled( true );
					if ( !error.isEmpty() )
					{
						health_summary_->setText( coloured( red, tr( "Download failed: %1" ).arg( error.toHtmlEscaped() ) ) );
						return;
					}
					if ( then )
					{
						then();
					}
				}
		);
	}

	void OverviewPage::installRuntime()
	{
		// Installed by hand in the meantime: then only the daemon has yet to be started on it.
		if ( vcredist::missing().isEmpty() )
		{
			fixing_ = false;
			restart();
			return;
		}
		const auto failed = [this]( const QString& reason ) {
			health_progress_->hide();
			check_->setEnabled( true );
			fixing_ = false;
			fix_all_->setEnabled( true );
			health_summary_->setText( coloured( red, tr( "Not installed: %1" ).arg( reason.toHtmlEscaped() ) ) );
		};
		fixing_ = true;
		fix_all_->setEnabled( false );
		check_->setEnabled( false );
		health_summary_->setText( tr( "Downloading the Microsoft Visual C++ Redistributable…" ) );
		health_progress_->show();
		const QString installer = vcredist::installerPath();
		downloader_->download(
				vcredist::url(),
				installer,
				[this]( qint64 received, qint64 total ) { showProgress( health_progress_, received, total ); },
				[this, installer, failed]( const QString& error ) {
					health_progress_->hide();
					if ( !error.isEmpty() )
					{
						failed( error );
						return;
					}
					health_summary_->setText( tr( "Installing the Microsoft Visual C++ Redistributable. Windows asks for permission." ) );
					vcredist::install( this, installer, [this, failed]( const QString& problem ) {
						if ( !problem.isEmpty() )
						{
							failed( problem );
							return;
						}
						// Windows lets a program find the new libraries only as it starts, so the daemon starts again.
						health_summary_->setText( tr( "The Visual C++ Redistributable is installed. Restarting Lexiglance…" ) );
						check_->setEnabled( true );
						fixing_ = false;
						restart();
					} );
				}
		);
	}

	void OverviewPage::quitOthers()
	{
		const auto own = client().connected() ? client().daemonPid() : 0;
		if ( own == 0 )
		{
			return;
		}
		// Listed now, so that a restart of this copy's daemon meanwhile is not taken for another one. The settings windows
		// go first, as an open one can start its daemon again.
		std::vector<std::pair<std::string_view, int>> others;
		for ( const std::string_view name : { "lexiglance", "lexiglanced" } )
		{
			for ( const int pid : process::othersNamed( name ) )
			{
				if ( pid != own )
				{
					others.emplace_back( name, pid );
				}
			}
		}
		auto* worker = QThread::create( [others = std::move( others )] {
			for ( const auto& [name, pid] : others )
			{
				// Time to finish what it writes.
				if ( !process::terminate( pid, name, std::chrono::seconds( 8 ) ) )
				{
					log::warn( "health: cannot end the other copy {} (pid {})", name, pid );
				}
			}
		} );
		connect( worker, &QThread::finished, worker, &QObject::deleteLater );
		connect( worker, &QThread::finished, this, [this] { checkHealth( true ); } );
		worker->start();
	}

	void OverviewPage::restart()
	{
		if ( restarting_ )
		{
			return;
		}
		restarting_      = true;
		restart_from_    = client().connected() ? client().daemonPid() : 0;
		restart_started_ = QDateTime::currentMSecsSinceEpoch();
		restart_->setEnabled( false );
		state_->setText( coloured( amber, tr( "Restarting…" ) ) );
		details_->setText( tr( "Restarting: a new Lexiglance is taking over from the running one." ) );
		if ( !client().startDaemon( true ) )
		{
			finishRestart( false, tr( "Couldn't start Lexiglance (%1)." ).arg( daemonExecutable() ) );
			return;
		}
		restart_timer_->start();
	}

	void OverviewPage::finishRestart( bool ok, const QString& message )
	{
		if ( ok )
		{
			log::info( "{}", text::english( ss( message ) ) );
		}
		else
		{
			log::warn( "restart failed: {}", text::english( ss( message ) ) );
		}
		restarting_ = false;
		restart_timer_->stop();
		restart_->setEnabled( true );
		details_->setText( message );
		if ( ok )
		{
			QTimer::singleShot( 800, this, [this] { checkHealth( true ); } );
			return;
		}
		state_->setText( coloured( red, tr( "Restart failed" ) ) );
		showChecks( localChecks() );
	}

} // namespace lexiglance::gui
