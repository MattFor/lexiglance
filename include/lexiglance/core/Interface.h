#ifndef LEXIGLANCE_CORE_INTERFACE_H
#define LEXIGLANCE_CORE_INTERFACE_H

#include <span>
#include <string>
#include <string_view>
#include <vector>

// The languages of the interface: the files in data/interface, built into the program, and those in the folder
// "interface" beside config.json, which add a language or correct one. Apart from Text.h, so that a program that does
// not translate does not carry them.
namespace lexiglance::text
{

	struct Language
	{
		std::string code;
		// In the language itself, and in English.
		std::string name;
		std::string english;
	};

	// Every language there is, English first and the others by their code.
	[[nodiscard]] std::vector<Language> languages();

	// The code of the language that the setting `interface_language` stands for; empty, that is the first language of the
	// system there is a translation for. The settings application and the daemon ask here, so both show the same one.
	[[nodiscard]] std::string resolve( std::string_view setting );

	// Shows the interface in the language of the setting from now on; returns its code.
	std::string use( std::string_view setting );

	// What resolve() takes `wanted` for ("pt_BR.UTF-8", "zh-TW", "nb-NO"), the languages wanted most first: "en" when
	// there is none of them.
	[[nodiscard]] std::string match( std::span<const std::string> wanted, std::span<const Language> available );

} // namespace lexiglance::text

#endif // LEXIGLANCE_CORE_INTERFACE_H
