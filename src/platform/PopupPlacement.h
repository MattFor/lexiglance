#ifndef LEXIGLANCE_PLATFORM_POPUPPLACEMENT_H
#define LEXIGLANCE_PLATFORM_POPUPPLACEMENT_H

#include <lexiglance/platform/Platform.h>

#include <algorithm>

namespace lexiglance::platform
{

	// Where a popup goes: on the side of the text asked for, or on the other when only that has the room. With too little
	// on both it gets lower (it scrolls) rather than cover the text; text that leaves next to nothing above and below it (a
	// vertical line of it) has the popup beside it.
	[[nodiscard]] inline Rect placePopup( const Rect& text, const Rect& monitor, render::PopupSize size, Point offset, config::PopupPlacement side ) noexcept
	{
		const int  right  = monitor.x + monitor.width;
		const int  bottom = monitor.y + monitor.height;
		const int  below  = text.y + text.height + offset.y;
		const int  above  = text.y - offset.y;
		const auto room   = [&]( bool up ) { return up ? above - monitor.y : bottom - below; };
		const int  x      = std::clamp( text.x + offset.x, monitor.x, std::max( monitor.x, right - size.width ) );

		bool up = side == config::PopupPlacement::AboveText;
		if ( room( up ) < size.height && room( !up ) > room( up ) )
		{
			up = !up;
		}
		if ( const int height = std::min( size.height, room( up ) ); height * 3 >= size.height )
		{
			return { .x = x, .y = up ? above - height : below, .width = size.width, .height = height };
		}

		const int height = std::min( size.height, monitor.height );
		const int last   = bottom - height;
		const int y      = std::clamp( text.y, monitor.y, last );
		if ( const int after = text.x + text.width + offset.y; after + size.width <= right )
		{
			return { .x = after, .y = y, .width = size.width, .height = height };
		}
		if ( const int before = text.x - offset.y - size.width; before >= monitor.x )
		{
			return { .x = before, .y = y, .width = size.width, .height = height };
		}
		// Text that fills the screen: as low as it goes.
		return { .x = x, .y = last, .width = size.width, .height = height };
	}

} // namespace lexiglance::platform

#endif // LEXIGLANCE_PLATFORM_POPUPPLACEMENT_H
