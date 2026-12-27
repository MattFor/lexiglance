#ifndef LEXIGLANCE_GUI_LANGUAGEMODELGROUP_H
#define LEXIGLANCE_GUI_LANGUAGEMODELGROUP_H

#include "Common.h"
#include "Downloader.h"

#include <lexiglance/translate/Local.h>

#include <QComboBox>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QStackedWidget>

namespace lexiglance::gui
{

	// What translates sentences: each language's own small model, a language model in a file on this computer (one to
	// download, or the user's own), or a server of the user's choice.
	class LanguageModelGroup : public QGroupBox
	{
	public:
		explicit LanguageModelGroup( Context context, QWidget* parent = nullptr );

		void refresh();
		// Everything that depends on what is downloaded; the page looks now and then while it is shown.
		void updateState();

	private:
		void store();
		// Shows the rows of the engine chosen.
		void showEngine();
		void chooseFile();
		void download();
		void remove();
		// Asks the server which models it has, for the list under Model.
		void findModels();
		void finish( const QString& problem );
		// The line at the bottom, there only while it has something to say.
		void say( const QString& text );
		// The model on offer that is chosen; none for the user's own file.
		[[nodiscard]] const translate::LocalModel* chosen() const;

		Context         context_;
		Downloader*     downloader_;
		QComboBox*      engine_;
		QLabel*         about_;
		QStackedWidget* rows_;
		QComboBox*      file_;
		QPushButton*    download_;
		QPushButton*    remove_;
		QProgressBar*   progress_;
		QLineEdit*      url_;
		QComboBox*      model_;
		QPushButton*    find_;
		QLineEdit*      key_;
		QPlainTextEdit* prompt_;
		QWidget*        prompt_row_;
		QLabel*         status_;
		bool            loading_       = false;
		bool            busy_          = false;
		bool            administrator_ = false; // Run as administrator is on
	};

} // namespace lexiglance::gui

#endif // LEXIGLANCE_GUI_LANGUAGEMODELGROUP_H
