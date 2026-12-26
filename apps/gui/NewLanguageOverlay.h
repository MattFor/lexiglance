#ifndef LEXIGLANCE_GUI_NEWLANGUAGEOVERLAY_H
#define LEXIGLANCE_GUI_NEWLANGUAGEOVERLAY_H

#include "CardOverlay.h"

#include <QComboBox>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QTimer>

#include <functional>
#include <optional>
#include <string>

namespace lexiglance::gui
{

	class Downloader;

	// A language for people who write no JSON: its name and alphabet, and the rest is filled in from them.
	class NewLanguageOverlay : public CardOverlay
	{
	public:
		// `make` installs the language file made here; what it returns is why it cannot, or nothing.
		NewLanguageOverlay( std::function<QString( const std::string& )> make, QWidget* parent );

		void open();

	private:
		// The language chosen or typed changed: what follows from it.
		void languageChanged();
		// What will work and what will not, as things are now.
		void describe();
		void lookForDictionary();
		void make();

		std::function<QString( const std::string& )> make_;
		Downloader*                                  downloader_;
		QComboBox*                                   language_;
		QLineEdit*                                   code_;
		QComboBox*                                   alphabet_;
		QLineEdit*                                   letters_;
		QLabel*                                      notes_;
		QLabel*                                      problem_;
		QPushButton*                                 make_button_;
		QTimer*                                      wait_;
		// The one Qt knows by the name or code typed.
		std::optional<QLocale::Language> known_;
		QString                          name_;
		// The code wty was asked about, and whether it has a dictionary; no answer yet: none.
		QString             asked_;
		std::optional<bool> dictionary_;
	};

} // namespace lexiglance::gui

#endif // LEXIGLANCE_GUI_NEWLANGUAGEOVERLAY_H
