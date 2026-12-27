#include "LanguageOverlay.h"

#include "DaemonClient.h"
#include "NewLanguageOverlay.h"
#include "OcrInstall.h"
#include "Settings.h"

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Log.h>
#include <lexiglance/core/Paths.h>

#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTextDocument>
#include <QTimer>

#include <algorithm>
#include <array>
#include <memory>
#include <utility>

namespace lexiglance::gui
{

	namespace
	{

		namespace addon = lang::addon;

		constexpr int card_width = 620;
		// Loading the dictionaries again takes the daemon a while on a slow disk.
		constexpr int reload_timeout = 60000;

		QString html( const std::string& text )
		{
			return qs( text ).toHtmlEscaped().replace( u'\n', QStringLiteral( "<br>" ) );
		}

		QString paragraph( const QString& escaped )
		{
			return QStringLiteral( "<p style=\"margin: 0 0 8px 0\">%1</p>" ).arg( escaped );
		}

		// The installed dictionaries that are of a language, from the daemon's list of them.
		QStringList dictionariesOf( const lang::Language& language, const json::Value* installed )
		{
			QStringList out;
			for ( const json::Value& item : installed != nullptr ? ( *installed )["dictionaries"].items() : std::span<const json::Value>() )
			{
				const auto title = item["title"].asString();
				if ( item["source_language"].asString() == language.code() || std::ranges::any_of( language.recommendedDictionaries(), [&]( const lang::Recommendation& offered ) { return offered.matches( title ); } ) )
				{
					out << qs( title );
				}
			}
			return out;
		}

		QString nameOf( const lang::OwnLanguage& own )
		{
			return own.name.empty() ? qs( own.file.filename().string() ) : qs( own.name );
		}

	} // namespace

	LanguageOverlay::LanguageOverlay( Context context, std::function<void()> changed, std::function<void( const QString& )> get_dictionaries, QWidget* parent ) :
		CardOverlay( card_width, parent ),
		context_( std::move( context ) ),
		changed_( std::move( changed ) ),
		get_dictionaries_( std::move( get_dictionaries ) ),
		title_( cardTitle() ),
		text_( new QTextBrowser() ),
		first_( new QCheckBox() ),
		second_( new QCheckBox() ),
		warning_( new QLabel() ),
		busy_( new QProgressBar() ),
		cancel_( new QPushButton() ),
		act_( new QPushButton() )
	{
		auto* layout = cardLayout();
		title_->setTextFormat( Qt::PlainText );
		layout->addWidget( title_ );
		// On the card itself, not in a field.
		text_->setStyleSheet( QStringLiteral( "QTextBrowser { background: transparent; border: none; padding: 0; }" ) );
		text_->setFrameShape( QFrame::NoFrame );
		text_->viewport()->setAutoFillBackground( false );
		text_->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
		text_->setFocusPolicy( Qt::NoFocus );
		text_->setOpenLinks( false );
		text_->document()->setDocumentMargin( 0 );
		layout->addWidget( text_ );
		layout->addWidget( first_ );
		layout->addWidget( second_ );
		warning_->setWordWrap( true );
		warning_->setTextFormat( Qt::PlainText );
		QFont bold = warning_->font();
		bold.setBold( true );
		warning_->setFont( bold );
		layout->addWidget( warning_ );
		busy_->setRange( 0, 0 );
		busy_->setTextVisible( false );
		layout->addWidget( busy_ );

		auto* footer = new QHBoxLayout();
		footer->addStretch( 1 );
		footer->addWidget( cancel_ );
		act_->setProperty( "primary", true );
		footer->addWidget( act_ );
		layout->addLayout( footer );

		connect( cancel_, &QPushButton::clicked, this, [this] { hide(); } );
		connect( act_, &QPushButton::clicked, this, [this] {
			// It may put another in its place.
			if ( const auto action = action_ )
			{
				action();
			}
		} );
	}

	LanguageOverlay::~LanguageOverlay()
	{
		if ( worker_ != nullptr )
		{
			worker_->wait();
		}
	}

	void LanguageOverlay::hideEvent( QHideEvent* event )
	{
		CardOverlay::hideEvent( event );
		// Put away, with Escape too, not hidden along with the window: what was unpacked goes, and the next file is shown.
		if ( isHidden() && worker_ == nullptr )
		{
			addon_.reset();
			QTimer::singleShot( 0, this, [this] { readNext(); } );
		}
	}

	void LanguageOverlay::fitText()
	{
		// As tall as the text, up to half of the window; past that it scrolls.
		const int width = std::min( card_width, parentWidget()->width() - 48 ) - 56;
		text_->document()->setTextWidth( width );
		text_->setFixedHeight( std::min( static_cast<int>( text_->document()->size().height() ) + 2, parentWidget()->height() / 2 ) );
		text_->verticalScrollBar()->setValue( 0 );
	}

	void LanguageOverlay::show( const QString& title, const QString& text, const QString& action_text, std::function<void()> action )
	{
		title_->setText( title );
		text_->setHtml( text );
		text_->setVisible( !text.isEmpty() );
		first_->hide();
		second_->hide();
		warning_->hide();
		busy_->hide();
		action_ = std::move( action );
		act_->setText( action_text );
		act_->setVisible( action_ != nullptr );
		act_->setEnabled( true );
		cancel_->setText( action_ != nullptr ? QStringLiteral( "Cancel" ) : QStringLiteral( "Close" ) );
		cancel_->setEnabled( true );
		setDismissible( true );
		fitText();
		popUp();
		cancel_->setFocus();
	}

	void LanguageOverlay::fail( const QString& title, const std::string& message )
	{
		log::warn( "{}: {}", ss( title ), message );
		const QString text = qs( message );
		show( title, paragraph( html( ss( text.left( 1 ).toUpper() + text.mid( 1 ) ) ) ) );
	}

	void LanguageOverlay::work( const QString& doing, std::function<void()> work, std::function<void()> then )
	{
		show( doing, {} );
		busy_->show();
		cancel_->setEnabled( false );
		setDismissible( false );
		place();
		// Gone before it is seen when it is quick.
		hide();
		worker_ = QThread::create( std::move( work ) );
		connect( worker_, &QThread::finished, worker_, &QObject::deleteLater );
		connect( worker_, &QThread::finished, this, [this, then = std::move( then )] {
			worker_ = nullptr;
			then();
		} );
		QTimer::singleShot( 250, this, [this] {
			if ( worker_ != nullptr )
			{
				popUp();
			}
		} );
		worker_->start();
	}

	void LanguageOverlay::reload( std::function<void( const QString& error )> then )
	{
		lang::reload();
		changed_();
		context_.client->call(
				"languages.reload",
				"{}",
				[then = std::move( then )]( const json::Value*, const QString& error ) {
					if ( then )
					{
						then( error );
					}
				},
				reload_timeout
		);
	}

	void LanguageOverlay::install( const QStringList& files )
	{
		files_ += files;
		readNext();
	}

	void LanguageOverlay::readNext()
	{
		if ( files_.isEmpty() || worker_ != nullptr || installing_ || isVisible() )
		{
			return;
		}
		const QString file   = files_.takeFirst();
		auto          opened = std::make_shared<std::optional<Result<addon::Addon>>>();
		work(
				QStringLiteral( "Reading %1" ).arg( QFileInfo( file ).fileName() ),
				[file, opened] { opened->emplace( addon::Addon::open( std::filesystem::path( file.toStdU16String() ) ) ); },
				[this, file, opened] {
					if ( !*opened || !**opened )
					{
						fail( QStringLiteral( "Cannot install %1" ).arg( QFileInfo( file ).fileName() ), *opened ? ( *opened )->error().message : std::string( "it was not read" ) );
						return;
					}
					addon_                 = std::move( ***opened );
					const auto&   contents = addon_->contents();
					const QString muted    = palette().color( QPalette::PlaceholderText ).name();
					QString       rows     = QStringLiteral( "<table cellspacing=\"0\" cellpadding=\"0\">" );
					for ( const auto& [heading, text] : addon::describe( contents ) )
					{
						rows += QStringLiteral( "<tr><td style=\"color: %1; padding: 0 16px 8px 0; white-space: nowrap\">%2</td><td style=\"padding-bottom: 8px\">%3</td></tr>" ).arg( muted, html( heading ), html( text ) );
					}
					show( QStringLiteral( "Install %1?" ).arg( qs( contents.name ) ), rows + QStringLiteral( "</table>" ), QStringLiteral( "Install" ), [this] { agreed( false ); } );
					if ( contents.hasModels() )
					{
						warning_->setText( qs( addon::trust_models ) );
						warning_->show();
						place();
					}
				}
		);
	}

	void LanguageOverlay::create()
	{
		if ( form_ == nullptr )
		{
			form_ = new NewLanguageOverlay(
					[this]( const std::string& language ) {
						// Through a file, as one from somebody else: with every check.
						QTemporaryFile file( QDir( QDir::tempPath() ).filePath( QStringLiteral( "lexiglance-XXXXXX.json" ) ) );
						if ( !file.open() || file.write( QByteArray::fromStdString( language ) ) < 0 || !file.flush() )
						{
							return QStringLiteral( "Cannot write a temporary file: %1" ).arg( file.errorString() );
						}
						auto opened = addon::Addon::open( std::filesystem::path( file.fileName().toStdU16String() ) );
						if ( !opened )
						{
							return qs( opened.error().message );
						}
						addon_ = std::move( *opened );
						agreed( true );
						return QString();
					},
					parentWidget()
			);
		}
		form_->open();
	}

	void LanguageOverlay::agreed( bool made_here )
	{
		if ( !addon_ )
		{
			return;
		}
		const auto contents     = addon_->contents();
		const auto dictionaries = addon_->install();
		addon_.reset();
		if ( !dictionaries )
		{
			fail( QStringLiteral( "Cannot install %1" ).arg( qs( contents.name ) ), dictionaries.error().message );
			return;
		}
		// Turned off before, it would seem to do nothing.
		if ( std::erase( context_.settings->config().disabled_languages, contents.code ) > 0 )
		{
			context_.settings->commit();
		}
		if ( !made_here )
		{
			act_->setEnabled( false );
			cancel_->setEnabled( false );
			busy_->show();
			place();
		}
		installing_ = true;
		reload( [this, contents, dictionaries = *dictionaries]( const QString& error ) {
			context_.client->call( "dictionaries.list", "{}", [this, contents, dictionaries, error]( const json::Value* result, const QString& ) {
				const lang::Language* language = lang::findLanguage( contents.code );
				installed( contents, dictionaries, language != nullptr && !dictionariesOf( *language, result ).isEmpty(), error );
			} );
		} );
	}

	void LanguageOverlay::installed( const addon::Contents& contents, const std::vector<std::filesystem::path>& dictionaries, bool has_dictionary, const QString& error )
	{
		installing_ = false;

		const QString         name     = qs( contents.name );
		const lang::Language* language = lang::findLanguage( contents.code );
		QString               text     = paragraph( error.isEmpty() ? QStringLiteral( "%1 is installed and turned on." ).arg( name.toHtmlEscaped() ) : QStringLiteral( "%1 is installed, but Lexiglance did not take it up: %2. It will after a restart (Overview)." ).arg( name.toHtmlEscaped(), error.toHtmlEscaped() ) );
		const bool            offers   = !has_dictionary && language != nullptr && !language->recommendedDictionaries().empty();
		if ( !dictionaries.empty() && !error.isEmpty() )
		{
			for ( const auto& dictionary : dictionaries )
			{
				std::error_code ec;
				std::filesystem::remove( dictionary, ec );
			}
			text += paragraph( QStringLiteral( "Its dictionaries are not imported: that needs Lexiglance to run. Installing the file again does it then." ) );
		}
		else if ( !dictionaries.empty() )
		{
			for ( const auto& dictionary : dictionaries )
			{
				json::Writer params;
				params.beginObject().field( "path", dictionary.string() ).field( "delete_source", true ).field( "replace", true ).endObject();
				context_.client->call( "dictionaries.import", params.take() );
			}
			text += paragraph( QStringLiteral( "Its dictionaries are being imported. The Dictionaries page shows how far that is." ) );
		}
		else if ( offers )
		{
			text += paragraph( QStringLiteral( "Words are found once it has a dictionary." ) );
		}
		else if ( !has_dictionary )
		{
			text += paragraph( QStringLiteral( "Words are found once it has a dictionary: any Yomitan dictionary of the language, imported on the Dictionaries page." ) );
		}
		if ( language != nullptr && context_.settings->config().scan.ocr != config::OcrMode::Off )
		{
			const std::array<const lang::Language*, 1> just{ language };
			if ( const auto models = ocr_install::missingOnly( ocr_install::paddleFiles( just ) ); !models.empty() )
			{
				text += paragraph( QStringLiteral( "To read it in games and videos too, download its OCR model below on the Scanning page." ) );
			}
		}
		if ( dictionaries.empty() && offers )
		{
			show( QStringLiteral( "%1 is ready" ).arg( name ), text, QStringLiteral( "Get dictionaries" ), [this, code = qs( contents.code )] {
				hide();
				get_dictionaries_( code );
			} );
			cancel_->setText( QStringLiteral( "Close" ) );
			act_->setFocus();
			return;
		}
		show( QStringLiteral( "%1 is ready" ).arg( name ), text );
	}

	void LanguageOverlay::share( const lang::OwnLanguage& own )
	{
		const lang::Language* language = lang::findLanguage( own.code );
		if ( language == nullptr )
		{
			return;
		}
		const auto models = addon::installedModels( *language );
		show( QStringLiteral( "Share %1" ).arg( nameOf( own ) ),
		      paragraph( QStringLiteral( "This writes one .zip file. To install it, drop it on the window of Lexiglance, or choose it with Install from file." ) ) +
		              paragraph( QStringLiteral( "Dictionaries are not in it, as Lexiglance keeps them only in its own form: the language says where to download them." ) ),
		      QStringLiteral( "Save as..." ),
		      [this, own] { save( own ); } );
		// Models that can be downloaded are better left out; those that came with it cannot be had elsewhere.
		const bool recogniser = models.recogniser > 0 && !lang::writtenInCode( own.code );
		first_->setText( QStringLiteral( "With its OCR model (%1)" ).arg( formatBytes( models.recogniser ) ) );
		first_->setVisible( recogniser );
		first_->setChecked( recogniser && language->ocrModels().bundled() );
		second_->setText( QStringLiteral( "With its translation model (%1)" ).arg( formatBytes( models.translation ) ) );
		second_->setVisible( models.translation > 0 );
		second_->setChecked( models.translation > 0 && language->translationModel().bundled() );
		if ( ( recogniser && !language->ocrModels().bundled() ) || ( models.translation > 0 && !language->translationModel().bundled() ) )
		{
			warning_->setText( QStringLiteral( "A model left out is downloaded by whoever installs the language." ) );
			warning_->show();
		}
		place();
		act_->setFocus();
	}

	void LanguageOverlay::save( const lang::OwnLanguage& own )
	{
		const QString folder = QStandardPaths::writableLocation( QStandardPaths::DownloadLocation );
		QString       file   = QFileDialog::getSaveFileName( this, QStringLiteral( "Share %1" ).arg( plain( nameOf( own ) ) ), QDir( folder ).filePath( QStringLiteral( "lexiglance-%1.zip" ).arg( qs( own.code ) ) ), QStringLiteral( "Language add-ons (*.zip)" ) );
		if ( file.isEmpty() )
		{
			return;
		}
		if ( QFileInfo( file ).suffix().isEmpty() )
		{
			file += QStringLiteral( ".zip" );
		}
		auto written = std::make_shared<Result<>>();
		work(
				QStringLiteral( "Writing %1" ).arg( QFileInfo( file ).fileName() ),
				[own, file, written, recogniser = first_->isChecked(), translation = second_->isChecked()] { *written = addon::share( own, std::filesystem::path( file.toStdU16String() ), recogniser, translation ); },
				[this, own, file, written] {
					if ( !*written )
					{
						fail( QStringLiteral( "Cannot share %1" ).arg( nameOf( own ) ), written->error().message );
						return;
					}
					show( QStringLiteral( "%1 is ready to share" ).arg( nameOf( own ) ), paragraph( QStringLiteral( "Saved as %1 (%2)." ).arg( QDir::toNativeSeparators( file ).toHtmlEscaped(), formatBytes( static_cast<std::uint64_t>( QFileInfo( file ).size() ) ) ) ) );
				}
		);
	}

	void LanguageOverlay::remove( const lang::OwnLanguage& own )
	{
		const QString title = QStringLiteral( "Remove %1?" ).arg( nameOf( own ) );
		QString       text  = paragraph( QStringLiteral( "This deletes %1, and its models that no other language uses." ).arg( QDir::toNativeSeparators( qs( own.file.string() ) ).toHtmlEscaped() ) );
		const auto    act   = [this, own]( const QStringList& dictionaries ) { return [this, own, dictionaries] { removeNow( own, first_->isChecked() ? dictionaries : QStringList() ); }; };
		if ( !own.problem.empty() )
		{
			text = paragraph( QStringLiteral( "This deletes %1." ).arg( QDir::toNativeSeparators( qs( own.file.string() ) ).toHtmlEscaped() ) );
		}
		else if ( lang::builtIn( own.code ) )
		{
			text += paragraph( QStringLiteral( "The built-in language that it replaced is back then." ) );
		}
		show( title, text, QStringLiteral( "Remove" ), act( {} ) );
		first_->setChecked( false );
		if ( !own.problem.empty() || lang::builtIn( own.code ) )
		{
			return;
		}
		context_.client->call( "dictionaries.list", "{}", [this, own, title, act]( const json::Value* result, const QString& ) {
			const lang::Language* language     = lang::findLanguage( own.code );
			const QStringList     dictionaries = language != nullptr ? dictionariesOf( *language, result ) : QStringList();
			// Another card may have taken its place.
			if ( dictionaries.isEmpty() || !isVisible() || title_->text() != title )
			{
				return;
			}
			action_ = act( dictionaries );
			first_->setText( ( dictionaries.size() == 1 ? QStringLiteral( "Remove its dictionary too (%1)" ) : QStringLiteral( "Remove its dictionaries too (%1)" ) ).arg( dictionaries.join( QStringLiteral( ", " ) ).replace( u'&', QStringLiteral( "&&" ) ) ) );
			first_->show();
			place();
		} );
	}

	void LanguageOverlay::removeNow( const lang::OwnLanguage& own, const QStringList& dictionaries )
	{
		if ( const auto removed = addon::remove( own ); !removed )
		{
			fail( QStringLiteral( "Cannot remove %1" ).arg( nameOf( own ) ), removed.error().message );
			return;
		}
		hide();
		for ( const QString& title : dictionaries )
		{
			json::Writer params;
			params.beginObject().field( "title", ss( title ) ).endObject();
			context_.client->call( "dictionaries.remove", params.take() );
		}
		reload();
	}

} // namespace lexiglance::gui
