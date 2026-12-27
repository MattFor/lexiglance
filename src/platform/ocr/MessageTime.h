#ifndef LEXIGLANCE_PLATFORM_OCR_MESSAGETIME_H
#define LEXIGLANCE_PLATFORM_OCR_MESSAGETIME_H

#include <lexiglance/language/Language.h>
#include <lexiglance/ocr/Paddle.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace lexiglance::platform
{

	// The time of a chat message: over its text, after the writer's name (Discord, Slack), or at its end (Telegram,
	// WhatsApp, LINE). No sentence runs on past either, while one that names a time (... morgen um 18:30) may wrap there.

	inline std::string lineText( const ocr::TextLine& line )
	{
		std::string text;
		for ( const auto& c : line.characters )
		{
			text.append( c.text );
		}
		return text;
	}

	// How wide a digit is of the time of day that a line ends in; 0 when it ends in none.
	inline float timeDigit( const ocr::TextLine& line )
	{
		if ( line.vertical || !lang::endsInTime( lineText( line ) ) )
		{
			return 0.0F;
		}
		const auto  digit = []( const ocr::Character& c ) { return c.text.size() == 1 && c.text.front() >= '0' && c.text.front() <= '9'; };
		std::size_t end   = line.characters.size();
		while ( end > 0 && !digit( line.characters[end - 1] ) )
		{
			--end;
		}
		// A model's character list may hold "12:39" as one character.
		if ( end == 0 )
		{
			return 0.0F;
		}
		std::size_t first = end - 1;
		// The colon is half as wide.
		float digits = 1.5F;
		for ( ; first > 0 && ( digit( line.characters[first - 1] ) || line.characters[first - 1].text == ":" || line.characters[first - 1].text == "：" ); --first )
		{
			digits += digit( line.characters[first - 1] ) ? 1.0F : 0.0F;
		}
		return ( line.characters[end - 1].to - line.characters[first].from ) / digits;
	}

	enum class TimeAtEnd : std::uint8_t
	{
		None,
		// In the text, or so it seems.
		Text,
		// Apart from the text: a message's.
		Stamp
	};

	// Whether the row of line `index` ends in a time. A message's is in a box of its own beside the text or the name, or
	// in theirs after a gap wider than one of its digits: a space is about half of that. `read` recognises a line.
	template <typename Read>
	[[nodiscard]] TimeAtEnd timeAtEnd( std::span<const ocr::Box> boxes, std::size_t index, const Read& read )
	{
		const ocr::TextLine& line = read( index );
		if ( line.vertical )
		{
			return TimeAtEnd::None;
		}
		// The nearest box on the row to the right or the left. Further off it is something else (a clock in a side panel).
		const auto beside = [&]( bool right ) {
			const ocr::Box&            a = boxes[index];
			std::optional<std::size_t> nearest;
			int                        reach = 4 * a.inner_height;
			for ( std::size_t i = 0; i < boxes.size(); ++i )
			{
				const ocr::Box& b       = boxes[i];
				const int       overlap = std::min( a.inner_y + a.inner_height, b.inner_y + b.inner_height ) - std::max( a.inner_y, b.inner_y );
				const int       gap     = right ? b.inner_x - a.inner_x - a.inner_width : a.inner_x - b.inner_x - b.inner_width;
				if ( i != index && overlap * 2 >= std::min( a.inner_height, b.inner_height ) && gap >= 0 && gap <= reach )
				{
					reach   = gap;
					nearest = i;
				}
			}
			return nearest;
		};
		if ( const float digit = timeDigit( line ); digit > 0.0F )
		{
			const std::string text  = lineText( line );
			const bool        alone = text.front() >= '0' && text.front() <= '9' && text.size() <= std::string_view( "12:39 PM" ).size();
			const bool        apart = std::ranges::any_of( line.characters, [&]( const ocr::Character& c ) { return ( c.text == " " || c.text == "　" ) && c.to - c.from > digit; } );
			return alone || apart || beside( false ) ? TimeAtEnd::Stamp : TimeAtEnd::Text;
		}
		const auto next = beside( true );
		return next && timeDigit( read( *next ) ) > 0.0F ? TimeAtEnd::Stamp : TimeAtEnd::None;
	}

	// Whether two lines, one under the other, stand further apart than the lines over or under them do in their column.
	inline bool spacedOut( std::span<const ocr::Box> boxes, std::size_t upper, std::size_t lower )
	{
		const auto      middle  = []( const ocr::Box& b ) { return b.inner_y + ( b.inner_height / 2 ); };
		const ocr::Box& a       = boxes[upper];
		const ocr::Box& b       = boxes[lower];
		int             closest = std::numeric_limits<int>::max();
		for ( const ocr::Box& other : boxes )
		{
			if ( std::abs( other.inner_x - b.inner_x ) > b.inner_height )
			{
				continue;
			}
			const int pitch = middle( other ) < middle( a ) ? middle( a ) - middle( other ) : middle( other ) - middle( b );
			// Not one of their own rows.
			if ( pitch * 5 >= b.inner_height * 6 )
			{
				closest = std::min( closest, pitch );
			}
		}
		return closest < std::numeric_limits<int>::max() && ( middle( b ) - middle( a ) ) * 5 >= closest * 7;
	}

	// Whether one chat message ends and another begins between two lines (or parts of one row) that would run on: the
	// first has a message's time, or either seems to name a time but the lines there stand apart. The last line of a
	// message stands as close to the one before it as any, with the time or without.
	template <typename Read>
	[[nodiscard]] bool messageBetween( std::span<const ocr::Box> boxes, std::size_t upper, std::size_t lower, const Read& read )
	{
		const TimeAtEnd above = timeAtEnd( boxes, upper, read );
		return above == TimeAtEnd::Stamp || ( ( above == TimeAtEnd::Text || timeAtEnd( boxes, lower, read ) != TimeAtEnd::None ) && spacedOut( boxes, upper, lower ) );
	}

} // namespace lexiglance::platform

#endif // LEXIGLANCE_PLATFORM_OCR_MESSAGETIME_H
