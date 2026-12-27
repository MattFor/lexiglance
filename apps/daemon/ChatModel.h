#ifndef LEXIGLANCE_DAEMON_CHATMODEL_H
#define LEXIGLANCE_DAEMON_CHATMODEL_H

#include <lexiglance/config/Config.h>
#include <lexiglance/core/Error.h>
#include <lexiglance/core/Process.h>
#include <lexiglance/language/Language.h>
#include <lexiglance/translate/Chat.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace lexiglance::daemon
{

	// Translates with a language model over HTTP: the user's own server, or a model file that llama.cpp's server runs on
	// this computer, started when first needed. For the translation thread alone.
	class ChatModel
	{
	public:
		using GivenUp = std::function<bool()>;

		// Whether `settings` ask for one, and for this language (a downloaded model may be for some languages only).
		[[nodiscard]] static bool covers( const config::TranslationSettings& settings, const lang::Language& language );

		// The model file the settings name, and llama.cpp's server that runs it; empty paths when they are not there.
		[[nodiscard]] static std::filesystem::path file( const config::TranslationSettings& settings );
		[[nodiscard]] static std::filesystem::path runner();

		// Settings that differ from the ones before end the model that runs.
		void set( const config::TranslationSettings& settings );

		[[nodiscard]] Result<std::string> translate( const lang::Language& language, std::string_view text, const GivenUp& given_up );

		// Starts the model loading, so that a translation about to be asked for waits less.
		void warm();

		// Whether a model of Lexiglance's own runs, and ends it: it holds gigabytes.
		[[nodiscard]] bool loaded() noexcept;
		void               unload();

	private:
		// Where to send requests. Starts the model file's server and waits until its model is loaded.
		Result<std::string> address( const GivenUp& given_up );
		Result<>            start();
		// Has a server on this computer or network load its model, which it drops when nobody asked for a while. On a
		// thread of its own: one that loads for a request stops when that request is given up, so it would never finish.
		void wake( const std::string& address );

		config::TranslationSettings settings_;
		// The server takes only the model and the messages.
		bool plain_ = false;
		// A server that did not answer is left alone until then: each try may take seconds.
		std::optional<std::chrono::steady_clock::time_point> retry_;
		std::string                                          problem_;

		process::Child child_;
		int            port_  = 0;
		bool           ready_ = false;
		std::string    key_;
		// What the program calls itself, which only it was told.
		std::string name_;

		std::optional<std::chrono::steady_clock::time_point> answered_;
		std::chrono::steady_clock::time_point                woken_;
		std::atomic<bool>                                    waking_ = false;
		std::jthread                                         waker_;
	};

	// The models a server offers, by the names it takes ("translation.server_models").
	[[nodiscard]] Result<std::vector<std::string>> serverModels( const config::TranslationServer& server );

} // namespace lexiglance::daemon

#endif // LEXIGLANCE_DAEMON_CHATMODEL_H
