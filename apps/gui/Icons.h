#ifndef LEXIGLANCE_GUI_ICONS_H
#define LEXIGLANCE_GUI_ICONS_H

#include <QColor>
#include <QIcon>
#include <QWidget>

#include <cstdint>

namespace lexiglance::gui
{

	enum class Icon : std::uint8_t
	{
		Overview,
		Dictionaries,
		Scanning,
		Translation,
		Appearance,
		Search,
		Anki,
		Statistics,
		About,
		Developer,
		Help,
		Language,
		Download,
		Open,
		Share,
		Remove,
		Refresh,
		Sort,
		Up,
		Down,
		Connect,
		Sound,
		Record,
	};

	inline constexpr int icon_count = static_cast<int>( Icon::Record ) + 1;

	// The program's own icon, the same on every desktop: sharp at any size, and in the colour the palette has for text when
	// it is drawn. `colour` replaces that one, for a button of another colour.
	[[nodiscard]] QIcon icon( Icon which, const QColor& colour = {} );

	// The icon on its own, beside a text.
	[[nodiscard]] QWidget* iconLabel( Icon which, int size );

} // namespace lexiglance::gui

#endif // LEXIGLANCE_GUI_ICONS_H
