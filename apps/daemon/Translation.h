#ifndef LEXIGLANCE_DAEMON_TRANSLATION_H
#define LEXIGLANCE_DAEMON_TRANSLATION_H

#include "ChatModel.h"

#include <lexiglance/config/Config.h>
#include <lexiglance/core/Compat.h>
#include <lexiglance/core/Error.h>
#include <lexiglance/core/Health.h>
#include <lexiglance/language/Language.h>
#include <lexiglance/translate/Model.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace lexiglance::daemon
{

	// The sentence key: each press turns the translation at the pointer on or off. It goes by what was last asked for
	// there as well as by what is on show, which lags behind, so presses in quick succession each count.
	struct SentenceKey
	{
		// How far the pointer may have moved for a press to be at the same spot as what was asked for before it.
		static constexpr int reach = 24;

		// A translation was asked for at x, y.
		bool on = false;
		int  x  = 0;
		int  y  = 0;

		[[nodiscard]] constexpr bool near( int at_x, int at_y ) const noexcept
		{
			const int dx = at_x - x;
			const int dy = at_y - y;
			return ( dx * dx ) + ( dy * dy ) <= reach * reach;
		}

		// A press at a point, `over` a translation on show or not: whether it asks for a translation (or turns one off).
		[[nodiscard]] constexpr bool press( int at_x, int at_y, bool over ) noexcept
		{
			on = !( over || ( on && near( at_x, at_y ) ) );
			x  = at_x;
			y  = at_y;
			return on;
		}
	};

	// Text to translate as one line: whitespace runs as single spaces, and not more than a screenful.
	[[nodiscard]] std::string oneLine( std::string_view text );

	// The sentence around the captured text, as byte offsets into `sentence`. What a capture calls its sentence may be
	// whole lines that hold others too (OCR reads by the line). The name a line of chat begins with is left out when
	// the text is past it: a model makes nonsense of "[ALL] nick:". A word of the sentence's own (Статус:) stays.
	[[nodiscard]] std::pair<std::size_t, std::size_t> sentenceSpan( std::string_view sentence, std::size_t offset );

	// Sentences translated on a thread of their own: one at a time, and only the newest of those waiting (the pointer has
	// moved on from the others). A language model the settings ask for translates first, and each language's own model where
	// there is none or it cannot. Models load when first needed and are let go after a while unused, since
	// each holds several hundred megabytes; translations made are kept.
	class TranslationService
	{
	public:
		// Called on the translation thread when a request is done: the translation, or why there is none, and how long the
		// model worked on it.
		using Done = std::function<void( std::uint64_t ticket, Result<std::string>, std::chrono::microseconds took )>;

		explicit TranslationService( Done done );
		~TranslationService();

		TranslationService( const TranslationService& )            = delete;
		TranslationService& operator=( const TranslationService& ) = delete;
		TranslationService( TranslationService&& )                 = delete;
		TranslationService& operator=( TranslationService&& )      = delete;

		// Gives up what is being translated and all that is asked for from now on: whoever waits for it waits no longer.
		void stop() noexcept
		{
			stopping_ = true;
		}

		// A translation already made of `text`, if there is one.
		[[nodiscard]] std::optional<std::string> cached( const lang::Language& language, std::string_view text );

		// Translates `text`, written in `language`. A request still waiting is dropped for it, and one being translated is
		// given up for it, unless that is this very text: it then answers to the new ticket, so asking twice (the sentence
		// key pressed again) translates once.
		void request( std::uint64_t ticket, const lang::Language& language, std::string text );

		// Translates `text` and waits for it, at most `timeout` (lexiglancectl, the settings application): after the request
		// being worked on, before any waiting one.
		[[nodiscard]] Result<std::string> translateNow( const lang::Language& language, std::string text, std::chrono::seconds timeout );

		// Why text in `language` cannot be translated by its own model (it has none, or it is not downloaded), or empty.
		[[nodiscard]] static std::string unavailable( const lang::Language& language );

		// Why text in `language` cannot be translated as things are, a language model counted, or empty.
		[[nodiscard]] std::string problem( const lang::Language& language ) const;

		// What translates (Translation page). A change lets go of the translations made.
		void setEngine( const config::TranslationSettings& settings );

		// Models are loaded afresh when next needed (after a download, or one removed), and nothing translated before is
		// remembered.
		void reload();

		// Which weights to load for each language, and for those with no choice of their own (Translation page): a change
		// lets go of the loaded models and of the translations made.
		void setPrecisions( std::map<std::string, translate::Precision> languages, translate::Precision others );

		// Which weights `language` is loaded from, as the settings ask; what is downloaded may be the other ones.
		[[nodiscard]] translate::Precision precisionFor( const lang::Language& language ) const;

		// Loads the model for `language` ahead of a translation likely to come (the sentence key went down), so the
		// translation does not wait for it. Nothing when it is loaded, or not downloaded.
		void warm( const lang::Language& language );

		// The health report's check: whether each language that has a model has it downloaded, and that it translates
		// the language's test sentence. Waits for the translation thread.
		void diagnose( std::span<const lang::Language* const> languages, bool enabled, std::vector<health::Check>& out );

	private:
		struct Request
		{
			std::uint64_t         ticket   = 0;
			const lang::Language* language = nullptr;
			std::string           text;
		};

		void run( const std::stop_token& stop );
		// Translates with what the settings ask for, and remembers it (translation thread only).
		Result<std::string> translate( const lang::Language& language, const std::string& text, const std::function<bool()>& given_up );
		// The loaded model for `language`, loading it if need be (translation thread only).
		Result<translate::Model*> model( const lang::Language& language );
		void                      remember( const lang::Language& language, const std::string& text, const std::string& translation );

		Done                        done_;
		mutable std::mutex          mutex_;
		std::condition_variable_any wake_;
		std::optional<Request>      pending_;
		// The request being translated.
		std::optional<Request> active_;
		std::deque<Task>       jobs_;
		bool                   reload_   = false;
		std::atomic<bool>      stopping_ = false;
		// A warm() waiting to be done: the scans of a key held down ask again and again.
		bool warming_ = false;
		// A loaded model, which weights it came from (a language given the others is loaded afresh) and when it last
		// translated, so the models kept are those in use.
		struct Loaded
		{
			translate::Precision                  precision = translate::Precision::Compact;
			std::chrono::steady_clock::time_point used;
			std::unique_ptr<translate::Model>     model;
		};

		// The translation thread's alone; engine_ is what the settings ask of it.
		ChatModel                     chat_;
		config::TranslationSettings   engine_;
		std::map<std::string, Loaded> models_;
		// The weights each language asks for, and those languages not named here use.
		std::map<std::string, translate::Precision> precisions_;
		translate::Precision                        others_ = translate::Precision::Compact;
		std::chrono::steady_clock::time_point       last_used_;
		// A translation made before: what it was asked for (language code and text), how often it has come back, and how
		// long it is kept.
		struct Remembered
		{
			std::string                           key;
			std::string                           text;
			std::uint32_t                         uses = 1;
			std::chrono::steady_clock::time_point until;
		};

		// Made translations, the most recent first.
		std::list<Remembered> cache_;
		std::jthread          thread_;
	};

} // namespace lexiglance::daemon

#endif // LEXIGLANCE_DAEMON_TRANSLATION_H
