#ifndef LEXIGLANCE_GUI_DOWNLOADER_H
#define LEXIGLANCE_GUI_DOWNLOADER_H

#include <QByteArray>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

namespace lexiglance::gui
{

	// Why a download with `received` of its `total` bytes (-1: unknown) must stop, with `available` bytes left on the
	// disk (-1: unknown); empty when it may go on.
	[[nodiscard]] QString tooLarge( qint64 received, qint64 total, qint64 available );

	class Downloader : public QObject
	{
	public:
		using Progress = std::function<void( qint64 received, qint64 total )>;
		using Done     = std::function<void( const QString& error )>;
		using Fetched  = std::function<void( const QByteArray& data, const QString& error )>;
		using Resolved = std::function<void( const QUrl& url, const QString& error )>;

		explicit Downloader( QObject* parent = nullptr );

		// Streams `url` into `target` (written atomically, and only when it has the checksum given, or the one Lexiglance
		// knows for a file of its name).
		void download( const QUrl& url, const QString& target, Progress progress, Done done, const QByteArray& sha256 = {} );

		// Small in-memory request, e.g. a dictionary's update index.
		void fetch( const QUrl& url, Fetched done );

		// Where `url` leads after its redirects (a HEAD request), e.g. a project's latest release. With an error there is
		// a URL only when the server has nothing there.
		void resolve( const QUrl& url, Resolved done );

		// How many downloads to files run in this program.
		[[nodiscard]] static int running() noexcept;
		// One more of them for as long as this is kept: for an import, or the wait between two downloads.
		[[nodiscard]] static std::shared_ptr<void> counted();

	private:
		QNetworkAccessManager* network_;
	};

} // namespace lexiglance::gui

#endif // LEXIGLANCE_GUI_DOWNLOADER_H
