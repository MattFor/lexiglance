#ifndef LEXIGLANCE_CORE_INTERFACEFILES_H
#define LEXIGLANCE_CORE_INTERFACEFILES_H

#include <span>
#include <string_view>

// The files in data/interface, built into the program (cmake/EmbedInterface.cmake writes the source).
namespace lexiglance::text
{

	struct BuiltinLanguage
	{
		std::string_view code;
		std::string_view name;
		std::string_view english;
	};

	extern const std::span<const BuiltinLanguage> builtin_languages;

	// A zip of them all, CODE.json each, and the English texts in en.json.
	extern const std::string_view builtin_files;

} // namespace lexiglance::text

#endif // LEXIGLANCE_CORE_INTERFACEFILES_H
