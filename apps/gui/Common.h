#ifndef LEXIGLANCE_GUI_COMMON_H
#define LEXIGLANCE_GUI_COMMON_H

#include <lexiglance/core/Text.h>

#include <QProgressBar>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <concepts>
#include <cstdint>
#include <functional>
#include <utility>
#include <string>
#include <string_view>
#include <vector>

class QLabel;

namespace lexiglance::gui
{

	class DaemonClient;
	class LanguageOverlay;
	class Settings;

	// Download progress on a bar, the figures written on it so they stay in place while they change; `total` is 0 while
	// unknown.
	void showProgress( QProgressBar* bar, qint64 received, qint64 total );

	[[nodiscard]] inline QString qs( std::string_view text )
	{
		return QString::fromUtf8( text.data(), static_cast<qsizetype>( text.size() ) );
	}

	[[nodiscard]] inline std::string ss( const QString& text )
	{
		return text.toStdString();
	}

	// A text of the interface in its language; in a QObject its own tr() does the same.
	[[nodiscard]] inline QString tr( const char* text )
	{
		return QObject::tr( text );
	}

	[[nodiscard]] QString qs( const std::same_as<text::Both> auto& text )
	{
		return qs( text.shown() );
	}

	// A text that is marked where it is written (text::mark), or the name of a language.
	[[nodiscard]] inline QString known( std::string_view text )
	{
		return qs( text::known( text ) );
	}

	[[nodiscard]] QString formatBytes( std::uint64_t bytes );

	[[nodiscard]] QString chordText( const std::vector<std::string>& keys );

	// Where something is, one step inside the other, in the reading direction: "Overview → Startup".
	[[nodiscard]] QString pathText( const QStringList& steps );

	// HTML for the side the text starts from: the first column of a table is on the right in Arabic.
	[[nodiscard]] QString sided( const QString& html );

	// Puts a label's text on the side the language starts from, also a number, which would go to the left.
	void alignToSide( QLabel* label );

	// The http(s) addresses in already escaped text, as links to follow. Trailing punctuation stays out of them, so a
	// sentence ending in an address still reads.
	[[nodiscard]] QString withLinks( QString escaped );

	// Text for a tooltip or a message box that quotes a dictionary: Qt reads text with a tag in it as markup, which can
	// load files.
	[[nodiscard]] QString plain( const QString& text );

	// "JMdict [2026-09-12]" -> "JMdict".
	[[nodiscard]] QString shortTitle( const QString& title );

	// lexiglanced next to this executable, in the build tree, in Lexiglance.app's helper app, or on PATH.
	[[nodiscard]] QString daemonExecutable();

	// Starts the AppImage put in place of this one, or of another build. It does not keep this one mounted.
	bool startAppImage( const QString& appimage, const QStringList& arguments );

	// Asks before something that cannot be undone; true when `action` (the button's text) was chosen.
	[[nodiscard]] bool confirm( QWidget* parent, const QString& title, const QString& text, const QString& action );

	// Whether version `a` ("1.0.1", or "v1.0.1") comes before `b`; false when either is not a version.
	[[nodiscard]] bool olderVersion( const QString& a, const QString& b );

	// Whether to look for an update again, `last` having been the last look (seconds since 1970, so the time a computer
	// sleeps counts): every hour, every ten minutes while someone can see the answer, sooner after a look that failed.
	[[nodiscard]] bool updateCheckDue( qint64 now, qint64 last, bool failed, bool shown );

	// The settings application's own memory, apart from the daemon's configuration: what it decided or showed once.
	[[nodiscard]] QSettings applicationMemory();

	// macOS: an icon in the Dock (and a menu bar of its own) while the window is open, only the menu bar icon otherwise.
	// Nothing elsewhere.
	void showInDock( bool shown );

	// An "open-privacy-" fix of the health report (macOS): opens its pane of System Settings' Privacy & Security. False for
	// any other action.
	bool openPrivacySettings( const QString& action );

	// Whether the permission an "open-privacy-" fix asks for is allowed now (macOS), as a program started now gets it:
	// Input Monitoring and Screen Recording reach a running program only once it restarts. False for any other fix.
	[[nodiscard]] bool privacyAllowed( std::string_view fix );

	// Bug-report zip under the Lexiglance cache; deleted when all settings are reset.
	[[nodiscard]] QString diagnosisZipPath();
	void                  clearDiagnosisZip();

	struct Context
	{
		DaemonClient* client   = nullptr;
		Settings*     settings = nullptr;
		// Brings a page to the front by name ("dictionaries", "scanning", ...).
		std::function<void( const QString& )> show_page;
		// Shows a note at the right of the status bar (the dictionaries' summary).
		std::function<void( const QString& )> show_summary;
		// Installs, shares and removes languages.
		LanguageOverlay* languages = nullptr;
	};

	class Page : public QWidget
	{
	public:
		explicit Page( Context context, QWidget* parent = nullptr ) :
			QWidget( parent ),
			context_( std::move( context ) )
		{
		}

		// The configuration was (re)loaded from the daemon.
		virtual void refresh() {}

		// The page became visible.
		virtual void activated() {}

		// A language was installed, changed or removed.
		virtual void languagesChanged() {}

	protected:
		// Null in a test.
		[[nodiscard]] LanguageOverlay* languages() const
		{
			return context_.languages;
		}

		[[nodiscard]] DaemonClient& client() const
		{
			return *context_.client;
		}

		[[nodiscard]] Settings& settings() const
		{
			return *context_.settings;
		}

		void showPage( const QString& name ) const
		{
			if ( context_.show_page )
			{
				context_.show_page( name );
			}
		}

		void showSummary( const QString& text ) const
		{
			if ( context_.show_summary )
			{
				context_.show_summary( text );
			}
		}

	private:
		Context context_;
	};

} // namespace lexiglance::gui

#endif // LEXIGLANCE_GUI_COMMON_H
