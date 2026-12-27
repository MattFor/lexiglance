#include "AboutPage.h"

#include "DaemonClient.h"
#include "Settings.h"

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Version.h>
#include <lexiglance/language/Language.h>

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSysInfo>
#include <QUrl>
#include <QVBoxLayout>

#include <array>
#include <utility>

namespace lexiglance::gui
{

	namespace
	{

		QString authorUrl()
		{
			return QStringLiteral( "https://github.com/MattFor" );
		}

		QString donateUrl()
		{
			return QStringLiteral( "https://tip.mattfor.com" );
		}

		struct Component
		{
			const char* name;
			const char* use;
			const char* licence;
			const char* url;
		};

		constexpr std::array<Component, 15> components{ {
				{ .name = "Qt", .use = QT_TR_NOOP( "the settings window" ), .licence = "LGPL 3.0", .url = "https://www.qt.io" },
				{ .name = "Breeze icons", .use = QT_TR_NOOP( "the icons in this window" ), .licence = "LGPL 3.0", .url = "https://invent.kde.org/frameworks/breeze-icons" },
				{ .name = "Cairo", .use = QT_TR_NOOP( "drawing the popup" ), .licence = QT_TR_NOOP( "LGPL 2.1 or MPL 1.1" ), .url = "https://cairographics.org" },
				{ .name = "Pango, HarfBuzz, FriBidi, GLib", .use = QT_TR_NOOP( "laying out text" ), .licence = "LGPL 2.1, MIT", .url = "https://pango.gnome.org" },
				{ .name = "libcurl", .use = QT_TR_NOOP( "pronunciations and AnkiConnect" ), .licence = QT_TR_NOOP( "curl licence" ), .url = "https://curl.se" },
				{ .name = "zlib", .use = QT_TR_NOOP( "reading dictionary archives" ), .licence = QT_TR_NOOP( "zlib licence" ), .url = "https://zlib.net" },
				{ .name = "ONNX Runtime", .use = QT_TR_NOOP( "running PaddleOCR, downloaded on request" ), .licence = "MIT", .url = "https://onnxruntime.ai" },
				{ .name = "PaddleOCR PP-OCRv6 and PP-OCRv5", .use = QT_TR_NOOP( "text recognition models (PP-OCRv5 for Korean and Greek), downloaded on request" ), .licence = "Apache 2.0", .url = "https://github.com/PaddlePaddle/PaddleOCR" },
				{ .name = "PP-OCRv6 manga by Kellenok", .use = QT_TR_NOOP( "text recognition model for Japanese, trained with Manga109-s, downloaded on request" ), .licence = "Apache 2.0", .url = "https://huggingface.co/Kellenok/PP-OCRv6_manga" },
				{ .name = "PP-OCRv6 Cyrillic by metrika-labs", .use = QT_TR_NOOP( "text recognition model for Russian and Ukrainian, downloaded on request" ), .licence = "Apache 2.0", .url = "https://huggingface.co/metrika-labs/PP-OCRv6_small_rec_cyrillic_onnx" },
				{ .name = "OPUS-MT", .use = QT_TR_NOOP( "translation models by Helsinki-NLP at the University of Helsinki (Russian, Ukrainian, Korean, Greek, German and Polish), downloaded on request" ), .licence = "CC BY 4.0, Apache 2.0", .url = "https://github.com/Helsinki-NLP/Opus-MT" },
				{ .name = "FuguMT", .use = QT_TR_NOOP( "the Japanese translation model, by staka, downloaded on request" ), .licence = "CC BY-SA 4.0", .url = "https://huggingface.co/staka/fugumt-ja-en" },
				{ .name = "Tesseract", .use = QT_TR_NOOP( "text recognition, when installed" ), .licence = "Apache 2.0", .url = "https://github.com/tesseract-ocr/tesseract" },
				{ .name = "OpenCC", .use = QT_TR_NOOP( "the table from simplified Chinese to Japanese kanji" ), .licence = "Apache 2.0", .url = "https://github.com/BYVoid/OpenCC" },
				{ .name = "Wikimedia Commons", .use = QT_TR_NOOP( "pronunciations, fetched when played" ), .licence = QT_TR_NOOP( "each recording's own (mostly CC BY-SA)" ), .url = "https://commons.wikimedia.org" },
		} };

		QString languageNames()
		{
			QStringList names;
			for ( const lang::Language* language : lang::languages() )
			{
				names << known( language->name() );
			}
			return names.join( QStringLiteral( ", " ) );
		}

		QString link( const QString& url, const QString& text )
		{
			return QStringLiteral( "<a href=\"%1\">%2</a>" ).arg( url.toHtmlEscaped(), text.toHtmlEscaped() );
		}

		QString folder( const std::filesystem::path& path )
		{
			const QString local = qs( path.string() );
			// A path keeps its order in a right-to-left text.
			return link( QUrl::fromLocalFile( local ).toString(), QStringLiteral( "\u2066%1\u2069" ).arg( local ) );
		}

		QString platformName()
		{
			return QStringLiteral( "%1 (%2)" ).arg( QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture() );
		}

		QString systemDescription()
		{
			return QStringLiteral( "%1, Qt %2" ).arg( platformName(), QString::fromLatin1( qVersion() ) );
		}

		QString buildName()
		{
			if ( channel == "stable" )
			{
				return tr( "stable build" );
			}
			return commit.empty() ? tr( "dev build" ) : tr( "dev build %1" ).arg( qs( commit ) );
		}

		QPushButton* opener( const QString& text, const QString& url, QWidget* parent )
		{
			auto* button = new QPushButton( text, parent );
			QObject::connect( button, &QPushButton::clicked, button, [url] { QDesktopServices::openUrl( QUrl( url ) ); } );
			return button;
		}

	} // namespace

	AboutPage::AboutPage( Context context, QWidget* parent ) :
		Page( std::move( context ), parent ),
		text_( new QTextBrowser() ),
		developer_( new QCheckBox( tr( "Developer mode" ) ) )
	{
		auto* layout = new QVBoxLayout( this );
		layout->setContentsMargins( 28, 24, 28, 20 );
		layout->setSpacing( 18 );

		auto* header = new QHBoxLayout();
		header->setSpacing( 20 );
		auto* icon = new QLabel();
		icon->setPixmap( QIcon( QStringLiteral( ":/lexiglance/lexiglance.png" ) ).pixmap( QSize( 80, 80 ), devicePixelRatioF() ) );
		icon->setAlignment( Qt::AlignTop );
		header->addWidget( icon );

		auto* identity = new QVBoxLayout();
		identity->setSpacing( 6 );
		auto* name      = new QLabel( QStringLiteral( "Lexiglance" ) );
		QFont name_font = name->font();
		name_font.setPointSizeF( name_font.pointSizeF() * 2.0 );
		name_font.setBold( true );
		name->setFont( name_font );
		alignToSide( name );
		identity->addWidget( name );
		auto* tagline = new QLabel( tr( "A popup dictionary for every program. Point at a word and read what it means." ) );
		tagline->setWordWrap( true );
		identity->addWidget( tagline );
		// The version is a link of its own, looking like the rest: seven clicks on it offer developer mode.
		const QString number = QStringLiteral( "<a href=\"lexiglance:version\" style=\"color: %1; text-decoration: none\">%2</a>" ).arg( palette().color( QPalette::WindowText ).name(), qs( version ) );
		auto*         byline = new QLabel( tr( "Version %1 · %2 · %3 · by %4 · free software under the MIT licence" ).arg( number, buildName(), platformName().toHtmlEscaped(), link( authorUrl(), QStringLiteral( "MattFor" ) ) ) );
		byline->setTextFormat( Qt::RichText );
		connect( byline, &QLabel::linkActivated, this, [this]( const QString& url ) {
			if ( url != QStringLiteral( "lexiglance:version" ) )
			{
				QDesktopServices::openUrl( QUrl( url ) );
				return;
			}
			if ( ++version_clicks_ >= 7 && !developer_->isVisible() )
			{
				developer_->show();
				showSummary( tr( "Developer mode can now be turned on below the links." ) );
			}
		} );
		byline->setWordWrap( true );
		identity->addWidget( byline );

		const QString project = qs( project_url );
		auto*         links   = new QHBoxLayout();
		links->setSpacing( 8 );
		links->addWidget( opener( tr( "Website" ), project, this ) );
		auto* report = new QPushButton( tr( "Report a problem…" ) );
		report->setToolTip( tr( "Saves a report without secrets on this computer and opens a GitHub issue to attach it to. Nothing is sent before that." ) );
		connect( report, &QPushButton::clicked, this, [this] { showPage( QStringLiteral( "report" ) ); } );
		links->addWidget( report );
		links->addWidget( opener( tr( "Releases" ), project + QStringLiteral( "/releases" ), this ) );
		links->addStretch( 1 );
		identity->addSpacing( 4 );
		identity->addLayout( links );
		developer_->setToolTip( tr( "Adds the Developer page: pipeline trace, capture inspector, simulated lookups and problems, live log and an IPC console" ) );
		developer_->hide();
		identity->addWidget( developer_ );
		connect( developer_, &QCheckBox::toggled, this, [this]( bool on ) {
			// Every page hears of it, the sidebar too.
			auto config      = settings().config();
			config.developer = on;
			settings().replace( std::move( config ) );
			if ( on )
			{
				showPage( QStringLiteral( "developer" ) );
			}
		} );
		header->addLayout( identity, 1 );
		auto* donate = opener( tr( "♥  Support Lexiglance" ), donateUrl(), this );
		donate->setObjectName( QStringLiteral( "donateButton" ) );
		donate->setCursor( Qt::PointingHandCursor );
		donate->setToolTip( tr( "Opens the tip page: %1" ).arg( donateUrl() ) );
		header->addWidget( donate, 0, Qt::AlignVCenter | Qt::AlignRight );
		layout->addLayout( header );

		text_->setOpenLinks( false );
		text_->setFrameShape( QFrame::NoFrame );
		layout->addWidget( text_, 1 );

		connect( text_, &QTextBrowser::anchorClicked, this, [this]( const QUrl& url ) {
			// A file gone since the page was drawn (a log deleted, the diagnosis zip cleaned away) says so instead of an
			// error from the file manager.
			if ( url.isLocalFile() && !QFileInfo::exists( url.toLocalFile() ) )
			{
				showSummary( tr( "%1 no longer exists." ).arg( QDir::toNativeSeparators( url.toLocalFile() ) ) );
				render();
				return;
			}
			QDesktopServices::openUrl( url );
		} );

		daemon_ = tr( "not running" );
		render();

		client().onEvent( [this]( std::string_view event, const json::Value& ) {
			if ( event == "status.changed" || event == "dictionaries.changed" )
			{
				activated();
			}
		} );
		client().onConnection( [this]( bool ) { activated(); } );
	}

	void AboutPage::activated()
	{
		client().call( "status", "{}", [this]( const json::Value* status, const QString& error ) {
			if ( status == nullptr )
			{
				daemon_ = error.isEmpty() ? tr( "not running" ) : error;
			}
			else
			{
				const QString problem = qs( json::bothIn( *status, "capture_problem" ) );
				daemon_               = tr( "%1, %2 backend, text capture: %3" )
				                                .arg( qs( ( *status )["version"].asString() ), qs( ( *status )["backend"].asString() ), qs( json::bothIn( *status, "capture" ) ) + ( problem.isEmpty() ? QString() : " (" + problem + ")" ) );
			}
			render();
		} );
		client().call( "dictionaries.list", "{}", [this]( const json::Value* result, const QString& ) {
			dictionaries_.clear();
			if ( result == nullptr )
			{
				render();
				return;
			}
			for ( const json::Value& d : ( *result )["dictionaries"].items() )
			{
				if ( const auto attribution = d["attribution"].asString(); !attribution.empty() )
				{
					dictionaries_ += QStringLiteral( "<p><b>%1</b><br>%2</p>" )
					                         .arg( qs( d["title"].asString() ).toHtmlEscaped(), qs( attribution ).toHtmlEscaped().replace( '\n', QStringLiteral( "<br>" ) ) );
				}
			}
			render();
		} );
	}

	void AboutPage::refresh()
	{
		const QSignalBlocker blocker( developer_ );
		developer_->setChecked( settings().config().developer );
		developer_->setVisible( settings().config().developer || version_clicks_ >= 7 );
	}

	void AboutPage::render()
	{
		const QString muted = palette().color( QPalette::PlaceholderText ).name();
		const auto    row   = []( const QString& label, const QString& value ) {
			return QStringLiteral( "<tr><td style=\"padding-right: 18px\">%1</td><td>%2</td></tr>" ).arg( label, value );
		};
		// A file that may not be there yet: a link once it is, before that its path greyed and why.
		const auto file = [&]( const QString& path, const QString& absent ) {
			if ( QFileInfo::exists( path ) )
			{
				return folder( std::filesystem::path( path.toStdU16String() ) );
			}
			return QStringLiteral( "<span style=\"color: %1\">%2 (%3)</span>" ).arg( muted, QDir::toNativeSeparators( path ).toHtmlEscaped(), absent.toHtmlEscaped() );
		};

		const auto section = []( const QString& title ) { return QStringLiteral( "<h3>%1</h3>" ).arg( title ); };
		const auto part    = []( const QString& title ) { return QStringLiteral( "<h4>%1</h4>" ).arg( title ); };
		const auto quiet   = [&]( const QString& text ) { return QStringLiteral( "<p style=\"color: %1\">%2</p>" ).arg( muted, text ); };
		const auto table   = QStringLiteral( "<table cellspacing=\"3\">" );

		QString html = section( tr( "System" ) ) + table;
		html += row( QStringLiteral( "Lexiglance" ), QStringLiteral( "%1 (%2)" ).arg( qs( version ), buildName() ) );
		html += row( tr( "Running copy" ), withLinks( daemon_.toHtmlEscaped() ) );
		html += row( tr( "Languages" ), languageNames().toHtmlEscaped() );
		html += row( tr( "System" ), systemDescription().toHtmlEscaped() );
		html += QStringLiteral( "</table>" );

		html += section( tr( "Files" ) ) + table;
		html += row( tr( "Settings" ), folder( paths::configDir() ) );
		html += row( tr( "Dictionaries" ), folder( paths::dictionariesDir() ) );
		html += row( tr( "OCR models" ), folder( paths::ocrDir() ) );
		std::error_code ec;
		std::filesystem::create_directories( lang::languagesDirectory(), ec );
		html += row( tr( "Languages" ), folder( lang::languagesDirectory() ) );
		html += row( tr( "Lexiglance log" ), file( qs( ( paths::stateDir() / "daemon.log" ).string() ), tr( "not written yet" ) ) );
		html += row( tr( "Settings window log" ), file( qs( ( paths::stateDir() / "application.log" ).string() ), tr( "not written yet" ) ) );
		html += QStringLiteral( "</table>" );

		html += section( tr( "Licence" ) );
		html += QStringLiteral( "<p>%1</p>" ).arg( tr( "Lexiglance is free software under the %1. Copyright © 2026 %2." ).arg( link( qs( project_url ) + QStringLiteral( "/blob/master/LICENSE" ), tr( "MIT licence" ) ), link( authorUrl(), QStringLiteral( "MattFor" ) ) ) );

		html += section( tr( "Attributions" ) );
		html += quiet( tr( "Dictionaries, programs and data Lexiglance uses, with their licences. The dictionary format is Yomitan's." ) );
		html += part( tr( "Dictionaries" ) );
		html += dictionaries_.isEmpty() ? quiet( tr( "No installed dictionary asks for an attribution." ) ) : dictionaries_;
		html += part( tr( "Software" ) ) + table;
		for ( const Component& component : components )
		{
			html += QStringLiteral( "<tr><td style=\"padding-right: 18px\">%1</td><td style=\"padding-right: 18px; color: %2\">%3</td><td>%4</td></tr>" )
			                .arg( link( QString::fromLatin1( component.url ), QString::fromLatin1( component.name ) ), muted, tr( component.use ), tr( component.licence ) );
		}
		html += QStringLiteral( "</table>" );

		const int scroll = text_->verticalScrollBar() != nullptr ? text_->verticalScrollBar()->value() : 0;
		text_->setHtml( sided( html ) );
		text_->verticalScrollBar()->setValue( scroll );
	}

} // namespace lexiglance::gui
