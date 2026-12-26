#ifndef LEXIGLANCE_LANGUAGE_LATIN_H
#define LEXIGLANCE_LANGUAGE_LATIN_H

#include <string_view>

namespace lexiglance::lang
{

	class Language;

	// Whether `text` can be translated from `language`, which is in Latin letters: enough of its words are the
	// language's, by its distinctive words and letters, and more of them than are English. Names, links and code count for
	// neither. foreignTo (Language.h) is the lenient opposite: what is neither may be looked up, not translated.
	[[nodiscard]] bool readsAs( std::string_view text, const Language& language );

} // namespace lexiglance::lang

#endif // LEXIGLANCE_LANGUAGE_LATIN_H
