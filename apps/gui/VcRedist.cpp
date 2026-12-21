#include "VcRedist.h"

#include "Common.h"

#include <lexiglance/ocr/Onnx.h>

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSysInfo>

namespace lexiglance::gui::vcredist
{

	namespace
	{

		QString architecture()
		{
			return QSysInfo::currentCpuArchitecture() == QStringLiteral( "arm64" ) ? QStringLiteral( "arm64" ) : QStringLiteral( "x64" );
		}

	} // namespace

	QString missing()
	{
		return qs( ocr::missingVcRuntime() );
	}

	QUrl url()
	{
		// 14.44.35211, where aka.ms/vs/17/release/vc_redist.<cpu>.exe leads. That link moves with every release, so its
		// checksum would too (ocr_install::checksum).
		const QString build = architecture() == QStringLiteral( "arm64" ) ? QStringLiteral( "d7450eb5-03e1-436d-9e7e-deb5fe4759b3/5139E1440C3A20B92153A4DB561C069A0175AAF76C276C3E5B6F56099EDCF4B0" )
		                                                                  : QStringLiteral( "ced55bd0-7b56-4221-832d-ba87f2f40e8c/CC0FF0EB1DC3F5188AE6300FAEF32BF5BEEBA4BDD6E8E445A9184072096B713B" );
		return { QStringLiteral( "https://download.visualstudio.microsoft.com/download/pr/%1/VC_redist.%2.exe" ).arg( build, architecture() ) };
	}

	QString installerPath()
	{
		return QDir::tempPath() + QStringLiteral( "/lexiglance-vc-redist.exe" );
	}

	void install( QObject* owner, const QString& installer, const std::function<void( const QString& )>& done )
	{
		auto* process = new QProcess( owner );
		QObject::connect( process, &QProcess::finished, owner, [process, installer, done]( int code, QProcess::ExitStatus status ) {
			process->deleteLater();
			QFile::remove( installer );
			// 1638: a newer one is already installed. 3010: installed, and a restart would finish the job.
			if ( status == QProcess::NormalExit && ( code == 0 || code == 1638 || code == 3010 ) )
			{
				done( {} );
				return;
			}
			// 1602 and 1223: the permission prompt was dismissed, which is an answer rather than a fault.
			if ( code == 1602 || code == 1223 )
			{
				done( QStringLiteral( "the Visual C++ Redistributable was not installed, so OCR cannot read anything yet" ) );
				return;
			}
			done( QStringLiteral( "the Visual C++ Redistributable installer failed (code %1); you can install it yourself from https://aka.ms/vs/17/release/vc_redist.%2.exe" ).arg( code ).arg( architecture() ) );
		} );
		// A process that never starts sends no finished(), so its answer comes from here instead.
		QObject::connect( process, &QProcess::errorOccurred, owner, [process, installer, done]( QProcess::ProcessError error ) {
			if ( error != QProcess::FailedToStart )
			{
				return;
			}
			process->deleteLater();
			QFile::remove( installer );
			done( QStringLiteral( "couldn't start the Visual C++ Redistributable installer (%1)" ).arg( installer ) );
		} );
		process->start( installer, { QStringLiteral( "/install" ), QStringLiteral( "/passive" ), QStringLiteral( "/norestart" ) } );
	}

} // namespace lexiglance::gui::vcredist
