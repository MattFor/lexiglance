#include "HelpOverlay.h"

#include "Common.h"

#include <QHBoxLayout>
#include <QVBoxLayout>

#include <utility>

namespace lexiglance::gui
{

	namespace
	{

		// What to do, and where: short enough to take in at a glance. Page names link to the pages.
		QString helpText( const QString& trigger, const QString& sentence, const QString& link_colour, bool first )
		{
			const auto page = [&]( const char* name, const QString& title ) {
				return QStringLiteral( "<a href=\"%1\" style=\"color: %2; text-decoration: none; font-weight: 600\">%3</a>" ).arg( QLatin1String( name ), link_colour, title );
			};
			const QString                            overview    = page( "overview", tr( "Overview" ) );
			const QString                            scanning    = page( "scanning", tr( "Scanning" ) );
			const QString                            translation = page( "translation", tr( "Translation" ) );
			const QList<std::pair<QString, QString>> rows{
				{ first ? tr( "Get a dictionary (do this first)" ) : tr( "Get a dictionary" ), pathText( { page( "dictionaries", tr( "Dictionaries" ) ), tr( "Get recommended dictionaries…" ) } ) },
				{ tr( "Look up a word" ), tr( "Hold <b>%1</b> and point at it, in any program" ).arg( trigger.toHtmlEscaped() ) },
				{ tr( "Select more characters" ), tr( "Keep holding it and turn the scroll wheel: up selects more, down fewer" ) },
				{ tr( "Translate a sentence" ),
				  sentence.isEmpty() ? tr( "Choose a sentence key on the page %1" ).arg( translation )
				                     : tr( "Hold <b>%1</b> as well to see the sentence, or the characters you selected, in English. It stays when you let go; press it again to hide it · Models: %2" ).arg( sentence.toHtmlEscaped(), translation ) },
				{ tr( "Use the popup" ),
				  tr( "It closes when you let go of the keys, unless the pointer is on it, so move onto it first. Then: scroll for more entries · left‑click an entry to copy it · middle‑click to hear it · right‑click to select text" ) },
				{ tr( "Games, videos, images" ), pathText( { scanning, tr( "Download PaddleOCR" ) } ) },
				{ tr( "Change the trigger" ), pathText( { scanning, tr( "Trigger" ) } ) },
				{ tr( "Change how the popup looks" ), page( "appearance", tr( "Appearance" ) ) },
				{ tr( "Type a word in, or find one looked up lately" ), page( "search", tr( "Search" ) ) },
				{ tr( "Make Anki cards" ), page( "anki", QStringLiteral( "Anki" ) ) },
				{ tr( "Change a number quickly" ), tr( "Click the field, then turn the scroll wheel over it. <b>0</b> means automatic where the field says so" ) },
				{ tr( "Start with the computer" ), pathText( { overview, tr( "Startup" ) } ) },
				{ tr( "Take the settings to another computer" ), tr( "%1, then Import there" ).arg( pathText( { overview, tr( "Settings" ), tr( "Export…" ) } ) ) },
				{ tr( "Something doesn't work" ), pathText( { overview, tr( "Check health" ) } ) },
				{ tr( "Tell us about a problem" ), page( "report", tr( "Report a problem" ) ) },
			};
			QString html = QStringLiteral( "<table cellspacing=\"0\" cellpadding=\"4\">" );
			for ( const auto& [what, where] : rows )
			{
				html += QStringLiteral( "<tr><td style=\"padding-right: 18px\">%1</td><td>%2</td></tr>" ).arg( what, where );
			}
			return html + QStringLiteral( "</table>" );
		}

	} // namespace

	HelpOverlay::HelpOverlay( std::function<void( const QString& )> show_page, std::function<void()> simulate_setup, std::function<void()> simulate_update, QWidget* parent ) :
		CardOverlay( 660, parent ),
		show_page_( std::move( show_page ) ),
		simulate_setup_( std::move( simulate_setup ) ),
		simulate_update_( std::move( simulate_update ) ),
		text_( new QLabel() ),
		close_( new QPushButton( tr( "Got it" ) ) ),
		simulate_( new QPushButton( tr( "Run setup again" ) ) ),
		simulate_update_button_( new QPushButton( tr( "What's new" ) ) )
	{
		auto* layout = cardLayout();
		layout->addWidget( cardTitle( tr( "Help" ) ) );
		text_->setTextFormat( Qt::RichText );
		text_->setWordWrap( true );
		layout->addWidget( text_ );

		auto* footer = new QHBoxLayout();
		simulate_->setToolTip( tr( "Opens the first-run setup again: languages, downloads and the sentence to try. Dictionaries you have stay." ) );
		simulate_->setVisible( static_cast<bool>( simulate_setup_ ) );
		footer->addWidget( simulate_ );
		simulate_update_button_->setToolTip( tr( "What changed in this version" ) );
		simulate_update_button_->setVisible( static_cast<bool>( simulate_update_ ) );
		footer->addWidget( simulate_update_button_ );
		footer->addStretch( 1 );
		close_->setProperty( "primary", true );
		footer->addWidget( close_ );
		layout->addLayout( footer );

		connect( close_, &QPushButton::clicked, this, [this] { hide(); } );
		connect( simulate_, &QPushButton::clicked, this, [this] {
			hide();
			if ( simulate_setup_ )
			{
				simulate_setup_();
			}
		} );
		connect( simulate_update_button_, &QPushButton::clicked, this, [this] {
			hide();
			if ( simulate_update_ )
			{
				simulate_update_();
			}
		} );
		connect( text_, &QLabel::linkActivated, this, [this]( const QString& page ) {
			hide();
			show_page_( page );
		} );
	}

	void HelpOverlay::open( const QString& trigger, const QString& sentence, bool first )
	{
		text_->setText( helpText( trigger, sentence, palette().color( QPalette::Link ).name(), first ) );
		popUp();
		close_->setFocus();
	}

} // namespace lexiglance::gui
