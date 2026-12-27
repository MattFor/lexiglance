#include "OcrInstall.h"

#include "VcRedist.h"

#include <lexiglance/core/Paths.h>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMessageBox>
#include <QProcess>
#include <QSysInfo>

#include <algorithm>
#include <filesystem>
#include <string_view>
#include <system_error>

namespace lexiglance::gui::ocr_install
{

	namespace
	{

		constexpr auto onnx_runtime_version = "1.30.0";
		constexpr auto paddle_models        = "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.9.2/onnx/PP-OCRv6/";

#ifdef Q_OS_WIN
		constexpr auto runtime_library = "onnxruntime.dll";
		constexpr auto archive_suffix  = ".zip";
#elifdef Q_OS_MACOS
		constexpr auto runtime_library = "libonnxruntime.dylib";
		constexpr auto archive_suffix  = ".tgz";
		// Microsoft's last build for Intel Macs; Apple silicon gets onnx_runtime_version.
		constexpr auto onnx_runtime_intel_mac = "1.23.2";
#else
		constexpr auto runtime_library = "libonnxruntime.so";
		constexpr auto archive_suffix  = ".tgz";
#endif

	} // namespace

	QString ocrPath( const char* name )
	{
		return QString::fromStdString( ( paths::ocrDir() / name ).string() );
	}

	QString runtimeLibraryName()
	{
		return QString::fromUtf8( runtime_library );
	}

	std::vector<std::pair<QUrl, QString>> paddleFiles( std::span<const lang::Language* const> languages )
	{
		const QString                         models = ocrPath( "paddle" );
		std::vector<std::pair<QUrl, QString>> files{ { QUrl( QLatin1String( paddle_models ) + QStringLiteral( "det/PP-OCRv6_det_small.onnx" ) ), models + "/det.onnx" } };
		if ( std::ranges::any_of( languages, []( const lang::Language* language ) { return language->ocrModels().paddle.empty(); } ) )
		{
			files.emplace_back( QUrl( QLatin1String( paddle_models ) + QStringLiteral( "rec/PP-OCRv6_rec_small.onnx" ) ), models + "/rec.onnx" );
		}
		for ( const lang::Language* language : languages )
		{
			const auto    ocr    = language->ocrModels();
			const QString target = models + "/" + QString::fromUtf8( ocr.paddleFile().data(), static_cast<qsizetype>( ocr.paddleFile().size() ) );
			// One that came with an add-on is nowhere to be had but there.
			if ( ocr.paddle.empty() || ocr.bundled() || std::ranges::any_of( files, [&]( const auto& file ) { return file.second == target; } ) )
			{
				continue;
			}
			const auto source = lang::paddleSource( ocr.paddle );
			files.emplace_back( QUrl( QString::fromStdString( source.url ) ), target );
			if ( !source.characters.empty() )
			{
				files.emplace_back( QUrl( QString::fromStdString( source.characters ) ), target.chopped( 5 ) + ".txt" );
			}
		}
		return files;
	}

	bool paddleInstalled( std::span<const lang::Language* const> languages )
	{
		return std::ranges::all_of( paddleFiles( languages ), []( const auto& file ) { return QFile::exists( file.second ); } );
	}

	bool paddleOutdated( std::span<const lang::Language* const> languages )
	{
		const QString models = ocrPath( "paddle" ) + "/";
		const auto    there  = [&]( std::string_view file ) { return !file.empty() && QFile::exists( models + QString::fromUtf8( file.data(), static_cast<qsizetype>( file.size() ) ) ); };
		return std::ranges::any_of( languages, [&]( const lang::Language* language ) { return there( language->ocrModels().replaces ) && !there( language->ocrModels().paddleFile() ); } );
	}

	std::vector<std::pair<QUrl, QString>> toDownload( std::vector<std::pair<QUrl, QString>> files )
	{
		if ( !std::ranges::all_of( files, []( const auto& file ) { return QFile::exists( file.second ); } ) )
		{
			std::erase_if( files, []( const auto& file ) { return QFile::exists( file.second ); } );
		}
		return files;
	}

	std::vector<std::pair<QUrl, QString>> missingOnly( std::vector<std::pair<QUrl, QString>> files )
	{
		std::erase_if( files, []( const auto& file ) { return QFile::exists( file.second ); } );
		return files;
	}

	QString runtimeArchive()
	{
		const QString cpu = QSysInfo::currentCpuArchitecture();
		if ( QSysInfo::kernelType() == QStringLiteral( "winnt" ) )
		{
			if ( cpu == QStringLiteral( "x86_64" ) )
			{
				return QStringLiteral( "onnxruntime-win-x64-" ) + onnx_runtime_version;
			}
			if ( cpu == QStringLiteral( "arm64" ) )
			{
				return QStringLiteral( "onnxruntime-win-arm64-" ) + onnx_runtime_version;
			}
			return {};
		}
		if ( QSysInfo::kernelType() == QStringLiteral( "darwin" ) )
		{
#ifdef Q_OS_MACOS
			if ( cpu == QStringLiteral( "arm64" ) )
			{
				return QStringLiteral( "onnxruntime-osx-arm64-" ) + onnx_runtime_version;
			}
			if ( cpu == QStringLiteral( "x86_64" ) )
			{
				return QStringLiteral( "onnxruntime-osx-x86_64-" ) + onnx_runtime_intel_mac;
			}
#endif
			return {};
		}
		if ( QSysInfo::kernelType() != QStringLiteral( "linux" ) )
		{
			return {};
		}
		if ( cpu == QStringLiteral( "x86_64" ) )
		{
			return QStringLiteral( "onnxruntime-linux-x64-" ) + onnx_runtime_version;
		}
		if ( cpu == QStringLiteral( "arm64" ) )
		{
			return QStringLiteral( "onnxruntime-linux-aarch64-" ) + onnx_runtime_version;
		}
		return {};
	}

	QByteArray checksum( const QString& name )
	{
		// From GitHub's release page, RapidOCR's default_models.yaml, Hugging Face and Microsoft's own link: a new version
		// of a file needs its new checksum here.
		static const QHash<QString, QByteArray> checksums{
			{ QStringLiteral( "onnxruntime-win-x64-1.30.0.zip" ), "c6ba983baf5681af108599675d2a89c2d145512d02de28aed0bff177cd0ba949" },
			{ QStringLiteral( "onnxruntime-win-arm64-1.30.0.zip" ), "e53db8a50b23ae35be901cc93428baf997dc8d420333b097b2eae53d3ea9f2d3" },
			{ QStringLiteral( "onnxruntime-osx-arm64-1.30.0.tgz" ), "6ebb5062a934537c352937821f9fe9718e7de1a2db1122a93dd363ffd53a7012" },
			{ QStringLiteral( "onnxruntime-osx-x86_64-1.23.2.tgz" ), "d10359e16347b57d9959f7e80a225a5b4a66ed7d7e007274a15cae86836485a6" },
			{ QStringLiteral( "onnxruntime-linux-x64-1.30.0.tgz" ), "a5ed5a3cac51fbb2e90da632ae43d19212faaa20e76484e62bcb7c23ddb3b3fd" },
			{ QStringLiteral( "onnxruntime-linux-aarch64-1.30.0.tgz" ), "e16a27a8ed330bbc698df7330b0cf56e722f354e3bcc92118682c74ef3c3e3da" },
			{ QStringLiteral( "PP-OCRv6_det_small.onnx" ), "090f04abcd9d9a7498bc4ebf677e4cb9bdce1fe4197ddb7e529f1ef44e1ff94f" },
			{ QStringLiteral( "PP-OCRv6_rec_small.onnx" ), "6f327246b50388f3c176ae304bd95767ea6dc0c9ae92153ef8cbe210b3c14884" },
			{ QStringLiteral( "korean_PP-OCRv5_rec_mobile.onnx" ), "cd6e2ea50f6943ca7271eb8c56a877a5a90720b7047fe9c41a2e541a25773c9b" },
			{ QStringLiteral( "el_PP-OCRv5_rec_mobile.onnx" ), "b4368bccd557123c702b7549fee6cd1e94b581337d1c9b65310f109131542b7f" },
			{ QStringLiteral( "eslav_PP-OCRv5_rec_mobile.onnx" ), "08705d6721849b1347d26187f15a5e362c431963a2a62bfff4feac578c489aab" },
			{ QStringLiteral( "cyrillic_PP-OCRv5_rec_mobile.onnx" ), "90f761b4bfcce0c8c561c0cb5c887b0971d3ec01c32164bdf7374a35b0982711" },
			{ QStringLiteral( "arabic_PP-OCRv5_rec_mobile.onnx" ), "c1192e632d0baa9146ae5b756a0e635e3dc63c1733737ebfd1629e87144e9295" },
			{ QStringLiteral( "devanagari_PP-OCRv5_rec_mobile.onnx" ), "d6f0a906580e3fa6b324a318718f1f31f268b6ea8ef985f91c2012a37f52c91e" },
			{ QStringLiteral( "th_PP-OCRv5_rec_mobile.onnx" ), "de541dd83161c241ff426f7ecfd602a0ba77d686cf3ab9a6c255ea82fd08006e" },
			{ QStringLiteral( "ta_PP-OCRv5_rec_mobile.onnx" ), "a42448808b7dea87597336f12438935f40353f1949e8360acd9e06b4da21bfe1" },
			{ QStringLiteral( "te_PP-OCRv5_rec_mobile.onnx" ), "a3690451b50028a09a3316a1274f7c05728151ea3f8fd392696397a7fefcbd92" },
			{ QStringLiteral( "manga_rec.onnx" ), "5288bd221a9a047c6b7d1ff56bb98de8c875fb613df98ebe8754946448bda540" },
			{ QStringLiteral( "ppocrv6_dict.txt" ), "4f0f8971ecb95e3a4d278985d6eaac154413e81fda0b4c941db17389580e9e9b" },
			{ QStringLiteral( "inference.onnx" ), "2a65cb1e61be839195045783d6d85413374232cbaa7c9713a0c163c0ebf76e53" },
			{ QStringLiteral( "VC_redist.x64.exe" ), "cc0ff0eb1dc3f5188ae6300faef32bf5beeba4bdd6e8e445a9184072096b713b" },
			{ QStringLiteral( "VC_redist.arm64.exe" ), "5139e1440c3a20b92153a4db561c069a0175aaf76c276c3e5b6f56099edcf4b0" },
		};
		return checksums.value( name );
	}

	QString unpackRuntime( const QString& directory, const QString& archive )
	{
		const QString packed = directory + "/" + archive + archive_suffix;
		if ( !QFile::exists( packed ) )
		{
			return QStringLiteral( "cannot unpack ONNX Runtime: the download is missing" );
		}
		QFile              download( packed );
		QCryptographicHash hash( QCryptographicHash::Sha256 );
		const bool         genuine = download.open( QIODevice::ReadOnly ) && hash.addData( &download ) && hash.result().toHex() == checksum( archive + archive_suffix );
		download.close();
		if ( !genuine )
		{
			QFile::remove( packed );
			return QStringLiteral( "cannot unpack ONNX Runtime: the download isn't the file Microsoft released (its checksum doesn't match)" );
		}
		// Archives are named after their version, which differs between builds (Intel Macs).
		const QString version = archive.section( u'-', -1 );
#ifdef Q_OS_WIN
		const QString     library = QStringLiteral( "lib/onnxruntime.dll" );
		const QString     program = qEnvironmentVariable( "SystemRoot", QStringLiteral( "C:\\Windows" ) ) + QStringLiteral( "\\System32\\tar.exe" );
		const QString     extract = QStringLiteral( "-xf" );
		const QStringList options{ QStringLiteral( "--strip-components=1" ) };
#elifdef Q_OS_MACOS
		const QString library = QStringLiteral( "lib/libonnxruntime.%1.dylib" ).arg( version );
		const QString program = QStringLiteral( "tar" );
		const QString extract = QStringLiteral( "-xzf" );
		// The Intel build's names start with ./, which --strip-components would count as the folder.
		const QStringList options{ QStringLiteral( "-s,^\\./,," ), QStringLiteral( "--strip-components=1" ) };
#else
		const QString     library = QStringLiteral( "lib/libonnxruntime.so." ) + version;
		const QString     program = QStringLiteral( "tar" );
		const QString     extract = QStringLiteral( "-xzf" );
		const QStringList options{ QStringLiteral( "--strip-components=1" ) };
#endif
		QDir().mkpath( directory );
		QProcess tar;
		tar.start( program, QStringList{ extract, packed, QStringLiteral( "-C" ), directory } + options + QStringList{ archive + "/LICENSE", archive + "/" + library } );
		const bool unpacked = tar.waitForFinished( 60000 ) && tar.exitStatus() == QProcess::NormalExit && tar.exitCode() == 0;
		QFile::remove( packed );
		if ( !unpacked )
		{
			return QStringLiteral( "cannot unpack ONNX Runtime: " ) + QString::fromLocal8Bit( tar.readAllStandardError() ).trimmed();
		}
		const QString extracted = directory + "/" + library;
		const QString installed = directory + "/" + runtime_library;
		if ( !QFile::exists( extracted ) )
		{
			return QStringLiteral( "cannot install ONNX Runtime: the library isn't in the download" );
		}
		if ( QFile::exists( installed ) && !QFile::remove( installed ) )
		{
			return QStringLiteral( "cannot install ONNX Runtime: Lexiglance is still using the old copy" );
		}
		if ( QFile::rename( extracted, installed ) )
		{
			QDir( directory + "/lib" ).removeRecursively();
			return {};
		}
		if ( QFile::copy( extracted, installed ) )
		{
			QFile::remove( extracted );
			QDir( directory + "/lib" ).removeRecursively();
			return {};
		}
		return QStringLiteral( "cannot install ONNX Runtime" );
	}

	bool ownModelInstalled()
	{
		return QFile::exists( ocrPath( "custom" ) + "/rec.onnx" );
	}

	QString installOwnModel( const QString& model )
	{
		const auto      folder = paths::ocrDir() / "custom";
		const QFileInfo chosen( model );
		const QFileInfo list( chosen.path() + "/" + chosen.completeBaseName() + ".txt" );
		const bool      listed = list.exists();
		std::error_code error;
		constexpr auto  over = std::filesystem::copy_options::overwrite_existing;
		std::filesystem::create_directories( folder, error );
		// Both are copied whole before either takes the place of an earlier one.
		std::filesystem::copy_file( chosen.filesystemFilePath(), folder / "rec.onnx.part", over, error );
		if ( !error && listed )
		{
			std::filesystem::copy_file( list.filesystemFilePath(), folder / "rec.txt.part", over, error );
		}
		if ( !error )
		{
			std::filesystem::rename( folder / "rec.onnx.part", folder / "rec.onnx", error );
		}
		if ( !error && listed )
		{
			std::filesystem::rename( folder / "rec.txt.part", folder / "rec.txt", error );
		}
		else if ( !error )
		{
			std::filesystem::remove( folder / "rec.txt", error );
		}
		for ( const char* part : { "rec.onnx.part", "rec.txt.part" } )
		{
			std::error_code ignored;
			std::filesystem::remove( folder / part, ignored );
		}
		return error ? QStringLiteral( "cannot copy the model: " ) + QString::fromLocal8Bit( error.message() ) : QString();
	}

	QString removeOwnModel()
	{
		std::error_code error;
		std::filesystem::remove( paths::ocrDir() / "custom" / "rec.onnx", error );
		if ( !error )
		{
			std::filesystem::remove( paths::ocrDir() / "custom" / "rec.txt", error );
		}
		return error ? QStringLiteral( "cannot delete the model: " ) + QString::fromLocal8Bit( error.message() ) : QString();
	}

	QString askVcRedist( QWidget* parent )
	{
		const QString missing = vcredist::missing();
		if ( missing.isEmpty() )
		{
			return {};
		}
		const auto answer = QMessageBox::question(
				parent,
				QStringLiteral( "Microsoft Visual C++ Redistributable" ),
				QStringLiteral( "OCR needs the Microsoft Visual C++ Redistributable, which isn't installed on this computer (%1 can't be found). "
				                "Everything else in Lexiglance works without it.\n\nInstall it too? Windows will ask for permission." )
						.arg( missing )
		);
		return answer == QMessageBox::Yes ? vcredist::installerPath() : QString();
	}

	QString runtimePackedPath()
	{
		const QString archive = runtimeArchive();
		return archive.isEmpty() ? QString() : ocrPath( "runtime" ) + "/" + archive + archive_suffix;
	}

	void appendRuntime( std::vector<std::pair<QUrl, QString>>& files, QString* redist_out, QWidget* ask_parent, bool prompt_redist, bool force )
	{
		const QString runtime = ocrPath( "runtime" );
		const QString archive = runtimeArchive();
		const QString packed  = runtimePackedPath();
		if ( !packed.isEmpty() && ( force || !QFile::exists( runtime + "/" + runtime_library ) ) )
		{
			files.emplace_back( QUrl( QStringLiteral( "https://github.com/microsoft/onnxruntime/releases/download/v%1/%2%3" ).arg( archive.section( u'-', -1 ), archive, archive_suffix ) ), packed );
		}
		if ( redist_out != nullptr )
		{
			if ( prompt_redist )
			{
				*redist_out = askVcRedist( ask_parent );
			}
			else if ( !vcredist::missing().isEmpty() )
			{
				*redist_out = vcredist::installerPath();
			}
			else
			{
				*redist_out = {};
			}
			if ( !redist_out->isEmpty() )
			{
				files.emplace_back( vcredist::url(), *redist_out );
			}
		}
	}

} // namespace lexiglance::gui::ocr_install
