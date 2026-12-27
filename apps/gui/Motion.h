#ifndef LEXIGLANCE_GUI_MOTION_H
#define LEXIGLANCE_GUI_MOTION_H

#include <QHash>
#include <QListWidget>
#include <QPixmap>
#include <QVariantAnimation>

class QScrollArea;

// What moves in the settings window: pages and cards fade in, the highlight of the sidebar slides, the wheel glides.
// Nothing waits for it: the window is in its new state at once, under a picture that fades.
namespace lexiglance::gui::motion
{

	// Not where the system asks for less motion, nor off screen.
	[[nodiscard]] bool enabled();

	// Whatever the system says, for a picture of the window and for tests.
	void setEnabled( bool on );

	// The wheel glides in every window while `owner` lives.
	void install( QObject* owner );

	// What `area` shows, also in the middle of a fade; null when nothing is to move.
	[[nodiscard]] QPixmap picture( QWidget* area );

	// From `before`, the picture taken before `area` changed, to what it shows now. The pages travel `travel` pixels up.
	void crossFade( QWidget* area, const QPixmap& before, int travel = 0 );

	// QScrollArea::ensureWidgetVisible(), gliding.
	void reveal( QScrollArea* area, QWidget* widget );

	// Where a turn of the wheel by `angle` (120 a notch) leads: from where the notches before it are still leading.
	[[nodiscard]] double wheelTarget( double heading_for, int angle, int notch, int minimum, int maximum );

	// The pages in the sidebar. The highlight slides to the chosen one, and hovering fades.
	class Navigation final : public QListWidget
	{
	public:
		Navigation();

	protected:
		void paintEvent( QPaintEvent* event ) override;
		bool viewportEvent( QEvent* event ) override;
		void currentChanged( const QModelIndex& current, const QModelIndex& previous ) override;
		void focusInEvent( QFocusEvent* event ) override;
		void keyPressEvent( QKeyEvent* event ) override;
		void mousePressEvent( QMouseEvent* event ) override;

	private:
		void hover( int row );

		QVariantAnimation              slide_;
		QHash<int, QVariantAnimation*> hovers_;
		int                            hovered_ = -1;
		// The top of the highlight: as last drawn, and where it started to slide.
		double shown_ = 0;
		double from_  = 0;
		// The keyboard is used here, so the chosen page has a ring.
		bool keyboard_ = false;
	};

} // namespace lexiglance::gui::motion

#endif // LEXIGLANCE_GUI_MOTION_H
