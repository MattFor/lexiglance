#include "ScanningPage.h"

#include "DaemonClient.h"
#include "Settings.h"

#include <lexiglance/language/Language.h>
#include <lexiglance/config/Keys.h>
#include <lexiglance/core/Glob.h>

#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>

namespace lexiglance::gui
{

	namespace
	{

		QSpinBox* spin( int min, int max, const QString& suffix )
		{
			auto* box = new QSpinBox();
			box->setRange( min, max );
			box->setSuffix( suffix );
			return box;
		}

		config::SelectionMode selectionAt( int index )
		{
			switch ( index )
			{
				case 1:
					return config::SelectionMode::Always;
				case 2:
					return config::SelectionMode::WithTrigger;
				default:
					return config::SelectionMode::Off;
			}
		}

		int selectionIndex( config::SelectionMode mode )
		{
			switch ( mode )
			{
				case config::SelectionMode::Always:
					return 1;
				case config::SelectionMode::WithTrigger:
					return 2;
				case config::SelectionMode::Off:
					break;
			}
			return 0;
		}

		QLabel* note( const QString& text )
		{
			auto* label = new QLabel( text );
			label->setWordWrap( true );
			label->setEnabled( false );
			return label;
		}

		// A length key: none, or a key held with the trigger that is not one of its own, the sentence key, the other
		// length key or a mouse button (the same rule as config::lengthKeys).
		void fillLengthKey( QComboBox* combo, const std::string& current, const config::KeyChord& taken )
		{
			const QSignalBlocker blocker( combo );
			const auto           chosen = config::parseKey( current );
			combo->clear();
			combo->addItem( QStringLiteral( "None" ), QString() );
			for ( const std::string_view name : config::keyNames() )
			{
				const auto group = config::parseKey( name );
				if ( !group || group->empty() || std::ranges::any_of( *group, config::isMouseButton ) || config::extraKey( name, taken ).empty() )
				{
					continue;
				}
				// Kept by its canonical name when it is one key ("Shift_R").
				combo->addItem( qs( config::displayName( name ) ), qs( group->size() == 1 ? config::keyName( group->front() ) : name ) );
				if ( chosen && *chosen == *group )
				{
					combo->setCurrentIndex( combo->count() - 1 );
				}
			}
		}

	} // namespace

	ScanningPage::ScanningPage( const Context& context, QWidget* parent ) :
		Page( context, parent ),
		record_( new QPushButton( QIcon::fromTheme( QStringLiteral( "media-record" ) ), QStringLiteral( "Record..." ) ) ),
		record_hint_( new QLabel() ),
		length_( spin( 1, 64, QStringLiteral( " characters" ) ) ),
		delay_( spin( 0, 500, QStringLiteral( " ms" ) ) ),
		threshold_( spin( 0, 50, QStringLiteral( " px" ) ) ),
		hide_empty_( new QCheckBox( QStringLiteral( "Hide the popup when nothing is found under the pointer" ) ) ),
		kanji_( new QCheckBox( QStringLiteral( "Show kanji information when no word matches" ) ) ),
		highlight_( new QCheckBox( QStringLiteral( "Highlight the matched text" ) ) ),
		accessibility_( new QCheckBox( QStringLiteral( "Ask applications to expose their text (accessibility bus)" ) ) ),
		known_languages_( new QCheckBox( QStringLiteral( "Only look up text in a supported language (no popups for English interface text)" ) ) ),
		preferred_( new QComboBox() ),
		wheel_( new QCheckBox( QStringLiteral( "Scroll wheel selects more or fewer characters while you hold the trigger" ) ) ),
		wheel_lock_( new QCheckBox( QStringLiteral( "Stop the window underneath from scrolling too (uses a mouse hook some anti-cheats dislike)" ) ) ),
		longer_( new QComboBox() ),
		shorter_( new QComboBox() ),
		selection_( new QComboBox() ),
		ignored_( new QPlainTextEdit() ),
		add_window_( new QPushButton() ),
		ocr_( new OcrGroup( context ) )
	{
		auto* scroll  = new QScrollArea();
		auto* content = new QWidget();
		auto* layout  = new QVBoxLayout( content );
		layout->setContentsMargins( 24, 20, 24, 20 );
		layout->setSpacing( 14 );

		// There the keys come from GNOME's global shortcuts and native windows from its screen sharing.
		const bool gnome_wayland = qEnvironmentVariableIsSet( "WAYLAND_DISPLAY" ) && qEnvironmentVariable( "XDG_CURRENT_DESKTOP" ).contains( QStringLiteral( "GNOME" ) );
		auto*      trigger_box   = new QGroupBox( QStringLiteral( "Trigger" ) );
		auto*      trigger       = new QVBoxLayout( trigger_box );
		trigger->addWidget( note(
				gnome_wayland ? QStringLiteral(
										"Hold these keys together and point at text to look it up. On Wayland they are a GNOME shortcut: the last key of the "
										"chord no longer reaches other applications, and over native Wayland windows a chord of modifier keys is a switch, "
										"pressed once to start and again to stop. Check health on the Overview page says whether this GNOME has such "
										"shortcuts."
								)
				              : QStringLiteral(
										"Hold these keys together and point at text to look it up. Lexiglance only watches the keys: other applications and "
										"games still get every key press."
								)
		) );
		auto* row = new QHBoxLayout();
		for ( std::size_t i = 0; i < keys_.size(); ++i )
		{
			auto* combo = new QComboBox();
			combo->setEditable( true );
			combo->addItem( i == 0 ? QString() : QStringLiteral( "(none)" ) );
			for ( const auto name : config::keyNames() )
			{
				combo->addItem( qs( name ) );
			}
			combo->setMinimumWidth( 130 );
			keys_[i] = combo;
			if ( i > 0 )
			{
				row->addWidget( new QLabel( QStringLiteral( "+" ) ) );
			}
			row->addWidget( combo );
			connect( combo, &QComboBox::currentTextChanged, this, [this] { storeTrigger(); } );
		}
		row->addSpacing( 12 );
		row->addWidget( record_ );
		row->addStretch( 1 );
		trigger->addLayout( row );
		record_hint_->setEnabled( false );
		record_hint_->setTextFormat( Qt::PlainText );
		trigger->addWidget( record_hint_ );
		layout->addWidget( trigger_box );

		auto* behaviour_box = new QGroupBox( QStringLiteral( "Behaviour" ) );
		auto* form          = new QFormLayout( behaviour_box );
		form->addRow( QStringLiteral( "Scan length" ), length_ );
		form->addRow( QStringLiteral( "Rescan interval" ), delay_ );
		form->addRow( QStringLiteral( "Movement threshold" ), threshold_ );
#if defined( Q_OS_WIN ) || defined( Q_OS_MACOS )
		// Windows and macOS have no selection of their own; text hookers copy what they read to the clipboard.
		selection_->addItems( { QStringLiteral( "Off" ), QStringLiteral( "Whenever text is copied" ), QStringLiteral( "When text is copied while the trigger is held" ) } );
		form->addRow( QStringLiteral( "Look up copied text" ), selection_ );
#else
		selection_->addItems( { QStringLiteral( "Off" ), QStringLiteral( "Whenever text is selected" ), QStringLiteral( "When text is selected while the trigger is held" ) } );
		form->addRow( QStringLiteral( "Look up selections" ), selection_ );
#endif
		form->addRow( hide_empty_ );
		form->addRow( kanji_ );
		form->addRow( highlight_ );
		form->addRow( accessibility_ );
		// Fewer languages to tell apart make lookups and OCR faster.
		auto* languages_col = new QVBoxLayout();
		languages_col->setContentsMargins( 0, 0, 0, 0 );
		languages_col->setSpacing( 4 );
		auto* languages_row = new QHBoxLayout();
		for ( const lang::Language* language : lang::languages() )
		{
			auto* box = new QCheckBox( qs( language->name() ) );
			box->setToolTip( QStringLiteral( "Look up words in %1. Turn off languages you don't read to make lookups and OCR faster." ).arg( qs( language->name() ) ) );
			language_boxes_.emplace_back( box, std::string( language->code() ) );
			languages_row->addWidget( box );
		}
		languages_row->addStretch( 1 );
		languages_col->addLayout( languages_row );
		languages_col->addWidget( note( QStringLiteral( "At least one language must stay on." ) ) );
		form->addRow( QStringLiteral( "Languages" ), languages_col );
		preferred_->setToolTip( QStringLiteral( "Used when several languages share a script (for example Russian and Ukrainian), and as a fallback." ) );
		form->addRow( QStringLiteral( "Preferred language" ), preferred_ );
		form->addRow( known_languages_ );
		form->addRow( wheel_ );
		form->addRow( wheel_lock_ );
		auto* length_row  = new QWidget();
		auto* length_keys = new QHBoxLayout( length_row );
		length_keys->setContentsMargins( 0, 0, 0, 0 );
		longer_->setMinimumWidth( 130 );
		shorter_->setMinimumWidth( 130 );
		length_keys->addWidget( new QLabel( QStringLiteral( "Longer" ) ) );
		length_keys->addWidget( longer_ );
		length_keys->addSpacing( 12 );
		length_keys->addWidget( new QLabel( QStringLiteral( "Shorter" ) ) );
		length_keys->addWidget( shorter_ );
		length_keys->addStretch( 1 );
		length_row->setToolTip( QStringLiteral(
				"Each press makes the looked-up text one character longer or shorter, as the wheel does. Lexiglance only watches "
				"these keys, so the window underneath gets them too: the defaults type nothing and games leave them unbound."
		) );
		form->addRow( QStringLiteral( "Length keys (with the trigger)" ), length_row );
#ifdef Q_OS_WIN
		// Windows applications answer UI Automation without being asked.
		form->setRowVisible( accessibility_, false );
		form->addRow( note( QStringLiteral(
				"Office, browsers, Qt, WPF and WinUI applications and consoles expose their text through UI Automation; OCR reads "
				"everything else. Looking up copied text works with text hookers such as Textractor."
		) ) );
#elifdef Q_OS_MACOS
		// The Accessibility permission decides whether applications are asked, not a setting.
		form->setRowVisible( accessibility_, false );
		form->addRow( note( QStringLiteral(
				"AppKit applications, Safari and other WebKit views, Chromium, Electron and Qt applications expose their text "
				"through Accessibility; OCR reads everything else. Looking up copied text works in every application. Stopping the "
				"window underneath from scrolling needs the Accessibility permission too."
		) ) );
#else
		// X11 grabs the two wheel buttons regardless. Native windows on GNOME and KDE Wayland are out of its reach: there a
		// window of ours covers them while the popup is open, which also eats a click. On a real X server the box asks for
		// the best-effort reset against smooth scrolling. Elsewhere nothing: the Hyprland backend keeps the wheel itself,
		// and the reset was not measured under XWayland.
		const bool kde_wayland = qEnvironmentVariableIsSet( "WAYLAND_DISPLAY" ) && qEnvironmentVariable( "XDG_CURRENT_DESKTOP" ).contains( QStringLiteral( "KDE" ) );
		if ( gnome_wayland || kde_wayland )
		{
			wheel_lock_->setText( QStringLiteral( "Stop the window underneath from scrolling too (a click outside the popup then only closes it)" ) );
		}
		else
		{
			wheel_lock_->setText( QStringLiteral( "Try to stop games from scrolling too (best effort)" ) );
			wheel_lock_->setToolTip( QStringLiteral(
					"Some games, CS2 among them, read the wheel before Lexiglance can keep it. With this on, the window under the "
					"pointer is told that the pointer left it and came back, and it then drops the turn. A fast turn can still get "
					"through, and the window can miss one scroll of its own after each lookup. The length keys always work."
			) );
		}
		form->setRowVisible( wheel_lock_, gnome_wayland || kde_wayland || qEnvironmentVariableIsEmpty( "WAYLAND_DISPLAY" ) );
		// Keys reach Lexiglance there through GNOME's shortcuts, and none is made for these.
		form->setRowVisible( length_row, !gnome_wayland );
		form->addRow( note( QStringLiteral(
				"GTK, Qt, Firefox and LibreOffice expose their text on their own. Chromium-based browsers and Electron apps need "
				"--force-renderer-accessibility. Looking up selections works everywhere, including terminals."
		) ) );
#endif
		layout->addWidget( behaviour_box );
		layout->addWidget( ocr_ );

		auto* ignore_box = new QGroupBox( QStringLiteral( "Ignored windows" ) );
		auto* ignore     = new QVBoxLayout( ignore_box );
		ignore->addWidget( note( QStringLiteral(
				"One pattern per line, matched against the window class (name.Class, * and ? allowed), for example steam_app_*. "
				"Lexiglance does nothing at all while such a window is under the pointer."
		) ) );
		ignored_->setPlaceholderText( QStringLiteral( "steam_app_*" ) );
		ignored_->setMaximumHeight( 110 );
		ignore->addWidget( ignored_ );
		// Window classes are hard to find out: the window of the latest lookup is a click away.
		add_window_->hide();
		auto* add_row = new QHBoxLayout();
		add_row->addWidget( add_window_ );
		add_row->addStretch( 1 );
		ignore->addLayout( add_row );
		layout->addWidget( ignore_box );
		connect( add_window_, &QPushButton::clicked, this, [this] { ignored_->appendPlainText( last_window_ ); } );
		client().onEvent( [this]( std::string_view name, const json::Value& params ) {
			if ( const QString window = qs( params["window"].asString() ); name == "capture.result" && !window.isEmpty() && window != last_window_ )
			{
				last_window_ = window;
				updateAddWindow();
			}
		} );

		auto* reset_row = new QHBoxLayout();
		auto* reset     = new QPushButton( QStringLiteral( "Reset to defaults..." ) );
		reset->setToolTip( QStringLiteral( "Resets the trigger, the scanning options and the OCR settings. Downloaded OCR models stay." ) );
		reset_row->addStretch( 1 );
		reset_row->addWidget( reset );
		layout->addLayout( reset_row );
		connect( reset, &QPushButton::clicked, this, [this] {
			if ( !confirm( this, QStringLiteral( "Reset scanning" ), QStringLiteral( "The trigger, the scanning options and the OCR settings go back to their defaults. Downloaded OCR models stay." ), QStringLiteral( "Reset" ) ) )
			{
				return;
			}
			auto config = settings().config();
			config.scan = config::ScanSettings{};
			settings().replace( std::move( config ) );
		} );
		layout->addStretch( 1 );

		scroll->setWidget( content );
		scroll->setWidgetResizable( true );
		scroll->setFrameShape( QFrame::NoFrame );
		auto* outer = new QVBoxLayout( this );
		outer->setContentsMargins( 0, 0, 0, 0 );
		outer->addWidget( scroll );

		const auto commit = [this] {
			if ( !loading_ )
			{
				settings().commit();
			}
		};
		connect( length_, &QSpinBox::valueChanged, this, [this, commit]( int v ) {
			settings().config().scan.max_length = v;
			commit();
		} );
		connect( delay_, &QSpinBox::valueChanged, this, [this, commit]( int v ) {
			settings().config().scan.delay_ms = v;
			commit();
		} );
		connect( threshold_, &QSpinBox::valueChanged, this, [this, commit]( int v ) {
			settings().config().scan.move_threshold = v;
			commit();
		} );
		connect( hide_empty_, &QCheckBox::toggled, this, [this, commit]( bool v ) {
			settings().config().scan.hide_on_no_result = v;
			commit();
		} );
		connect( kanji_, &QCheckBox::toggled, this, [this, commit]( bool v ) {
			settings().config().scan.search_kanji = v;
			commit();
		} );
		connect( highlight_, &QCheckBox::toggled, this, [this, commit]( bool v ) {
			settings().config().scan.highlight = v;
			commit();
		} );
		for ( const auto& [box, code] : language_boxes_ )
		{
			connect( box, &QCheckBox::toggled, this, [this, commit, code]( bool on ) {
				auto& disabled = settings().config().disabled_languages;
				std::erase( disabled, code );
				if ( !on )
				{
					disabled.push_back( code );
				}
				updateLanguages();
				commit();
			} );
		}
		connect( preferred_, &QComboBox::currentIndexChanged, this, [this, commit]( int ) {
			if ( loading_ )
			{
				return;
			}
			const QString code = preferred_->currentData().toString();
			if ( !code.isEmpty() )
			{
				settings().config().language = ss( code );
				commit();
			}
		} );
		connect( known_languages_, &QCheckBox::toggled, this, [this, commit]( bool v ) {
			settings().config().scan.known_languages_only = v;
			commit();
		} );
		connect( wheel_, &QCheckBox::toggled, this, [this, commit]( bool v ) {
			settings().config().scan.wheel_length = v;
			wheel_lock_->setEnabled( v );
			commit();
		} );
		connect( wheel_lock_, &QCheckBox::toggled, this, [this, commit]( bool v ) {
			settings().config().scan.wheel_lock = v;
			commit();
		} );
		for ( QComboBox* combo : { longer_, shorter_ } )
		{
			// Queued: the lists are filled again, the one that sent the signal too.
			connect(
					combo,
					&QComboBox::currentIndexChanged,
					this,
					[this, commit, combo] {
						auto& scan                                                = settings().config().scan;
						( combo == longer_ ? scan.longer_key : scan.shorter_key ) = ss( combo->currentData().toString() );
						// Each list leaves out the key the other has.
						fillLengthKeys();
						commit();
					},
					Qt::QueuedConnection
			);
		}
		connect( accessibility_, &QCheckBox::toggled, this, [this, commit]( bool v ) {
			settings().config().scan.accessibility = v;
			commit();
		} );
		connect( selection_, &QComboBox::currentIndexChanged, this, [this, commit]( int index ) {
			settings().config().scan.selection = selectionAt( index );
			commit();
		} );
		connect( ignored_, &QPlainTextEdit::textChanged, this, [this, commit] {
			auto& patterns = settings().config().scan.ignored_windows;
			patterns.clear();
			for ( const QString& line : ignored_->toPlainText().split( '\n', Qt::SkipEmptyParts ) )
			{
				if ( !line.trimmed().isEmpty() )
				{
					patterns.push_back( ss( line.trimmed() ) );
				}
			}
			updateAddWindow();
			commit();
		} );
		connect( record_, &QPushButton::clicked, this, [this] { record(); } );

		client().onEvent( [this]( std::string_view name, const json::Value& params ) {
			if ( name != "keys.recorded" || !recording_ )
			{
				return;
			}
			recording_ = false;
			record_->setText( QStringLiteral( "Record..." ) );
			std::vector<std::string> keys;
			for ( const json::Value& key : params["keys"].items() )
			{
				keys.emplace_back( key.asString() );
			}
			if ( keys.empty() )
			{
				return;
			}
			keys.resize( std::min( keys.size(), keys_.size() ) );
			settings().config().scan.trigger = keys;
			record_hint_->setText( QStringLiteral( "Recorded %1." ).arg( chordText( keys ) ) );
			refresh();
			settings().commit();
		} );
	}

	void ScanningPage::record()
	{
		if ( recording_ )
		{
			recording_ = false;
			client().call( "keys.cancel" );
			record_->setText( QStringLiteral( "Record..." ) );
			record_hint_->clear();
			return;
		}
		client().call( "keys.record", "{}", [this]( const json::Value* result, const QString& error ) {
			if ( result == nullptr )
			{
				record_hint_->setText( error );
				return;
			}
			recording_ = true;
			record_->setText( QStringLiteral( "Cancel" ) );
			record_hint_->setText( QStringLiteral( "Press and hold the keys you want (or a mouse button), then let go." ) );
		} );
	}

	void ScanningPage::storeTrigger()
	{
		if ( loading_ )
		{
			return;
		}
		std::vector<std::string> keys;
		for ( QComboBox* combo : keys_ )
		{
			const QString text = combo->currentText().trimmed();
			if ( !text.isEmpty() && text != QStringLiteral( "(none)" ) )
			{
				keys.push_back( ss( text ) );
			}
		}
		if ( const auto chord = config::parseChord( keys ); !chord )
		{
			record_hint_->setText( qs( chord.error().message ) );
			return;
		}
		record_hint_->clear();
		settings().config().scan.trigger = keys;
		settings().commit();
	}

	void ScanningPage::refresh()
	{
		loading_         = true;
		const auto& scan = settings().config().scan;
		for ( std::size_t i = 0; i < keys_.size(); ++i )
		{
			const QSignalBlocker blocker( keys_[i] );
			QString              text = i == 0 ? QString() : QStringLiteral( "(none)" );
			if ( i < scan.trigger.size() )
			{
				text = qs( config::displayName( scan.trigger[i] ) );
			}
			keys_[i]->setCurrentText( text );
		}
		length_->setValue( scan.max_length );
		delay_->setValue( scan.delay_ms );
		threshold_->setValue( scan.move_threshold );
		hide_empty_->setChecked( scan.hide_on_no_result );
		kanji_->setChecked( scan.search_kanji );
		highlight_->setChecked( scan.highlight );
		accessibility_->setChecked( scan.accessibility );
		known_languages_->setChecked( scan.known_languages_only );
		for ( const auto& [box, code] : language_boxes_ )
		{
			const QSignalBlocker blocker( box );
			box->setChecked( !std::ranges::contains( settings().config().disabled_languages, code ) );
		}
		const std::string preferred_before = settings().config().language;
		updateLanguages();
		wheel_->setChecked( scan.wheel_length );
		wheel_lock_->setChecked( scan.wheel_lock );
		wheel_lock_->setEnabled( scan.wheel_length );
		fillLengthKeys();
		selection_->setCurrentIndex( selectionIndex( scan.selection ) );

		QStringList patterns;
		for ( const auto& pattern : scan.ignored_windows )
		{
			patterns << qs( pattern );
		}
		if ( ignored_->toPlainText() != patterns.join( '\n' ) )
		{
			const QSignalBlocker blocker( ignored_ );
			ignored_->setPlainText( patterns.join( '\n' ) );
		}
		updateAddWindow();
		ocr_->refresh();
		loading_ = false;
		// Preferred must be one of the languages that are on; repair a stale value from an older config.
		if ( settings().config().language != preferred_before )
		{
			settings().commit();
		}
	}

	void ScanningPage::fillLengthKeys()
	{
		const auto& config = settings().config();
		auto        taken  = config::parseChord( config.scan.trigger ).value_or( config::KeyChord{} );
		taken.push_back( config::parseKey( config.translation.sentence_key ).value_or( config::KeyGroup{} ) );
		const auto with = [&]( const std::string& other ) {
			auto chord = taken;
			chord.push_back( config::parseKey( other ).value_or( config::KeyGroup{} ) );
			return chord;
		};
		fillLengthKey( longer_, config.scan.longer_key, with( config.scan.shorter_key ) );
		fillLengthKey( shorter_, config.scan.shorter_key, with( config.scan.longer_key ) );
	}

	void ScanningPage::updateAddWindow()
	{
		const auto window = ss( last_window_ );
		add_window_->setText( QStringLiteral( "Ignore %1 (the window of your last lookup)" ).arg( last_window_ ) );
		add_window_->setVisible( !window.empty() && std::ranges::none_of( settings().config().scan.ignored_windows, [&]( const std::string& pattern ) { return globMatch( pattern, window ); } ) );
	}

	void ScanningPage::updateLanguages()
	{
		const auto on = std::ranges::count_if( language_boxes_, []( const auto& entry ) { return entry.first->isChecked(); } );
		for ( const auto& [box, code] : language_boxes_ )
		{
			box->setEnabled( on > 1 || !box->isChecked() );
		}

		const QSignalBlocker blocker( preferred_ );
		const QString        previous = preferred_->currentData().toString();
		preferred_->clear();
		for ( const auto& [box, code] : language_boxes_ )
		{
			if ( box->isChecked() )
			{
				preferred_->addItem( box->text(), qs( code ) );
			}
		}
		std::string& preferred = settings().config().language;
		int          index     = preferred_->findData( qs( preferred ) );
		if ( index < 0 )
		{
			index = preferred_->findData( previous );
		}
		index = std::max( index, 0 );
		preferred_->setCurrentIndex( index );
		if ( preferred_->count() > 0 )
		{
			preferred = ss( preferred_->currentData().toString() );
		}
	}

} // namespace lexiglance::gui
