#include "LanguageModelGroup.h"

#include "DaemonClient.h"
#include "Settings.h"
#include "TranslationInstall.h"
#include "VcRedist.h"

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Log.h>
#include <lexiglance/language/Language.h>
#include <lexiglance/translate/Chat.h>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QProcess>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <memory>
#include <utility>
#include <vector>

namespace lexiglance::gui
{

	namespace
	{

		// The engines in the list's order, as the settings name them.
		constexpr int own_models = 0;
		constexpr int model_file = 1;
		constexpr int server     = 2;

		QString pathOf( const std::filesystem::path& path )
		{
			return QString::fromStdWString( path.wstring() );
		}

		bool runnerThere()
		{
			return QFile::exists( pathOf( translate::runnerProgram() ) );
		}

		// Unpacks llama.cpp beside its place, then moves it there whole, and drops the releases before it. An error message,
		// or empty.
		QString unpackRunner( const QString& packed )
		{
			const QDir    directory( pathOf( translate::runnerDirectory() ) );
			const QString fresh = directory.absolutePath() + ".part";
			QDir( fresh ).removeRecursively();
			QDir().mkpath( fresh );
#ifdef Q_OS_WIN
			const QString     program = qEnvironmentVariable( "SystemRoot", QStringLiteral( "C:\\Windows" ) ) + QStringLiteral( "\\System32\\tar.exe" );
			const QStringList strip;
#else
			const QString     program = QStringLiteral( "tar" );
			const QStringList strip{ QStringLiteral( "--strip-components=1" ) };
#endif
			// Its programs that open network tunnels and serve other computers are of no use here.
			QProcess tar;
			tar.start( program, QStringList{ QStringLiteral( "-xf" ), packed, QStringLiteral( "-C" ), fresh, QStringLiteral( "--exclude=*llama-connect*" ), QStringLiteral( "--exclude=*rpc-server*" ) } + strip );
			const bool unpacked = tar.waitForFinished( 60000 ) && tar.exitStatus() == QProcess::NormalExit && tar.exitCode() == 0;
			QFile::remove( packed );
			if ( !unpacked || !QFile::exists( fresh + "/" + QFileInfo( pathOf( translate::runnerProgram() ) ).fileName() ) )
			{
				QDir( fresh ).removeRecursively();
				return QStringLiteral( "cannot unpack llama.cpp: " ) + QString::fromLocal8Bit( tar.readAllStandardError() ).trimmed();
			}
			const QDir parent( QFileInfo( directory.absolutePath() ).absolutePath() );
			const auto before = parent.entryList( QDir::Dirs | QDir::NoDotAndDotDot );
			for ( const QString& release : before )
			{
				if ( parent.filePath( release ) != fresh )
				{
					QDir( parent.filePath( release ) ).removeRecursively();
				}
			}
			return QDir().rename( fresh, directory.absolutePath() ) ? QString() : QStringLiteral( "cannot install llama.cpp: the old copy is still in use" );
		}

	} // namespace

	LanguageModelGroup::LanguageModelGroup( Context context, QWidget* parent ) :
		QGroupBox( QStringLiteral( "What translates" ), parent ),
		context_( std::move( context ) ),
		downloader_( new Downloader( this ) ),
		engine_( new QComboBox() ),
		about_( new QLabel() ),
		rows_( new QStackedWidget() ),
		file_( new QComboBox() ),
		download_( new QPushButton( QIcon::fromTheme( QStringLiteral( "folder-download" ) ), QString() ) ),
		remove_( new QPushButton( QIcon::fromTheme( QStringLiteral( "edit-delete" ) ), QStringLiteral( "Remove" ) ) ),
		progress_( new QProgressBar() ),
		url_( new QLineEdit() ),
		model_( new QComboBox() ),
		find_( new QPushButton( QStringLiteral( "List models" ) ) ),
		key_( new QLineEdit() ),
		prompt_( new QPlainTextEdit() ),
		prompt_row_( new QWidget() ),
		status_( new QLabel() )
	{
		auto* layout = new QVBoxLayout( this );
		engine_->addItems( { QStringLiteral( "The models below (small and fast)" ), QStringLiteral( "A language model on this computer (more accurate, slower)" ), QStringLiteral( "A server (Ollama, LM Studio, an online service)" ) } );
		auto* form = new QFormLayout();
		form->addRow( QStringLiteral( "Translate with" ), engine_ );
		layout->addLayout( form );
		about_->setWordWrap( true );
		about_->setOpenExternalLinks( true );
		layout->addWidget( about_ );

		auto* file_page   = new QWidget();
		auto* file_layout = new QVBoxLayout( file_page );
		file_layout->setContentsMargins( 0, 0, 0, 0 );
		auto* file_form = new QFormLayout();
		file_form->addRow( QStringLiteral( "Model" ), file_ );
		file_layout->addLayout( file_form );
		auto* buttons = new QHBoxLayout();
		buttons->addWidget( download_ );
		buttons->addWidget( progress_, 1 );
		buttons->addStretch( 1 );
		buttons->addWidget( remove_ );
		file_layout->addLayout( buttons );
		progress_->hide();
		download_->setProperty( "primary", true );

		auto* server_page = new QWidget();
		auto* server_form = new QFormLayout( server_page );
		server_form->setContentsMargins( 0, 0, 0, 0 );
		url_->setPlaceholderText( QStringLiteral( "http://localhost:11434 (Ollama), http://localhost:1234 (LM Studio), https://…" ) );
		server_form->addRow( QStringLiteral( "Address" ), url_ );
		model_->setEditable( true );
		model_->setAccessibleName( QStringLiteral( "Model" ) );
		model_->setInsertPolicy( QComboBox::NoInsert );
		model_->setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Fixed );
		auto* model_row = new QHBoxLayout();
		model_row->addWidget( model_, 1 );
		model_row->addWidget( find_ );
		server_form->addRow( QStringLiteral( "Model" ), model_row );
		key_->setEchoMode( QLineEdit::Password );
		key_->setPlaceholderText( QStringLiteral( "Only if the server asks for one" ) );
		server_form->addRow( QStringLiteral( "Key" ), key_ );

		rows_->addWidget( new QWidget() );
		rows_->addWidget( file_page );
		rows_->addWidget( server_page );
		layout->addWidget( rows_ );

		auto* prompt_form = new QFormLayout( prompt_row_ );
		prompt_form->setContentsMargins( 0, 0, 0, 0 );
		prompt_->setMaximumHeight( 72 );
		prompt_->setTabChangesFocus( true );
		prompt_->setToolTip( QStringLiteral( "What the model is told. {language} is the language's name and {text} the text; without {text}, the text follows as a message of its own." ) );
		prompt_form->addRow( QStringLiteral( "Instructions" ), prompt_ );
		layout->addWidget( prompt_row_ );
		status_->setWordWrap( true );
		status_->setTextFormat( Qt::PlainText );
		status_->hide();
		layout->addWidget( status_ );

		connect( engine_, &QComboBox::currentIndexChanged, this, [this] {
			store();
			showEngine();
		} );
		connect( file_, &QComboBox::activated, this, [this]( int index ) {
			if ( index == file_->count() - 1 )
			{
				chooseFile();
				return;
			}
			store();
			updateState();
		} );
		for ( QLineEdit* edit : { url_, key_, model_->lineEdit() } )
		{
			connect( edit, &QLineEdit::editingFinished, this, [this] {
				store();
				updateState();
			} );
		}
		connect( model_, &QComboBox::activated, this, [this] { store(); } );
		connect( prompt_, &QPlainTextEdit::textChanged, this, [this] { store(); } );
		connect( download_, &QPushButton::clicked, this, [this] { download(); } );
		connect( remove_, &QPushButton::clicked, this, [this] { remove(); } );
		connect( find_, &QPushButton::clicked, this, [this] { findModels(); } );
	}

	void LanguageModelGroup::say( const QString& text )
	{
		status_->setText( text );
		status_->setVisible( !text.isEmpty() );
	}

	const translate::LocalModel* LanguageModelGroup::chosen() const
	{
		return translate::localModel( ss( file_->currentData().toString() ) );
	}

	void LanguageModelGroup::refresh()
	{
		const auto& translation = context_.settings->config().translation;
		loading_                = true;
		engine_->setCurrentIndex( translation.engine == "file" ? model_file : translation.engine == "server" ? server
		                                                                                                     : own_models );
		file_->clear();
		for ( const translate::LocalModel& model : translate::localModels() )
		{
			const QString kind = &model == &translate::localModels().front() ? QStringLiteral( "suggested" ) : QStringLiteral( "bigger, more languages" );
			file_->addItem( QStringLiteral( "%1 (%2, %3)" ).arg( qs( model.name ), kind, translation_install::megabytes( model.bytes ) ), qs( model.file ) );
		}
		if ( !translation.file.empty() && translate::localModel( translation.file ) == nullptr )
		{
			file_->addItem( QFileInfo( qs( translation.file ) ).fileName(), qs( translation.file ) );
		}
		file_->setCurrentIndex( std::max( 0, file_->findData( qs( translation.file ) ) ) );
		file_->addItem( QStringLiteral( "Another GGUF file…" ) );
		const auto fill = []( QLineEdit* edit, const std::string& text ) {
			// Not under the hand of someone typing.
			if ( !edit->hasFocus() )
			{
				edit->setText( qs( text ) );
			}
		};
		fill( url_, translation.server.url );
		fill( key_, translation.server.key );
		fill( model_->lineEdit(), translation.server.model );
		if ( const QString prompt = qs( translation.prompt ); prompt_->toPlainText() != prompt && !prompt_->hasFocus() )
		{
			prompt_->setPlainText( prompt );
		}
		loading_ = false;
		showEngine();
		// Turning the option on or off starts another daemon, whose settings bring this here again.
		context_.client->call( "status", "{}", [this]( const json::Value* status, const QString& ) {
			administrator_ = status != nullptr && ( *status )["run_as_administrator"].asBool();
			updateState();
		} );
	}

	void LanguageModelGroup::store()
	{
		if ( loading_ )
		{
			return;
		}
		auto& translation  = context_.settings->config().translation;
		translation.engine = engine_->currentIndex() == model_file ? "file" : engine_->currentIndex() == server ? "server"
		                                                                                                        : "models";
		translation.file   = ss( file_->currentData().toString() );
		translation.server = { .url = ss( url_->text().trimmed() ), .model = ss( model_->currentText().trimmed() ), .key = ss( key_->text().trimmed() ) };
		translation.prompt = ss( prompt_->toPlainText().trimmed() );
		context_.settings->commit();
	}

	void LanguageModelGroup::showEngine()
	{
		const int engine = engine_->currentIndex();
		rows_->setCurrentIndex( engine );
		rows_->setVisible( engine != own_models );
		// As high as what it shows, not as its highest page.
		for ( int page = 0; page < rows_->count(); ++page )
		{
			rows_->widget( page )->setSizePolicy( QSizePolicy::Preferred, page == engine ? QSizePolicy::Preferred : QSizePolicy::Ignored );
		}
		rows_->adjustSize();
		prompt_row_->setVisible( engine != own_models );
		about_->setVisible( engine != own_models );
		say( {} );
		updateState();
	}

	void LanguageModelGroup::updateState()
	{
		const int engine = engine_->currentIndex();
		if ( engine == model_file )
		{
			const auto*   model   = chosen();
			const QString file    = file_->currentData().toString();
			const bool    here    = QFile::exists( pathOf( translate::localModelPath( ss( file ) ) ) );
			const auto    runner  = translate::runner();
			const bool    runs    = runnerThere();
			std::uint64_t missing = runs ? 0 : runner.bytes;
			missing += model != nullptr && !here ? model->bytes : 0;
			if ( runner.archive.empty() )
			{
				about_->setText( QStringLiteral( "llama.cpp, which runs such a model, has no download for this kind of computer. A server still works." ) );
			}
			else if ( model != nullptr )
			{
				QStringList names;
				for ( const lang::Language* language : lang::languages() )
				{
					if ( model->translates( language->code() ) )
					{
						names << qs( language->name() );
					}
				}
				about_->setText( QStringLiteral( "<a href=\"%1\">%2</a> translates %3 without an internet connection. It uses about %4 of memory while it is loaded. Other languages use the models below. Licence: %5." )
				                         .arg( qs( model->homepage ), qs( model->name ), names.join( QStringLiteral( ", " ) ), translation_install::megabytes( model->memory ), qs( model->licence ) ) );
			}
			else
			{
				about_->setText( QStringLiteral( "llama.cpp runs this file on this computer. The models below translate when it cannot. Only use a file from a source that can be trusted." ) );
			}
			if ( administrator_ )
			{
				// Its daemon starts no program (process::guard()).
				about_->setText( QStringLiteral( "No language model runs on this computer while Run as administrator is on. " ) + about_->text() );
			}
			download_->setVisible( !busy_ && missing > 0 && !runner.archive.empty() );
			download_->setText( QStringLiteral( "Download (%1)" ).arg( translation_install::megabytes( missing ) ) );
			remove_->setVisible( !busy_ && model != nullptr && here );
			prompt_->setPlaceholderText( model != nullptr ? QStringLiteral( "What %1 was trained with" ).arg( qs( model->name ) ) : qs( translate::defaultPrompt().system ) );
			if ( model == nullptr && !file.isEmpty() && !here )
			{
				say( QStringLiteral( "%1 is not there any more." ).arg( QDir::toNativeSeparators( file ) ) );
			}
		}
		else if ( engine == server )
		{
			const auto address = translate::chatAddress( ss( url_->text() ) );
			about_->setText( address && translate::onThisComputer( *address ) ? QStringLiteral( "Text stays on this computer. The models below translate when the server cannot." ) : QStringLiteral( "Every text that is translated is sent to this address, with the key. The models below translate when the server cannot." ) );
			prompt_->setPlaceholderText( qs( translate::defaultPrompt().system ) );
			if ( !url_->text().trimmed().isEmpty() && !address )
			{
				say( qs( address.error().message ) );
			}
			find_->setEnabled( address.has_value() );
		}
	}

	void LanguageModelGroup::chooseFile()
	{
		const QString path = QFileDialog::getOpenFileName( this, QStringLiteral( "Choose a model" ), QStandardPaths::writableLocation( QStandardPaths::DownloadLocation ), QStringLiteral( "GGUF models (*.gguf)" ) );
		if ( !path.isEmpty() )
		{
			context_.settings->config().translation.file = ss( path );
			context_.settings->commit();
		}
		refresh();
	}

	void LanguageModelGroup::download()
	{
		struct File
		{
			QUrl       url;
			QString    target;
			QByteArray sha256;
		};
		std::vector<File> files;
		const auto        runner = translate::runner();
		const QString     packed = pathOf( translate::runnerDirectory() ) + "-" + qs( runner.archive );
		if ( !runnerThere() )
		{
			files.push_back( { .url = QUrl( QStringLiteral( "https://github.com/ggml-org/llama.cpp/releases/download/%1/%2" ).arg( qs( translate::runner_release ), qs( runner.archive ) ) ), .target = packed, .sha256 = qs( runner.sha256 ).toLatin1() } );
		}
		const auto* model = chosen();
		if ( model != nullptr && !QFile::exists( pathOf( translate::localModelPath( model->file ) ) ) )
		{
			files.push_back( { .url = QUrl( qs( model->url ) ), .target = pathOf( translate::localModelPath( model->file ) ), .sha256 = qs( model->sha256 ).toLatin1() } );
		}
		// Its Windows build needs Microsoft's runtime, as ONNX Runtime does.
		const QString redist = vcredist::missing().isEmpty() ? QString() : vcredist::installerPath();
		if ( !redist.isEmpty() )
		{
			files.push_back( { .url = vcredist::url(), .target = redist, .sha256 = {} } );
		}
		if ( busy_ || files.empty() )
		{
			return;
		}
		busy_ = true;
		// The other rows would change what the download is for.
		file_->setEnabled( false );
		progress_->setRange( 0, 0 );
		progress_->show();
		say( QStringLiteral( "Downloading…" ) );
		updateState();
		auto       remaining = std::make_shared<std::size_t>( files.size() );
		auto       failure   = std::make_shared<QString>();
		auto       sizes     = std::make_shared<std::vector<std::pair<qint64, qint64>>>( files.size() );
		const bool unpack    = !runnerThere();
		for ( std::size_t index = 0; index < files.size(); ++index )
		{
			downloader_->download(
					files[index].url,
					files[index].target,
					[this, sizes, index]( qint64 received, qint64 total ) {
						( *sizes )[index] = { received, total };
						std::pair<qint64, qint64> all{ 0, 0 };
						for ( const auto& [file_received, file_total] : *sizes )
						{
							all.first += file_received;
							all.second += file_total;
						}
						showProgress( progress_, all.first, all.second );
					},
					[this, remaining, failure, packed, redist, unpack]( const QString& error ) {
						if ( !error.isEmpty() )
						{
							*failure = error;
						}
						if ( --*remaining > 0 )
						{
							return;
						}
						if ( failure->isEmpty() && unpack )
						{
							*failure = unpackRunner( packed );
						}
						if ( failure->isEmpty() && !redist.isEmpty() )
						{
							say( QStringLiteral( "Installing Microsoft's runtime…" ) );
							vcredist::install( this, redist, [this]( const QString& problem ) { finish( problem ); } );
							return;
						}
						finish( *failure );
					},
					files[index].sha256
			);
		}
	}

	void LanguageModelGroup::finish( const QString& problem )
	{
		busy_ = false;
		file_->setEnabled( true );
		progress_->hide();
		say( problem.isEmpty() ? QStringLiteral( "The model is ready." ) : QStringLiteral( "Download failed: %1" ).arg( problem ) );
		if ( !problem.isEmpty() )
		{
			log::warn( "translation: the language model's download failed: {}", ss( problem ) );
		}
		context_.client->call( "translation.reload" );
		updateState();
	}

	void LanguageModelGroup::remove()
	{
		const auto* model = chosen();
		if ( model == nullptr || !confirm( this, QStringLiteral( "Remove the model" ), QStringLiteral( "%1 (%2) is deleted from this computer. It can be downloaded again." ).arg( qs( model->name ), translation_install::megabytes( model->bytes ) ), QStringLiteral( "Remove" ) ) )
		{
			return;
		}
		// The daemon lets go of the file first: Windows deletes none that is in use.
		context_.client->call( "translation.reload", "{}", [this, model]( const json::Value*, const QString& ) {
			QFile file( pathOf( translate::localModelPath( model->file ) ) );
			say( file.remove() ? QStringLiteral( "Removed %1." ).arg( qs( model->name ) ) : QStringLiteral( "Cannot delete %1: %2" ).arg( QDir::toNativeSeparators( file.fileName() ), file.errorString() ) );
			updateState();
		} );
	}

	void LanguageModelGroup::findModels()
	{
		json::Writer params;
		params.beginObject().field( "url", ss( url_->text().trimmed() ) ).field( "key", ss( key_->text().trimmed() ) ).endObject();
		find_->setEnabled( false );
		say( QStringLiteral( "Asking the server…" ) );
		context_.client->call(
				"translation.server_models",
				params.take(),
				[this]( const json::Value* result, const QString& error ) {
					find_->setEnabled( true );
					if ( result == nullptr )
					{
						say( error );
						return;
					}
					const QString current = model_->currentText();
					{
						const QSignalBlocker blocker( model_ );
						model_->clear();
						for ( const json::Value& name : ( *result )["models"].items() )
						{
							model_->addItem( qs( name.asString() ) );
						}
						model_->setCurrentText( current.isEmpty() ? model_->itemText( 0 ) : current );
					}
					say( model_->count() == 0 ? QStringLiteral( "The server has no models yet." ) : QStringLiteral( "%1 models to choose from." ).arg( model_->count() ) );
					store();
				},
				15000
		);
	}

} // namespace lexiglance::gui
