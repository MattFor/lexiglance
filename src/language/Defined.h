#ifndef LEXIGLANCE_LANGUAGE_DEFINED_H
#define LEXIGLANCE_LANGUAGE_DEFINED_H

#include <lexiglance/core/Error.h>
#include <lexiglance/language/Language.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace lexiglance::json
{
	class Value;
}

// Languages defined by their files (docs/languages.md).
namespace lexiglance::lang
{

	// The largest a language file may be: they are a few KB, their rules included.
	inline constexpr std::uintmax_t max_language_file = 1U << 20U;

	[[nodiscard]] Result<std::unique_ptr<Language>> defineLanguage( const json::Value& root );

	// The dictionaries a language file recommends.
	[[nodiscard]] std::vector<Recommendation> recommendationsOf( const json::Value& root );

	// The translation model a language file names ("translation"), empty when it names none.
	[[nodiscard]] TranslationModel translationModelOf( const json::Value& root );

	// The letters a language file says only its language has ("distinctive_letters").
	[[nodiscard]] std::u32string distinctiveLettersOf( const json::Value& root );

	// The words a language file says only its language has ("distinctive_words"), a space before and after each.
	[[nodiscard]] std::u32string distinctiveWordsOf( const json::Value& root );

} // namespace lexiglance::lang

#endif // LEXIGLANCE_LANGUAGE_DEFINED_H
