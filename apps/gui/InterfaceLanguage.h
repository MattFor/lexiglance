#ifndef LEXIGLANCE_GUI_INTERFACELANGUAGE_H
#define LEXIGLANCE_GUI_INTERFACELANGUAGE_H

#include <QLocale>

#include <string>
#include <string_view>

class QComboBox;

namespace lexiglance::gui
{

	class Settings;

	// Shows every window made from now on in the language of the setting `interface_language`: the texts, Qt's own among
	// them, dates and numbers, and the side the text starts from.
	void useInterfaceLanguage( std::string_view setting );

	// How it writes dates. The default QLocale is for numbers: with plain digits, as in the texts, also where the language
	// has its own.
	[[nodiscard]] const QLocale& dateLocale();

	// The code of the language in use.
	[[nodiscard]] const std::string& interfaceLanguage();

	// A drop-down for the setting, each language by its own name. The main window follows a change (MainWindow::renewed).
	[[nodiscard]] QComboBox* interfaceLanguageBox( Settings& settings );

} // namespace lexiglance::gui

#endif // LEXIGLANCE_GUI_INTERFACELANGUAGE_H
