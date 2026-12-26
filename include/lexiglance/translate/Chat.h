#ifndef LEXIGLANCE_TRANSLATE_CHAT_H
#define LEXIGLANCE_TRANSLATE_CHAT_H

#include <lexiglance/core/Error.h>

#include <string>
#include <string_view>

// Translating with a language model behind OpenAI's chat completions interface, which llama.cpp, Ollama, LM Studio and
// most services speak. Only the texts that go back and forth: the daemon sends them.
namespace lexiglance::translate
{

	// What the model is told, with {language} for the language's name and {text} for the text. A `user` message without
	// {text} would never show it the text: use promptFrom() for one a user wrote.
	struct Prompt
	{
		std::string system;
		std::string user = "{text}";

		[[nodiscard]] bool operator==( const Prompt& ) const = default;
	};

	// For any model that follows instructions.
	[[nodiscard]] Prompt defaultPrompt();

	// A prompt as written in the settings: the whole message when it says where the {text} goes, else instructions with
	// the text as the message after them; the default one when empty.
	[[nodiscard]] Prompt promptFrom( std::string_view written );

	// The body of a request. `plain` leaves out the options some services refuse (temperature, the length limit).
	[[nodiscard]] std::string chatRequest( std::string_view model, const Prompt& prompt, std::string_view language, std::string_view text, bool plain = false );

	// The translation in an answer, without what models add around it (their thoughts, quotes the text has none of), or
	// the error the server gave.
	[[nodiscard]] Result<std::string> chatAnswer( std::string_view body, std::string_view text );

	// The address to send requests to, from what the user typed: "localhost:11434", ".../v1" or the full one. Refuses
	// unencrypted http to anything but this computer and the local network.
	[[nodiscard]] Result<std::string> chatAddress( std::string_view typed );

	// Whether a full address is on this computer, so that the text does not leave it.
	[[nodiscard]] bool onThisComputer( std::string_view address );

} // namespace lexiglance::translate

#endif // LEXIGLANCE_TRANSLATE_CHAT_H
