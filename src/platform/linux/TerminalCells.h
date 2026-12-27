#ifndef LEXIGLANCE_PLATFORM_LINUX_TERMINALCELLS_H
#define LEXIGLANCE_PLATFORM_LINUX_TERMINALCELLS_H

#include <lexiglance/core/Utf8.h>

#include <glib.h>

#include <algorithm>
#include <string_view>
#include <vector>

namespace lexiglance::platform
{

	// The cell each character of a terminal's row starts in, then the one after the last. Chinese, Japanese and Korean
	// characters and most emoji fill two, combining marks none, and a tab runs to the next multiple of eight.
	[[nodiscard]] inline std::vector<int> cellStarts( std::string_view row )
	{
		std::vector<int> starts{ 0 };
		for ( const char32_t c : utf8::codepoints( row ) )
		{
			const int at    = starts.back();
			const int wide  = g_unichar_iswide( c ) != 0 ? 2 : 1;
			const int width = g_unichar_iszerowidth( c ) != 0 ? 0 : wide;
			starts.push_back( at + ( c == U'\t' ? 8 - ( at % 8 ) : width ) );
		}
		return starts;
	}

	// The character that covers a cell; the last one for a cell past the end.
	[[nodiscard]] inline int characterAt( const std::vector<int>& starts, int cell )
	{
		const auto after = std::upper_bound( starts.begin() + 1, starts.end() - 1, cell );
		return static_cast<int>( after - starts.begin() ) - 1;
	}

} // namespace lexiglance::platform

#endif // LEXIGLANCE_PLATFORM_LINUX_TERMINALCELLS_H
