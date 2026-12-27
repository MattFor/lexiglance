#ifndef LEXIGLANCE_GUI_SCANNINGPAGE_H
#define LEXIGLANCE_GUI_SCANNINGPAGE_H

#include "Common.h"
#include "LanguageGroup.h"
#include "OcrGroup.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>

#include <array>
#include <string>
#include <utility>
#include <vector>

namespace lexiglance::gui
{

	class ScanningPage : public Page
	{
	public:
		explicit ScanningPage( const Context& context, QWidget* parent = nullptr );

		void refresh() override;
		void activated() override;
		void languagesChanged() override;

	private:
		void record();
		void showHint( const QString& text );
		void storeTrigger();
		// Preferred is one of the languages that are on.
		void updateLanguages();
		// Offers the window of the latest lookup to ignore, unless it already is.
		void updateAddWindow();
		void fillLengthKeys();

		std::array<QComboBox*, 3> keys_{};
		QPushButton*              record_;
		QLabel*                   record_hint_;
		QSpinBox*                 length_;
		QSpinBox*                 delay_;
		QSpinBox*                 threshold_;
		QCheckBox*                hide_empty_;
		QCheckBox*                kanji_;
		QCheckBox*                highlight_;
		QCheckBox*                accessibility_;
		QCheckBox*                known_languages_;
		LanguageGroup*            languages_;
		QComboBox*                preferred_;
		QCheckBox*                wheel_;
		QCheckBox*                wheel_lock_;
		QComboBox*                longer_;
		QComboBox*                shorter_;
		QComboBox*                selection_;
		QPlainTextEdit*           ignored_;
		QPushButton*              add_window_;
		QString                   last_window_;
		OcrGroup*                 ocr_;
		bool                      recording_ = false;
		bool                      loading_   = false;
	};

} // namespace lexiglance::gui

#endif // LEXIGLANCE_GUI_SCANNINGPAGE_H
