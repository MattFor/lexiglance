#ifndef LEXIGLANCE_PLATFORM_LINUX_LINKEDTEXT_H
#define LEXIGLANCE_PLATFORM_LINUX_LINKEDTEXT_H

#include <lexiglance/core/Utf8.h>

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lexiglance::platform
{

	// `length` characters of an element, from its character `start` on.
	template <typename Element>
	struct TextPiece
	{
		Element element;
		int     start  = 0;
		int     length = 0;
	};

	// The pieces that `length` characters of a text come from, from its character `from` on.
	template <typename Element>
	[[nodiscard]] std::vector<TextPiece<Element>> cut( const std::vector<TextPiece<Element>>& pieces, int from, int length )
	{
		std::vector<TextPiece<Element>> out;
		for ( const auto& piece : pieces )
		{
			const int first = std::max( from, 0 );
			const int last  = std::min( from + length, piece.length );
			if ( first < last )
			{
				out.push_back( { .element = piece.element, .start = piece.start + first, .length = last - first } );
			}
			from -= piece.length;
		}
		return out;
	}

	// The text of an element with that of the links in it, each of which AT-SPI gives as one U+FFFC. Where every character
	// comes from is kept: places on screen are asked of the element that has it.
	template <typename Element>
	class LinkedText
	{
	public:
		struct Link
		{
			Element     element;
			std::string text;
		};

		// The link at a U+FFFC of an element; none for an image.
		using Open = std::function<std::optional<Link>( const Element&, int )>;

		// `links`: how many may be opened, each of which asks the application several times.
		LinkedText( Open open, int links ) :
			open_( std::move( open ) ),
			links_( links )
		{
		}

		// Adds text of an element that starts at its character `start`, as it is.
		void add( const Element& element, std::string_view text, int start )
		{
			if ( text.empty() )
			{
				return;
			}
			if ( pieces_.empty() || pieces_.back().element != element || pieces_.back().start + pieces_.back().length != start )
			{
				pieces_.push_back( { .element = element, .start = start } );
			}
			pieces_.back().length += static_cast<int>( utf8::length( text ) );
			text_.append( text );
		}

		// The same, with the text of its links in their place.
		void addOpened( const Element& element, std::string_view text, int start, int depth = 0 )
		{
			constexpr std::string_view embedded = "\uFFFC";
			for ( auto at = text.find( embedded ); at != std::string_view::npos; at = text.find( embedded ) )
			{
				const std::string_view before = text.substr( 0, at );
				add( element, before, start );
				start += static_cast<int>( utf8::length( before ) );
				if ( const auto link = depth < max_depth && links_-- > 0 ? open_( element, start ) : std::nullopt )
				{
					addOpened( link->element, link->text, 0, depth + 1 );
				}
				else
				{
					add( element, embedded, start );
				}
				++start;
				text.remove_prefix( at + embedded.size() );
			}
			add( element, text, start );
		}

		[[nodiscard]] const std::string& text() const noexcept
		{
			return text_;
		}

		[[nodiscard]] const std::vector<TextPiece<Element>>& pieces() const noexcept
		{
			return pieces_;
		}

	private:
		static constexpr int max_depth = 4;

		Open                            open_;
		int                             links_ = 0;
		std::string                     text_;
		std::vector<TextPiece<Element>> pieces_;
	};

} // namespace lexiglance::platform

#endif // LEXIGLANCE_PLATFORM_LINUX_LINKEDTEXT_H
