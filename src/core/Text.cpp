#include <lexiglance/core/Text.h>

#include <lexiglance/core/Compat.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <tuple>
#include <utility>

namespace lexiglance::text
{

	namespace
	{

		AtomicShared<const Texts>& texts()
		{
			static AtomicShared<const Texts> current( std::make_shared<const Texts>() );
			return current;
		}

		bool digit( char c ) noexcept
		{
			return c >= '0' && c <= '9';
		}

		bool letter( char c ) noexcept
		{
			return ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' );
		}

		// The placeholders of a text, {} {} as {0} {1} so that a translation can change their order, and its tags. As in
		// tools/interface.py.
		std::tuple<std::set<std::string>, std::multiset<std::string>> marks( std::string_view text )
		{
			std::set<std::string>      placeholders;
			std::multiset<std::string> tags;
			int                        automatic = 0;
			for ( std::size_t i = 0; i < text.size(); ++i )
			{
				const std::string_view rest = text.substr( i );
				if ( rest.starts_with( "{{" ) || rest.starts_with( "}}" ) )
				{
					++i;
				}
				else if ( rest.front() == '{' || rest.front() == '}' )
				{
					const auto             end   = rest.find_first_of( "{}", 1 );
					const bool             whole = rest.front() == '{' && end != std::string_view::npos && rest[end] == '}';
					const std::string_view field = rest.substr( 0, whole ? end + 1 : 1 );
					placeholders.insert( whole && ( field[1] == '}' || field[1] == ':' ) ? "{" + std::to_string( automatic++ ) + std::string( field.substr( 1 ) ) : std::string( field ) );
					i += field.size() - 1;
				}
				else if ( rest.front() == '%' )
				{
					std::size_t end  = rest.starts_with( "%L" ) ? 2 : 1;
					const auto  from = end;
					while ( end < rest.size() && end < from + 2 && digit( rest[end] ) )
					{
						++end;
					}
					if ( end > from || rest.starts_with( "%n" ) )
					{
						placeholders.emplace( rest.substr( 0, std::max<std::size_t>( end, 2 ) ) );
					}
				}
				else if ( rest.front() == '<' && rest.size() > 1 && ( letter( rest[1] ) || rest[1] == '/' || rest[1] == '!' ) )
				{
					tags.emplace( rest.substr( 0, std::min( rest.find( '>' ), rest.size() - 1 ) + 1 ) );
				}
			}
			return { std::move( placeholders ), std::move( tags ) };
		}

		// The arguments of `translation` that make it `shown`, by their digit, and how much of it is not an argument.
		std::optional<std::pair<std::array<std::string_view, 10>, std::size_t>> argumentsIn( std::string_view shown, std::string_view translation )
		{
			std::array<std::string_view, 10> arguments;
			std::size_t                      fixed = 0;
			std::size_t                      at    = 0;
			std::optional<std::size_t>       open;
			while ( true )
			{
				std::size_t end = translation.find( '%' );
				while ( end != std::string_view::npos && ( end + 1 >= translation.size() || !digit( translation[end + 1] ) ) )
				{
					end = translation.find( '%', end + 1 );
				}
				const bool             last  = end == std::string_view::npos;
				const std::string_view piece = translation.substr( 0, end );
				const std::size_t      found = !open ? at : last ? shown.size() - std::min( shown.size(), piece.size() )
				                                                 : shown.find( piece, at );
				if ( found == std::string_view::npos || found < at || !shown.substr( found ).starts_with( piece ) || ( last && found + piece.size() != shown.size() ) )
				{
					return std::nullopt;
				}
				if ( open )
				{
					arguments[*open] = shown.substr( at, found - at );
				}
				fixed += piece.size();
				at = found + piece.size();
				if ( last )
				{
					return std::pair( arguments, fixed );
				}
				open = static_cast<std::size_t>( translation[end + 1] - '0' );
				translation.remove_prefix( end + 2 );
			}
		}

	} // namespace

	Both& Both::add( const Both& more, std::string_view between )
	{
		if ( !translated.empty() || !more.translated.empty() )
		{
			std::string shown_text = shown();
			// Chinese and Japanese put no space between sentences.
			shown_text.append( shown_text.ends_with( "。" ) && between == " " ? "" : between ).append( more.shown() );
			translated = std::move( shown_text );
		}
		english.append( between ).append( more.english );
		return *this;
	}

	bool fits( std::string_view english, std::string_view translation )
	{
		return !translation.empty() && marks( english ) == marks( translation );
	}

	void setTexts( Texts translations )
	{
		texts().store( std::make_shared<const Texts>( std::move( translations ) ) );
	}

	std::optional<std::string> find( std::string_view english )
	{
		const auto current = texts().load();
		const auto it      = current->find( std::string( english ) );
		return it != current->end() ? std::optional( it->second ) : std::nullopt;
	}

	Both known( std::string_view english )
	{
		return { std::string( english ), find( english ).value_or( std::string() ) };
	}

	std::string english( std::string_view shown )
	{
		const auto                        current = texts().load();
		std::string_view                  source;
		std::size_t                       most = 0;
		decltype( argumentsIn( {}, {} ) ) best;
		for ( const auto& [text, translation] : *current )
		{
			// The one with the least left to its arguments.
			if ( const auto found = argumentsIn( shown, translation ); found && found->second > most )
			{
				source = text;
				most   = found->second;
				best   = found;
			}
		}
		if ( !best )
		{
			return std::string( shown );
		}
		std::string out;
		for ( std::size_t i = 0; i < source.size(); ++i )
		{
			if ( source[i] == '%' && i + 1 < source.size() && digit( source[i + 1] ) )
			{
				out += english( best->first[static_cast<std::size_t>( source[++i] - '0' )] );
			}
			else
			{
				out += source[i];
			}
		}
		return out;
	}

	std::string detail::translated( std::string_view format, std::format_args arguments )
	{
		if ( texts().load()->empty() )
		{
			return {};
		}
		try
		{
			// Without a translation of its own it still takes arguments that have one.
			return std::vformat( find( format ).value_or( std::string( format ) ), arguments );
		}
		catch ( const std::format_error& )
		{
			return {};
		}
	}

} // namespace lexiglance::text
