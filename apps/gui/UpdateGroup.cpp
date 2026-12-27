#include "UpdateGroup.h"

#include "Common.h"
#include "VcRedist.h"

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Log.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Uninstall.h>
#include <lexiglance/core/Version.h>

#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QProcess>
#include <QStandardPaths>
#include <QStyle>
#include <QSysInfo>
#include <QTime>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <filesystem>
#include <memory>
#include <cstdint>
#include <system_error>
#include <utility>

namespace lexiglance::gui
{

	namespace
	{

		using Kind = UpdateGroup::Kind;

		// The app bundle this program runs in (Lexiglance.app/Contents/MacOS/lexiglance); empty when it is not in one.
		QString appBundle()
		{
			const QString here = QCoreApplication::applicationDirPath();
			return here.endsWith( QStringLiteral( ".app/Contents/MacOS" ) ) ? QDir::cleanPath( here + QStringLiteral( "/../.." ) ) : QString();
		}

		Kind installKind()
		{
			const QDir here( QCoreApplication::applicationDirPath() );
			if ( here.exists( QStringLiteral( "../daemon" ) ) )
			{
				return Kind::Source;
			}
#ifdef Q_OS_WIN
			return here.exists( QStringLiteral( "../Uninstall.exe" ) ) ? Kind::WindowsSetup : Kind::WindowsPortable;
#elifdef Q_OS_MACOS
			// Run from the disk image, or from a folder this account cannot change, it cannot replace itself.
			const QString bundle = appBundle();
			return !bundle.isEmpty() && QFileInfo( QFileInfo( bundle ).absolutePath() ).isWritable() ? Kind::MacApp : Kind::Other;
#else
			// Releases for Linux are built for x86-64 only.
			if ( QSysInfo::kernelType() != QStringLiteral( "linux" ) || QSysInfo::currentCpuArchitecture() != QStringLiteral( "x86_64" ) )
			{
				return Kind::Other;
			}
			if ( !qEnvironmentVariableIsEmpty( "APPIMAGE" ) )
			{
				return Kind::AppImage;
			}
			if ( here.absolutePath().startsWith( QStringLiteral( "/usr/" ) ) && QFileInfo::exists( QStringLiteral( "/var/lib/dpkg/info/lexiglance.list" ) ) )
			{
				return Kind::Deb;
			}
			// Asked of rpm and pacman once.
			static const uninstall::Kind package = uninstall::plan( uninstall::Places::current(), true ).kind;
			if ( package == uninstall::Kind::Rpm )
			{
				return Kind::Rpm;
			}
			return package == uninstall::Kind::Pacman ? Kind::Pacman : Kind::Other;
#endif
		}

		// Dev builds from a build tree can put the released build in their place, to try an update and what follows it.
		bool devBuild( Kind kind )
		{
			return kind == Kind::Source && channel != "stable";
		}

		// What a dev build installs for Install release: the build a release makes for this system.
		Kind releaseKind()
		{
#ifdef Q_OS_WIN
			return Kind::WindowsSetup;
#else
			return QSysInfo::kernelType() == QStringLiteral( "linux" ) && QSysInfo::currentCpuArchitecture() == QStringLiteral( "x86_64" ) ? Kind::AppImage : Kind::Other;
#endif
		}

		// The AppImage running, or where a dev build puts the one it installs.
		QString appImagePath()
		{
			const QString running = qEnvironmentVariable( "APPIMAGE" );
			return running.isEmpty() ? qs( ( paths::appImageFolder( ss( QDir::homePath() ) ) / "lexiglance-x86_64.AppImage" ).string() ) : running;
		}

		// The release file this copy updates from; empty when it cannot replace itself.
		QString assetName( Kind kind )
		{
			switch ( kind )
			{
				case Kind::WindowsSetup:
					return QStringLiteral( "lexiglance-windows-setup.exe" );
				case Kind::WindowsPortable:
					return QStringLiteral( "lexiglance-windows-portable.zip" );
				case Kind::AppImage:
					return QStringLiteral( "Lexiglance-x86_64.AppImage" );
				case Kind::MacApp:
					return QStringLiteral( "Lexiglance-macos.dmg" );
				case Kind::Deb:
					return QStringLiteral( "lexiglance-amd64.deb" );
				case Kind::Rpm:
					return QStringLiteral( "lexiglance-x86_64.rpm" );
				case Kind::Pacman:
				case Kind::Source:
				case Kind::Other:
					break;
			}
			return {};
		}

		QString describe( Kind kind )
		{
			switch ( kind )
			{
				case Kind::WindowsSetup:
					return QStringLiteral( "Installed with the Windows setup: updates run the new setup in the background and reopen Lexiglance." );
				case Kind::WindowsPortable:
					return QStringLiteral( "Portable copy: updates unpack the new .zip over this folder and reopen Lexiglance." );
				case Kind::AppImage:
					return QStringLiteral( "AppImage: updates replace %1 and reopen Lexiglance." ).arg( qEnvironmentVariable( "APPIMAGE" ) );
				case Kind::MacApp:
					return QStringLiteral( "Updates replace %1 and reopen Lexiglance." ).arg( appBundle() );
				case Kind::Deb:
					return QStringLiteral( "Installed from the .deb package: updates install the new package and ask for your password." );
				case Kind::Rpm:
					return QStringLiteral( "Installed from the .rpm package: updates install the new package and ask for your password." );
				case Kind::Pacman:
					return QStringLiteral( "Installed from the AUR: update it with your AUR helper, such as paru -Syu or yay -Syu." );
				case Kind::Source:
					return channel != "stable" ? QStringLiteral( "Built from source: update it with git pull and a rebuild, or use Install release to put the newest release in its place." )
					                           : QStringLiteral( "Built from source: update it with git pull and a rebuild." );
				case Kind::Other:
					break;
			}
			return QStringLiteral( "This copy can't update itself. Download gets the newest build for this system." );
		}

		// Installing without asking: not the .deb or the .rpm, whose password prompt would come out of nowhere.
		bool installsAutomatically( Kind kind )
		{
			return kind == Kind::WindowsSetup || kind == Kind::WindowsPortable || kind == Kind::AppImage || kind == Kind::MacApp;
		}

		// The newest build for this system, for copies that cannot replace themselves.
		QUrl downloadPage()
		{
			const QString latest = qs( project_url ) + QStringLiteral( "/releases/latest" );
			if ( QSysInfo::kernelType() == QStringLiteral( "linux" ) && QSysInfo::currentCpuArchitecture() == QStringLiteral( "x86_64" ) )
			{
				return { latest + QStringLiteral( "/download/Lexiglance-x86_64.AppImage" ) };
			}
#ifdef Q_OS_MACOS
			return { latest + QStringLiteral( "/download/Lexiglance-macos.dmg" ) };
#else
			return { latest };
#endif
		}

		QString updateDirectory()
		{
			return qs( ( paths::cacheDir() / "update" ).string() );
		}

		// The checksum SHA256SUMS ("<sha256>  <name>" lines) lists for `name`.
		QByteArray listedChecksum( const QByteArray& sums, const QString& name )
		{
			for ( const QByteArray& line : sums.split( '\n' ) )
			{
				const QList<QByteArray> fields = line.simplified().split( ' ' );
				if ( fields.size() == 2 && ( fields[1] == name.toUtf8() || fields[1] == "*" + name.toUtf8() ) )
				{
					return fields[0].toLower();
				}
			}
			return {};
		}

		QByteArray checksum( const QString& path )
		{
			QFile              file( path );
			QCryptographicHash hash( QCryptographicHash::Sha256 );
			return file.open( QIODevice::ReadOnly ) && hash.addData( &file ) ? hash.result().toHex() : QByteArray();
		}

		// The portable update, run by Windows' PowerShell once this program has ended: this copy's programs end, the new
		// .zip replaces its bin, lib and share (the old ones come back if that fails), and it starts again.
		constexpr const char* portable_script = R"ps(param([string]$Zip, [string]$Target, [int]$Wait, [string]$Program = 'lexiglance.exe', [string]$Arguments)
$ErrorActionPreference = 'Stop'
$log = Join-Path ([IO.Path]::GetTempPath()) 'lexiglance-update.log'
$prefix = $Target.TrimEnd('\') + '\'
try {
    Wait-Process -Id $Wait -Timeout 30 -ErrorAction SilentlyContinue
    $unpacked = Join-Path ([IO.Path]::GetTempPath()) 'lexiglance-update'
    if (Test-Path $unpacked) { Remove-Item $unpacked -Recurse -Force }
    Expand-Archive -LiteralPath $Zip -DestinationPath $unpacked -Force
    $from = if (Test-Path (Join-Path $unpacked 'bin')) { $unpacked } else { (Get-ChildItem $unpacked -Directory | Select-Object -First 1).FullName }
    # The daemon asked to quit first: one running as administrator cannot be ended from here (nor its path read).
    $ctl = Join-Path $Target 'bin\lexiglancectl.exe'
    if (Test-Path $ctl) {
        Start-Process -FilePath $ctl -ArgumentList 'quit' -WindowStyle Hidden -PassThru | Wait-Process -Timeout 8 -ErrorAction SilentlyContinue
        Get-Process lexiglanced -ErrorAction SilentlyContinue | Wait-Process -Timeout 6 -ErrorAction SilentlyContinue
    }
    Get-Process lexiglance, lexiglanced, lexiglancectl -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -and $_.Path.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase) } | Stop-Process -Force
    Start-Sleep -Milliseconds 500
    $parts = 'bin', 'lib', 'share'
    foreach ($part in $parts) { $old = Join-Path $Target $part; if (Test-Path $old) { Rename-Item $old "$part.old" } }
    try {
        Copy-Item -Path (Join-Path $from '*') -Destination $Target -Recurse -Force
    } catch {
        foreach ($part in $parts) {
            $new = Join-Path $Target $part
            if (Test-Path "$new.old") { if (Test-Path $new) { Remove-Item $new -Recurse -Force }; Rename-Item "$new.old" $part }
        }
        throw
    }
    foreach ($part in $parts) { $old = Join-Path $Target "$part.old"; if (Test-Path $old) { Remove-Item $old -Recurse -Force } }
    Remove-Item $unpacked -Recurse -Force -ErrorAction SilentlyContinue
} catch {
    Add-Content -Path $log -Value "$(Get-Date): $_"
}
if ($Arguments) { Start-Process -FilePath (Join-Path $Target "bin\$Program") -ArgumentList $Arguments } else { Start-Process -FilePath (Join-Path $Target "bin\$Program") }
)ps";

		// The macOS update, run by the shell: the disk image opened where nobody sees it, its app copied beside this one and
		// swapped in for it. A failed copy changes nothing, a failed swap puts this one back.
		constexpr const char* mac_script = R"sh(set -e
mount=$1 image=$2 app=$3
trap 'hdiutil detach -quiet -force "$mount" 2>/dev/null; rm -rf "$app.update"' EXIT
hdiutil attach -nobrowse -readonly -noautoopen -mountpoint "$mount" "$image" >/dev/null
rm -rf "$app.update" "$app.old"
ditto "$mount/Lexiglance.app" "$app.update"
mv "$app" "$app.old"
mv "$app.update" "$app" || { mv "$app.old" "$app"; exit 1; }
rm -rf "$app.old" || true
)sh";

		// The .deb and .rpm update, run by the shell as root: a program of the user could change the download while the
		// password is typed, so root checks and installs a copy only it can write.
		constexpr const char* package_script = R"sh(set -e
file=$1 sha256=$2
shift 2
folder=$(mktemp -d)
trap 'rm -rf "$folder"' EXIT
copy=$folder/${file##*/}
install -m 644 -- "$file" "$copy"
echo "$sha256  $copy" | sha256sum -c --status || { echo "the download changed before it was installed" >&2; exit 1; }
# Only now: "$file" could have been a link to a file that only root may read. apt reads the package as its own user.
chmod 755 "$folder"
"$@" "$copy"
)sh";

		void repolish( QWidget* widget )
		{
			widget->style()->unpolish( widget );
			widget->style()->polish( widget );
		}

	} // namespace

	UpdateGroup::UpdateGroup( QWidget* parent, bool background ) :
		QGroupBox( QStringLiteral( "Updates" ), parent ),
		downloader_( new Downloader( this ) ),
		status_( new QLabel() ),
		note_( new QLabel() ),
		look_( new QPushButton( QStringLiteral( "Check now" ) ) ),
		update_( new QPushButton() ),
		automatic_( new QCheckBox() ),
		progress_( new QProgressBar() ),
		background_( background )
	{
		const Kind kind   = installKind();
		auto*      layout = new QVBoxLayout( this );
		auto*      row    = new QHBoxLayout();
		status_->setWordWrap( true );
		status_->setTextFormat( Qt::PlainText );
		status_->setTextInteractionFlags( Qt::TextSelectableByMouse );
		row->addWidget( status_, 1 );
		row->addWidget( look_ );
		row->addWidget( update_ );
		layout->addLayout( row );
		progress_->hide();
		layout->addWidget( progress_ );
		automatic_->setText( installsAutomatically( kind ) ? QStringLiteral( "Install updates automatically" ) : QStringLiteral( "Check for updates automatically" ) );
		automatic_->setToolTip( QStringLiteral( "Looks for a new version when Lexiglance starts, when these settings open and every hour." ) );
		layout->addWidget( automatic_ );
		note_->setText( describe( kind ) );
		note_->setTextFormat( Qt::PlainText );
		note_->setWordWrap( true );
		note_->setEnabled( false );
		layout->addWidget( note_ );

		auto memory = applicationMemory();
		automatic_->setChecked( memory.value( QStringLiteral( "update/automatic" ), true ).toBool() );
		status_->setText( QStringLiteral( "You have Lexiglance %1." ).arg( qs( version ) ) );
		if ( background_ )
		{
			// Only when updates are automatic, and only where they need no questions. What comes after an update (its
			// message, Microsoft's runtime) waits for the window to open.
			QTimer::singleShot( 0, this, [this] {
				if ( !automatic_->isChecked() || !installsAutomatically( installKind() ) )
				{
					done();
					return;
				}
				log::info( "update: looking for a newer version in the background" );
				update( true );
			} );
			return;
		}
		// Started again by an update: it took.
		if ( memory.value( QStringLiteral( "update/installing" ) ).toString() == qs( version ) )
		{
			memory.remove( QStringLiteral( "update/installing" ) );
			QDir( updateDirectory() ).removeRecursively();
			status_->setText( QStringLiteral( "Updated to Lexiglance %1." ).arg( qs( version ) ) );
			// What changed, when the window is next shown.
			memory.setValue( QStringLiteral( "update/changes" ), qs( version ) );
			ensureVcRedist();
		}
		showState();

		connect( update_, &QPushButton::clicked, this, [this] { update( false ); } );
		connect( look_, &QPushButton::clicked, this, [this] {
			if ( automatic_->isChecked() )
			{
				runAutomatically();
			}
			else
			{
				check();
			}
		} );
		connect( automatic_, &QCheckBox::toggled, this, [this]( bool on ) {
			applicationMemory().setValue( QStringLiteral( "update/automatic" ), on );
			runAutomatically();
		} );
		// By the clock: one long timer stands still while the computer sleeps, and a look that failed (no network yet after
		// waking) would wait all of it again.
		auto* timer = new QTimer( this );
		timer->setInterval( 60 * 1000 );
		connect( timer, &QTimer::timeout, this, [this] {
			if ( updateCheckDue( QDateTime::currentSecsSinceEpoch(), looked_, failed_, isVisible() ) )
			{
				runAutomatically();
			}
		} );
		timer->start();
		// Not while everything else starts.
		QTimer::singleShot( 20000, this, [this] {
			if ( looked_ == 0 )
			{
				runAutomatically();
			}
		} );
	}

	void UpdateGroup::showEvent( QShowEvent* event )
	{
		QGroupBox::showEvent( event );
		// Not again for someone going back and forth between the pages, nor for a picture of the page.
		if ( QDateTime::currentSecsSinceEpoch() - looked_ >= 60 && !QCoreApplication::arguments().contains( QStringLiteral( "--screenshot" ) ) )
		{
			// Once the window is up, which an update may end.
			QTimer::singleShot( 0, this, [this] { runAutomatically(); } );
		}
	}

	void UpdateGroup::simulate( const QString& latest, bool installed )
	{
		if ( installed )
		{
			status_->setText( QStringLiteral( "Updated to Lexiglance %1." ).arg( latest ) );
			return;
		}
		latest_  = latest;
		checked_ = QTime::currentTime().toString( QStringLiteral( "HH:mm" ) );
		showState();
	}

	void UpdateGroup::runAutomatically()
	{
		if ( !automatic_->isChecked() || busy_ )
		{
			return;
		}
		// An update ends this program, and every download in it.
		if ( installsAutomatically( installKind() ) && Downloader::running() == 0 )
		{
			update( true );
		}
		else
		{
			check();
		}
	}

	void UpdateGroup::check( std::function<void()> then )
	{
		status_->setText( QStringLiteral( "Looking for a newer version..." ) );
		looked_          = QDateTime::currentSecsSinceEpoch();
		failed_          = false;
		auto       found = std::make_shared<std::function<void()>>( std::move( then ) );
		const auto take  = [this, found]( const QString& tag ) {
			latest_  = tag.startsWith( 'v' ) ? tag.mid( 1 ) : tag;
			checked_ = QTime::currentTime().toString( QStringLiteral( "HH:mm" ) );
			showState();
			if ( *found )
			{
				( *found )();
			}
		};
		downloader_->resolve( QUrl( qs( project_url ) + QStringLiteral( "/releases/latest" ) ), [this, take]( const QUrl& url, const QString& error ) {
			// It leads to the newest release's page, .../releases/tag/v1.0.2.
			const QString path = url.path();
			if ( error.isEmpty() && path.contains( QStringLiteral( "/releases/tag/" ) ) && !path.section( '/', -1 ).isEmpty() )
			{
				take( path.section( '/', -1 ) );
				return;
			}
			// A proxy or a changed page in the way: GitHub's API says the same.
			log::info( "update: the release page gave no version ({}); asking GitHub's API", ss( error.isEmpty() ? url.toString() : error ) );
			const QString api = qs( project_url ).replace( QStringLiteral( "https://github.com/" ), QStringLiteral( "https://api.github.com/repos/" ) ) + QStringLiteral( "/releases/latest" );
			downloader_->fetch( QUrl( api ), [this, take, error]( const QByteArray& answer, const QString& api_error ) {
				auto          document = json::Document::parse( answer.toStdString() );
				const QString tag      = document ? qs( document->root()["tag_name"].asString() ) : QString();
				if ( !api_error.isEmpty() || tag.isEmpty() )
				{
					failed_ = true;
					fail( QStringLiteral( "Couldn't check for the newest version: %1" ).arg( !error.isEmpty() ? error : !api_error.isEmpty() ? api_error
					                                                                                                                         : QStringLiteral( "no release is published" ) ) );
					return;
				}
				take( tag );
			} );
		} );
	}

	void UpdateGroup::update( bool automatic )
	{
		Kind kind = installKind();
		// Only when asked: a dev build is never replaced in the background.
		if ( devBuild( kind ) && !background_ )
		{
			kind = releaseKind();
		}
		if ( kind == Kind::Other && !background_ )
		{
			QDesktopServices::openUrl( downloadPage() );
			return;
		}
		if ( assetName( kind ).isEmpty() || busy_ )
		{
			done();
			return;
		}
		// One update at a time, whichever copy of this program runs it (the window and a background one, say).
		QDir().mkpath( updateDirectory() );
		lock_ = std::make_unique<QLockFile>( updateDirectory() + QStringLiteral( "/update.lock" ) );
		lock_->setStaleLockTime( 2 * 60 * 60 * 1000 );
		if ( !lock_->tryLock( 0 ) )
		{
			lock_.reset();
			status_->setText( QStringLiteral( "Another update is already running." ) );
			done();
			return;
		}
		setBusy( true );
		check( [this, automatic, kind] {
			if ( automatic )
			{
				// An update that did not take (this is still the older version) is not tried on its own again for a day.
				const auto memory       = applicationMemory();
				const bool tried_before = memory.value( QStringLiteral( "update/installing" ) ).toString() == latest_ && QDateTime::currentSecsSinceEpoch() - memory.value( QStringLiteral( "update/started" ) ).toLongLong() < 24LL * 60 * 60;
				if ( !olderVersion( qs( version ), latest_ ) || tried_before )
				{
					setBusy( false );
					lock_.reset();
					done();
					return;
				}
				log::info( "update: installing Lexiglance {} over {}", ss( latest_ ), version );
			}
			download( kind, automatic );
		} );
	}

	void UpdateGroup::download( Kind kind, bool automatic )
	{
		const QString name = assetName( kind );
		const QString base = qs( project_url ) + QStringLiteral( "/releases/download/v%1/" ).arg( latest_ );
		// Next to the AppImage, to replace it in one step; elsewhere with the other downloads.
		const QString target = kind == Kind::AppImage ? appImagePath() + QStringLiteral( ".update" ) : updateDirectory() + "/" + name;
		QDir().mkpath( QFileInfo( target ).absolutePath() );
		status_->setText( QStringLiteral( "Downloading %1..." ).arg( name ) );
		downloader_->fetch( QUrl( base + QStringLiteral( "SHA256SUMS" ) ), [this, kind, automatic, name, base, target]( const QByteArray& sums, const QString& error ) {
			const QByteArray expected = listedChecksum( sums, name );
			if ( !error.isEmpty() || expected.isEmpty() )
			{
				fail( QStringLiteral( "Update failed: %1" ).arg( error.isEmpty() ? QStringLiteral( "the release has no checksum for %1" ).arg( name ) : error ) );
				return;
			}
			downloader_->download(
					QUrl( base + name ),
					target,
					[this]( qint64 received, qint64 total ) { showProgress( progress_, received, total ); },
					[this, kind, automatic, target, expected]( const QString& download_error ) {
						if ( !download_error.isEmpty() )
						{
							fail( QStringLiteral( "Update failed: %1" ).arg( download_error ) );
							return;
						}
						if ( automatic && Downloader::running() > 0 )
						{
							// One was started meanwhile: the next look installs it.
							QFile::remove( target );
							progress_->hide();
							setBusy( false );
							lock_.reset();
							showState();
							return;
						}
						if ( checksum( target ) != expected )
						{
							QFile::remove( target );
							fail( QStringLiteral( "Update failed: the download was damaged (its checksum doesn't match). Try again." ) );
							return;
						}
						install( kind, target, expected );
					}
			);
		} );
	}

	void UpdateGroup::install( Kind kind, const QString& file, const QByteArray& sha256 )
	{
		// The new version starts as this one is: hidden in the tray, or showing these updates.
		const bool  tray      = !window()->isVisible();
		QStringList arguments = tray ? QStringList{ QStringLiteral( "--tray" ) } : QStringList{ QStringLiteral( "--page" ), QStringLiteral( "overview" ) };
		arguments << QStringLiteral( "--updated" );
		{
			auto memory = applicationMemory();
			memory.setValue( QStringLiteral( "update/installing" ), latest_ );
			memory.setValue( QStringLiteral( "update/started" ), QDateTime::currentSecsSinceEpoch() );
		}
		status_->setText( QStringLiteral( "Installing Lexiglance %1..." ).arg( latest_ ) );
		progress_->hide();

		switch ( kind )
		{
			case Kind::WindowsSetup:
			{
				// The setup ends this program and its daemon, installs without a window and opens the new version: as
				// this one ran, or only the daemon after an update in the background.
				QString relaunch = tray ? QStringLiteral( "/relaunch=tray" ) : QStringLiteral( "/relaunch=window" );
				if ( background_ )
				{
					relaunch = QStringLiteral( "/relaunch=daemon" );
				}
				if ( !QProcess::startDetached( file, { QStringLiteral( "/S" ), relaunch } ) )
				{
					fail( QStringLiteral( "Update failed: cannot start %1" ).arg( file ) );
					return;
				}
				QApplication::quit();
				return;
			}

			case Kind::WindowsPortable:
			{
				const QString script = updateDirectory() + QStringLiteral( "/update-portable.ps1" );
				QFile         out( script );
				if ( !out.open( QIODevice::WriteOnly | QIODevice::Truncate ) || out.write( portable_script ) < 0 )
				{
					fail( QStringLiteral( "Update failed: cannot write %1" ).arg( script ) );
					return;
				}
				out.close();
				const QString powershell = qEnvironmentVariable( "SystemRoot", QStringLiteral( "C:\\Windows" ) ) + QStringLiteral( "\\System32\\WindowsPowerShell\\v1.0\\powershell.exe" );
				const QString root       = QDir( QCoreApplication::applicationDirPath() + QStringLiteral( "/.." ) ).absolutePath();
				if ( !QProcess::startDetached( powershell, { QStringLiteral( "-NoProfile" ), QStringLiteral( "-ExecutionPolicy" ), QStringLiteral( "Bypass" ), QStringLiteral( "-WindowStyle" ), QStringLiteral( "Hidden" ), QStringLiteral( "-File" ), QDir::toNativeSeparators( script ), QStringLiteral( "-Zip" ), QDir::toNativeSeparators( file ), QStringLiteral( "-Target" ), QDir::toNativeSeparators( root ), QStringLiteral( "-Wait" ), QString::number( QCoreApplication::applicationPid() ), QStringLiteral( "-Program" ), background_ ? QStringLiteral( "lexiglanced.exe" ) : QStringLiteral( "lexiglance.exe" ), QStringLiteral( "-Arguments" ), background_ ? QString() : arguments.join( ' ' ) } ) )
				{
					fail( QStringLiteral( "Update failed: cannot start PowerShell" ) );
					return;
				}
				QApplication::quit();
				return;
			}

			case Kind::AppImage:
			{
				const QString appimage = appImagePath();
				QFile::setPermissions( file, QFile::permissions( appimage ) | QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner );
				// One step: the running AppImage keeps its old file until it ends.
				std::error_code ec;
				std::filesystem::rename( std::filesystem::path( ss( file ) ), std::filesystem::path( ss( appimage ) ), ec );
				if ( ec )
				{
					QFile::remove( file );
					fail( QStringLiteral( "Update failed: cannot replace %1 (%2)" ).arg( appimage, qs( ec.message() ) ) );
					return;
				}
				// A dev build's daemon gives way to the AppImage's as well.
				if ( qEnvironmentVariableIsEmpty( "APPIMAGE" ) && !background_ )
				{
					startAppImage( appimage, { QStringLiteral( "--daemon" ), QStringLiteral( "--replace" ) } );
				}
				// After an update in the background only the daemon, in place of the one still running from the old file.
				startAppImage( appimage, background_ ? QStringList{ QStringLiteral( "--daemon" ), QStringLiteral( "--replace" ) } : arguments );
				QApplication::quit();
				return;
			}

			case Kind::MacApp:
			{
				const QString mount = updateDirectory() + QStringLiteral( "/mount" );
				QDir().mkpath( mount );
				auto* installer = new QProcess( this );
				connect( installer, &QProcess::errorOccurred, this, [this, installer]( QProcess::ProcessError error ) {
					if ( error == QProcess::FailedToStart )
					{
						installer->deleteLater();
						fail( QStringLiteral( "Update failed: cannot start the shell (%1)" ).arg( installer->errorString() ) );
					}
				} );
				connect( installer, &QProcess::finished, this, [this, installer, arguments]( int code, QProcess::ExitStatus status ) {
					installer->deleteLater();
					if ( status != QProcess::NormalExit || code != 0 )
					{
						const QString output = QString::fromLocal8Bit( installer->readAllStandardError() ).trimmed().section( '\n', -1 );
						fail( QStringLiteral( "Update failed: %1" ).arg( output.isEmpty() ? QStringLiteral( "exit code %1" ).arg( code ) : output ) );
						return;
					}
					// After an update in the background only the daemon, in place of the one still running from the old app.
					QProcess::startDetached( appBundle() + QStringLiteral( "/Contents/MacOS/lexiglance" ), background_ ? QStringList{ QStringLiteral( "--daemon" ), QStringLiteral( "--replace" ) } : arguments );
					QApplication::quit();
				} );
				installer->start( QStringLiteral( "/bin/sh" ), { QStringLiteral( "-c" ), QString::fromUtf8( mac_script ), QStringLiteral( "sh" ), mount, file, appBundle() } );
				return;
			}

			case Kind::Deb:
			case Kind::Rpm:
			{
				const bool    deb    = kind == Kind::Deb;
				const QString tool   = deb ? QStringLiteral( "apt-get" ) : QStringLiteral( "rpm" );
				const QString pkexec = QStandardPaths::findExecutable( QStringLiteral( "pkexec" ) );
				if ( pkexec.isEmpty() )
				{
					fail( QStringLiteral( "Update failed: installing needs pkexec, which isn't installed. Install %1 with %2 instead." ).arg( file, tool ) );
					return;
				}
				auto* installer = new QProcess( this );
				// A failed start never emits finished().
				connect( installer, &QProcess::errorOccurred, this, [this, installer]( QProcess::ProcessError error ) {
					if ( error == QProcess::FailedToStart )
					{
						installer->deleteLater();
						fail( QStringLiteral( "Update failed: cannot start pkexec (%1)" ).arg( installer->errorString() ) );
					}
				} );
				connect( installer, &QProcess::finished, this, [this, installer, arguments, tool]( int code, QProcess::ExitStatus status ) {
					installer->deleteLater();
					if ( status != QProcess::NormalExit || code != 0 )
					{
						// pkexec: 126 when the password dialog was dismissed, 127 when it was wrong.
						const QString output = QString::fromLocal8Bit( installer->readAllStandardError() ).trimmed().section( '\n', -1 );
						fail( code == 126 || code == 127 ? QStringLiteral( "Update cancelled, as no password was given." ) : QStringLiteral( "Update failed: %1: %2" ).arg( tool, output ) );
						return;
					}
					QProcess::startDetached( QCoreApplication::applicationFilePath(), arguments );
					QApplication::quit();
				} );
				// The same version again, or an older one, goes in as well (Update installs the newest even when it is this).
				// The .rpm has no signature, and rpm 6 refuses it for that: the script checks its checksum instead.
				const QStringList command = deb ? QStringList{ tool, QStringLiteral( "install" ), QStringLiteral( "--reinstall" ), QStringLiteral( "--allow-downgrades" ), QStringLiteral( "-y" ) }
				                                : QStringList{ tool, QStringLiteral( "--upgrade" ), QStringLiteral( "--replacepkgs" ), QStringLiteral( "--oldpackage" ), QStringLiteral( "--nosignature" ) };
				installer->start( pkexec, QStringList{ QStringLiteral( "/bin/sh" ), QStringLiteral( "-c" ), QString::fromUtf8( package_script ), QStringLiteral( "sh" ), file, QString::fromLatin1( sha256 ) } + command );
				return;
			}

			case Kind::Pacman:
			case Kind::Source:
			case Kind::Other:
				setBusy( false );
				return;
		}
	}

	void UpdateGroup::showState()
	{
		const Kind    kind    = installKind();
		const QString current = qs( version );
		const bool    newer   = !latest_.isEmpty() && olderVersion( current, latest_ );
		const bool    ahead   = !latest_.isEmpty() && olderVersion( latest_, current );
		if ( !latest_.isEmpty() )
		{
			if ( newer )
			{
				status_->setText( QStringLiteral( "Lexiglance %1 is out. You have %2." ).arg( latest_, current ) );
			}
			else if ( ahead )
			{
				status_->setText( QStringLiteral( "You have Lexiglance %1, newer than the latest release (%2)." ).arg( current, latest_ ) );
			}
			else
			{
				status_->setText( QStringLiteral( "Lexiglance %1 is up to date. Checked at %2." ).arg( current, checked_ ) );
			}
		}

		update_->setVisible( ( kind != Kind::Source && kind != Kind::Pacman ) || devBuild( kind ) );
		if ( devBuild( kind ) )
		{
			update_->setText( latest_.isEmpty() ? QStringLiteral( "Install release" ) : QStringLiteral( "Install release %1" ).arg( latest_ ) );
			update_->setToolTip( QStringLiteral( "Dev build: downloads the newest release for this system and installs it in place of this build" ) );
			update_->setProperty( "primary", false );
			repolish( update_ );
			return;
		}
		if ( kind == Kind::Other )
		{
			update_->setText( QStringLiteral( "Download the latest" ) );
		}
		else if ( latest_.isEmpty() )
		{
			update_->setText( QStringLiteral( "Update to the latest" ) );
		}
		else
		{
			QString action;
			if ( newer )
			{
				action = QStringLiteral( "Update to %1" );
			}
			else if ( ahead )
			{
				action = QStringLiteral( "Install %1" );
			}
			else
			{
				action = QStringLiteral( "Reinstall %1" );
			}
			update_->setText( action.arg( latest_ ) );
		}
		update_->setToolTip( kind == Kind::Other ? QStringLiteral( "Opens the download page of the newest release for this system" ) : QStringLiteral( "Downloads %1 from the newest release and installs it, even if it's the version you have" ).arg( assetName( kind ) ) );
		update_->setProperty( "primary", newer );
		repolish( update_ );
	}

	void UpdateGroup::fail( const QString& message )
	{
		log::warn( "update: {}", ss( message ) );
		status_->setText( message );
		progress_->hide();
		setBusy( false );
		lock_.reset();
		done();
	}

	void UpdateGroup::done() const
	{
		if ( background_ )
		{
			QApplication::quit();
		}
	}

	void UpdateGroup::setBusy( bool busy )
	{
		busy_ = busy;
		look_->setEnabled( !busy );
		update_->setEnabled( !busy );
	}

	void UpdateGroup::ensureVcRedist()
	{
#ifdef Q_OS_WIN
		if ( vcredist::missing().isEmpty() )
		{
			return;
		}
		const QString installer = vcredist::installerPath();
		status_->setText( QStringLiteral( "Updated to Lexiglance %1. Downloading the Visual C++ Redistributable, which OCR needs..." ).arg( qs( version ) ) );
		progress_->show();
		setBusy( true );
		downloader_->download(
				vcredist::url(),
				installer,
				[this]( qint64 received, qint64 total ) { showProgress( progress_, received, total ); },
				[this, installer]( const QString& error ) {
					progress_->hide();
					setBusy( false );
					if ( !error.isEmpty() )
					{
						log::warn( "update: Visual C++ Redistributable download failed ({})", ss( error ) );
						status_->setText( QStringLiteral( "Updated to Lexiglance %1. OCR still needs the Visual C++ Redistributable (Overview → Health)." ).arg( qs( version ) ) );
						return;
					}
					status_->setText( QStringLiteral( "Updated to Lexiglance %1. Installing the Visual C++ Redistributable. Windows will ask for permission." ).arg( qs( version ) ) );
					vcredist::install( this, installer, [this]( const QString& problem ) {
						if ( !problem.isEmpty() )
						{
							log::warn( "update: Visual C++ Redistributable not installed ({})", ss( problem ) );
							status_->setText( QStringLiteral( "Updated to Lexiglance %1. %2" ).arg( qs( version ), problem ) );
							return;
						}
						log::info( "update: Visual C++ Redistributable installed; restarting the daemon" );
						status_->setText( QStringLiteral( "Updated to Lexiglance %1. Visual C++ Redistributable installed." ).arg( qs( version ) ) );
						// Windows only finds the new libraries in a process that starts after they are there.
						QProcess::startDetached( daemonExecutable(), { QStringLiteral( "--replace" ) } );
					} );
				}
		);
#else
		( void )this;
#endif
	}

} // namespace lexiglance::gui
