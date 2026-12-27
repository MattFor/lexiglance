#ifndef LEXIGLANCE_CORE_TEXT_H
#define LEXIGLANCE_CORE_TEXT_H

#include <concepts>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>

// The texts of the interface in the language in use (Interface.h). The English text in the source is the key, and what
// has no translation stays English. tools/interface.py collects the texts of tr(), both() and fail() (Error.h).
namespace lexiglance::text
{

	// A text for the log, the problem report and lexiglancectl, which stay English, and for the interface.
	struct Both
	{
		std::string english;
		// Empty when the interface shows the English one.
		std::string translated;

		Both() = default;

		// One that is the same in every language (a name, a path).
		template <typename T>
			requires std::constructible_from<std::string, T> && ( !std::same_as<std::remove_cvref_t<T>, Both> )
		Both( T&& same ) : // NOLINT(google-explicit-constructor): a text without a translation is one, too
			english( std::forward<T>( same ) )
		{
		}

		Both( std::string in_english, std::string in_language ) :
			english( std::move( in_english ) ),
			translated( std::move( in_language ) )
		{
		}

		[[nodiscard]] const std::string& shown() const noexcept
		{
			return translated.empty() ? english : translated;
		}

		[[nodiscard]] bool empty() const noexcept
		{
			return english.empty();
		}

		// Puts `more` behind this text with `between` in the middle: a further sentence, or the next of a list.
		Both& add( const Both& more, std::string_view between = " " );

		[[nodiscard]] bool operator==( const Both& ) const = default;
	};

	// Marks a text that is translated later, by known(): one in a table, say.
	[[nodiscard]] constexpr std::string_view mark( std::string_view english ) noexcept
	{
		return english;
	}

	// Whether `translation` can stand for `english`: the same placeholders ({} and {0}, %1), and the same tags.
	[[nodiscard]] bool fits( std::string_view english, std::string_view translation );

	using Texts = std::unordered_map<std::string, std::string>;

	// The translations in use from now on, in every thread.
	void setTexts( Texts translations );

	// The translation of a text that is marked elsewhere (the name of a language, say).
	[[nodiscard]] std::optional<std::string> find( std::string_view english );
	[[nodiscard]] Both                       known( std::string_view english );

	// The English of a text the settings application shows, for the log: the one whose translation, with anything in the
	// place of %1 to %9, is `shown`. What is no translation comes back as it is.
	[[nodiscard]] std::string english( std::string_view shown );

	namespace detail
	{

		// What an argument puts into the translated text.
		template <typename T>
		[[nodiscard]] const auto& shownArgument( const T& argument )
		{
			if constexpr ( requires { argument.shown(); } )
			{
				return argument.shown();
			}
			else
			{
				return argument;
			}
		}

		// The translation of `format` filled in, empty when there is none or it does not take these arguments.
		[[nodiscard]] std::string translated( std::string_view format, std::format_args arguments );

	} // namespace detail

	template <typename... Args>
	[[nodiscard]] Both both( std::format_string<const Args&...> format, const Args&... args )
	{
		std::string english = std::format( format, args... );
		// Filled in even without a translation of its own when an argument has one.
		std::string shown = detail::translated( format.get(), std::make_format_args( detail::shownArgument( args )... ) );
		if ( shown == english )
		{
			shown.clear();
		}
		return { std::move( english ), std::move( shown ) };
	}

	// The items one after another, for a text that lists them.
	[[nodiscard]] Both joined( const auto& items, std::string_view between = ", " )
	{
		Both out;
		for ( const auto& item : items )
		{
			out.add( both( "{}", item ), out.empty() ? "" : between );
		}
		return out;
	}

	// A text only the interface shows.
	template <typename... Args>
	[[nodiscard]] std::string tr( std::format_string<const Args&...> format, const Args&... args )
	{
		Both text = both( format, args... );
		return text.translated.empty() ? std::move( text.english ) : std::move( text.translated );
	}

} // namespace lexiglance::text

// In a text of another kind (the log) it is English.
template <>
struct std::formatter<lexiglance::text::Both> : std::formatter<std::string_view>
{
	auto format( const lexiglance::text::Both& text, std::format_context& context ) const
	{
		return std::formatter<std::string_view>::format( text.english, context );
	}
};

#endif // LEXIGLANCE_CORE_TEXT_H
