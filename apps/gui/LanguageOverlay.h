#ifndef LEXIGLANCE_GUI_LANGUAGEOVERLAY_H
#define LEXIGLANCE_GUI_LANGUAGEOVERLAY_H

#include "CardOverlay.h"
#include "Common.h"

#include <lexiglance/language/Addon.h>
#include <lexiglance/language/Language.h>

#include <QCheckBox>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QStringList>
#include <QTextBrowser>
#include <QThread>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace lexiglance::gui
{

	class NewLanguageOverlay;

	// Languages as add-ons, on a card over the window: what one is before it is installed, sharing one, removing one,
	// and making one.
	class LanguageOverlay : public CardOverlay
	{
	public:
		// `changed`: the languages were read again; `get_dictionaries`: shows the dictionaries offered for a language.
		LanguageOverlay( Context context, std::function<void()> changed, std::function<void( const QString& )> get_dictionaries, QWidget* parent );
		~LanguageOverlay() override;

		LanguageOverlay( const LanguageOverlay& )            = delete;
		LanguageOverlay& operator=( const LanguageOverlay& ) = delete;
		LanguageOverlay( LanguageOverlay&& )                 = delete;
		LanguageOverlay& operator=( LanguageOverlay&& )      = delete;

		// Shows what each add-on is, one after another, and installs those agreed to.
		void install( const QStringList& files );
		void share( const lang::OwnLanguage& own );
		void remove( const lang::OwnLanguage& own );
		// The form for a new language.
		void create();
		// Has the daemon read the languages again, and every page show them.
		void reload( std::function<void( const QString& error )> then = {} );

	protected:
		void hideEvent( QHideEvent* event ) override;

	private:
		// Fills the card and shows it. Without an `action` it only closes.
		void show( const QString& title, const QString& text, const QString& action_text = {}, std::function<void()> action = {} );
		// The action could not be done: says why, on the same card.
		void fail( const QString& title, const std::string& message );
		// Does `work` beside the window, then `then`; `doing` on the card if it takes a moment.
		void work( const QString& doing, std::function<void()> work, std::function<void()> then );
		void readNext();
		void agreed( bool made_here );
		void installed( const lang::addon::Contents& contents, const std::vector<std::filesystem::path>& dictionaries, bool has_dictionary, const QString& error );
		void save( const lang::OwnLanguage& own );
		void removeNow( const lang::OwnLanguage& own, const QStringList& dictionaries );
		void fitText();

		Context                               context_;
		std::function<void()>                 changed_;
		std::function<void( const QString& )> get_dictionaries_;
		QLabel*                               title_;
		QTextBrowser*                         text_;
		QCheckBox*                            first_;
		QCheckBox*                            second_;
		QLabel*                               warning_;
		QProgressBar*                         busy_;
		QPushButton*                          cancel_;
		QPushButton*                          act_;
		std::function<void()>                 action_;
		NewLanguageOverlay*                   form_ = nullptr;
		QPointer<QThread>                     worker_;
		QStringList                           files_;
		std::optional<lang::addon::Addon>     addon_;
		// Its card comes once the languages are read again; no other file takes that place.
		bool installing_ = false;
	};

} // namespace lexiglance::gui

#endif // LEXIGLANCE_GUI_LANGUAGEOVERLAY_H
