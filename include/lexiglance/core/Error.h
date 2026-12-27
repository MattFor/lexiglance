#ifndef LEXIGLANCE_CORE_ERROR_H
#define LEXIGLANCE_CORE_ERROR_H

#include <lexiglance/core/Text.h>

#include <expected>
#include <format>
#include <string_view>

namespace lexiglance
{

	struct Error
	{
		text::Both message;
	};

	template <typename T = void>
	using Result = std::expected<T, Error>;

	template <typename... Args>
	[[nodiscard]] std::unexpected<Error> fail( std::format_string<const Args&...> format, const Args&... args )
	{
		return std::unexpected( Error{ text::both( format, args... ) } );
	}

	[[nodiscard]] inline std::unexpected<Error> failWith( const text::Both& context, const Error& error )
	{
		return fail( "{}: {}", context, error.message );
	}

} // namespace lexiglance

#endif // LEXIGLANCE_CORE_ERROR_H
