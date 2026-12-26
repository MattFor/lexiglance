#ifndef LEXIGLANCE_GUI_LANGUAGEGROUP_H
#define LEXIGLANCE_GUI_LANGUAGEGROUP_H

#include "Common.h"

#include <lexiglance/language/Language.h>

#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>

#include <functional>
#include <optional>

namespace lexiglance::gui
{

	// The languages text is looked up in, turned on and off, with those somebody added marked: installed from a file,
	// made, shared and removed here.
	class LanguageGroup : public QGroupBox
	{
	public:
		// `toggled`: a language was turned on or off (in the settings already).
		LanguageGroup( Context context, std::function<void()> toggled, QWidget* parent = nullptr );

		// The boxes as the settings are.
		void refresh();
		// The list as the languages are now.
		void rebuild();

		// For the settings below the list that go with it.
		[[nodiscard]] QFormLayout* form() const
		{
			return form_;
		}

	private:
		void ticked( QTreeWidgetItem* item );
		void showSelected();
		// The selected language when it is one of the user's own (or a file that is not used).
		[[nodiscard]] std::optional<lang::OwnLanguage> selected() const;

		Context               context_;
		std::function<void()> toggled_;
		QTreeWidget*          list_;
		QLabel*               details_;
		QPushButton*          share_;
		QPushButton*          remove_;
		QFormLayout*          form_;
	};

} // namespace lexiglance::gui

#endif // LEXIGLANCE_GUI_LANGUAGEGROUP_H
