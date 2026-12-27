#include "Daemon.h"

#include <lexiglance/config/Keys.h>
#include <lexiglance/core/Glob.h>
#include <lexiglance/core/Interface.h>
#include <lexiglance/core/Log.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Process.h>
#include <lexiglance/core/Utf8.h>
#include <lexiglance/core/Version.h>
#include <lexiglance/dictionary/Classify.h>
#include <lexiglance/ipc/Messages.h>
#include <lexiglance/language/Language.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <span>

#include <unistd.h>

#ifdef _WIN32
	#include "Elevation.h"
#endif

namespace lexiglance::daemon
{

	namespace
	{

		// Starts the settings application's update check. A daemon running as administrator starts it without those
		// rights (it downloads a setup and runs it), unless that cannot be done.
		bool startUpdateCheck( const std::filesystem::path& program, std::span<const std::string> arguments, [[maybe_unused]] bool elevated )
		{
#ifdef _WIN32
			if ( elevated && elevation::startUnelevated( program, arguments ) )
			{
				return true;
			}
#endif
			return process::startDetached( program, arguments );
		}

		cairo_status_t appendPng( void* closure, const unsigned char* data, unsigned int length )
		{
			static_cast<std::string*>( closure )->append( reinterpret_cast<const char*>( data ), length );
			return CAIRO_STATUS_SUCCESS;
		}

		double desktopScale( const platform::Backend* backend )
		{
			return backend != nullptr ? backend->scaleFactor() : 1.0;
		}

		dict::Markup markupFor( std::string_view name )
		{
			if ( name == "plain" )
			{
				return dict::Markup::Plain;
			}
			if ( name == "pango" )
			{
				return dict::Markup::Pango;
			}
			return dict::Markup::Html;
		}

		std::string_view textOf( const lookup::LookupResult& result )
		{
			return result.matchedText( result.matched_length );
		}

		render::Scheme schemeOf( config::ColorScheme scheme )
		{
			switch ( scheme )
			{
				case config::ColorScheme::Paper:
					return render::Scheme::Paper;
				case config::ColorScheme::Nord:
					return render::Scheme::Nord;
				case config::ColorScheme::Sakura:
					return render::Scheme::Sakura;
				case config::ColorScheme::Matcha:
					return render::Scheme::Matcha;
				case config::ColorScheme::Midnight:
					return render::Scheme::Midnight;
				case config::ColorScheme::Contrast:
					return render::Scheme::Contrast;
				case config::ColorScheme::Default:
					break;
			}
			return render::Scheme::Default;
		}

		render::Design designOf( config::PopupDesign design )
		{
			switch ( design )
			{
				case config::PopupDesign::Classic:
					return render::Design::Classic;
				case config::PopupDesign::Compact:
					return render::Design::Compact;
				case config::PopupDesign::Friendly:
					break;
			}
			return render::Design::Friendly;
		}

		// Which weights each language's model is loaded from, as the Translation page's choices say.
		std::map<std::string, translate::Precision> precisions( const config::TranslationSettings& settings )
		{
			std::map<std::string, translate::Precision> out;
			for ( const config::LanguageModel& language : settings.models )
			{
				out[language.language] = translate::precisionNamed( language.model );
			}
			return out;
		}

		// Identifies what a popup from the screen shows, so an identical one is not drawn again; 0 for other popups.
		std::uint64_t popupKey( bool from_screen, const platform::CapturedText& captured, std::uint32_t matched, int length, const platform::Rect& anchor, std::string_view translated )
		{
			if ( !from_screen )
			{
				return 0;
			}
			return std::hash<std::string>{}( std::format( "{}|{}|{}|{},{},{},{}|{}", captured.text, matched, length, anchor.x, anchor.y, anchor.width, anchor.height, translated ) );
		}

		// The language of the word under the pointer: of the text from there, or, on the hyphen or apostrophe inside a word
		// (кто-нибудь, пам'ять), of the letter before it.
		const lang::Language& wordLanguage( const platform::CapturedText& captured, const lang::Language* preferred, std::span<const lang::Language* const> enabled )
		{
			const std::string_view sentence = captured.sentence;
			const std::size_t      at       = captured.sentence_offset;
			if ( !lang::startsInKnownScript( captured.text, enabled ) && at > 0 && at <= sentence.size() )
			{
				std::size_t before = at - 1;
				while ( before > 0 && ( static_cast<unsigned char>( sentence[before] ) & 0xC0U ) == 0x80U )
				{
					--before;
				}
				if ( const auto letter = sentence.substr( before, at - before ); lang::startsInKnownScript( letter, enabled ) )
				{
					return lang::languageOf( letter, preferred, enabled );
				}
			}
			return lang::languageOf( captured.text, preferred, enabled );
		}

		// What of the captured text is looked up, only in the language its sentence is in where that tells. Nothing of a
		// selection in English when text of other languages is left alone: German spells some of its words the same (die).
		std::string_view textToLookUp( const platform::CapturedText& captured, bool known_selection, lookup::LookupOptions& options )
		{
			lang::keepSentenceLanguage( captured.sentence.empty() ? captured.text : captured.sentence, options.languages );
			const bool latin = lang::languageOf( captured.text, options.language, options.languages ).latin();
			return known_selection && latin && !lang::startsInKnownScript( captured.text, options.languages ) ? std::string_view() : captured.text;
		}

		// Puts the beginning of the word under the pointer in front of what was read (кни for книгу when pointing at its
		// у), from the sentence around it, in languages that separate their words.
		void startAtWord( platform::CapturedText& captured, const lang::Language& language )
		{
			const std::string_view sentence = captured.sentence;
			const std::size_t      at       = captured.sentence_offset;
			// Only when the sentence holds the text where the capture says it does, with its spaces.
			if ( !captured.spaces || captured.text.empty() || at >= sentence.size() || !sentence.substr( at ).starts_with( utf8::prefix( captured.text, 1 ) ) )
			{
				return;
			}
			// German words can be longer than the longest text looked up (Geschwindigkeitsbegrenzung).
			for ( std::size_t end = at + captured.text.size(); language.latin() && end < sentence.size() && sentence.substr( at ).starts_with( captured.text ); )
			{
				if ( !language.isLookupCharacter( utf8::decode( sentence, end ) ) )
				{
					break;
				}
				captured.text = sentence.substr( at, end - at );
			}
			const std::size_t start = lang::wordStart( sentence, at, language );
			if ( start >= at )
			{
				return;
			}
			const std::string_view before = sentence.substr( start, at - start );
			captured.rewound += utf8::length( before );
			captured.text.insert( 0, before );
			captured.sentence_offset = start;
		}

		// The sentence from where the captured text starts, when it holds that text there.
		std::string_view sentenceRest( const platform::CapturedText& captured )
		{
			if ( captured.sentence_offset >= captured.sentence.size() )
			{
				return {};
			}
			const std::string_view rest = std::string_view( captured.sentence ).substr( captured.sentence_offset );
			return rest.starts_with( captured.text ) || std::string_view( captured.text ).starts_with( rest ) ? rest : std::string_view();
		}

		// How many characters the wheel can choose: all that was read, or up to the end of its sentence, which the capture
		// may have cut short (scan.max_length) — a sentence to translate is often longer than a word to look up.
		std::size_t reach( const platform::CapturedText& captured )
		{
			return std::max( utf8::length( captured.text ), utf8::length( sentenceRest( captured ) ) );
		}

		void reachSentenceEnd( platform::CapturedText& captured )
		{
			if ( const auto rest = sentenceRest( captured ); rest.size() > captured.text.size() )
			{
				captured.text = std::string( rest );
			}
		}

		// The popup shows all of the text chosen with the wheel (`length` characters of `text`), although the lookup stops
		// at punctuation (a 、).
		void showWholeChoice( lookup::LookupResult& result, std::string_view text, int length )
		{
			if ( const auto chosen = utf8::prefix( text, static_cast<std::size_t>( std::max( 0, length ) ) ); chosen.size() > result.text.size() )
			{
				result.text     = std::string( chosen );
				result.selected = static_cast<std::uint32_t>( utf8::length( chosen ) );
			}
		}

		// Whether the pointer is on text chosen before, give or take a little: OCR's boxes hug the middle of the letters, and
		// a hand turning the wheel or pressing a key moves the pointer by a few pixels.
		bool onChosen( const platform::Rect& chosen, platform::Point point )
		{
			const int margin = std::clamp( chosen.height / 2, 4, 12 );
			return point.x >= chosen.x - margin && point.x < chosen.x + chosen.width + margin && point.y >= chosen.y - margin && point.y < chosen.y + chosen.height + margin;
		}

		// How many characters `text` has without the punctuation and spaces it ends with.
		std::size_t bareLength( std::string_view text )
		{
			std::u32string letters = utf8::toUtf32( text );
			while ( !letters.empty() && std::u32string_view( U" \u3000。．！？!?.,、…‥」』）)\"'»”’" ).contains( letters.back() ) )
			{
				letters.pop_back();
			}
			return letters.size();
		}

		// The rectangle holding them all; none for none.
		std::optional<platform::Rect> spanning( const std::vector<platform::Rect>& rects )
		{
			if ( rects.empty() )
			{
				return std::nullopt;
			}
			platform::Rect all = rects.front();
			for ( const platform::Rect& rect : rects )
			{
				all = all.united( rect );
			}
			return all;
		}

		std::size_t characters( const std::optional<platform::CapturedText>& captured )
		{
			return captured ? utf8::length( captured->text ) : 0;
		}

		platform::Rect pointBox( platform::Point point )
		{
			return { .x = point.x, .y = point.y, .width = 1, .height = 16 };
		}

		std::string pngBase64( cairo_surface_t* surface )
		{
			std::string png;
			cairo_surface_write_to_png_stream( surface, &appendPng, &png );
			return base64( png );
		}

		// Marks a pipeline thread as working on an item, so one stuck in a call to a hung application shows in the health
		// report.
		class BusyMark
		{
		public:
			explicit BusyMark( std::atomic<std::chrono::steady_clock::rep>& since ) :
				since_( &since )
			{
				since_->store( std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed );
			}

			~BusyMark()
			{
				since_->store( 0, std::memory_order_relaxed );
			}

			BusyMark( const BusyMark& )            = delete;
			BusyMark& operator=( const BusyMark& ) = delete;
			BusyMark( BusyMark&& )                 = delete;
			BusyMark& operator=( BusyMark&& )      = delete;

		private:
			std::atomic<std::chrono::steady_clock::rep>* since_;
		};

		// The start of a text on one line, for messages.
		std::string excerpt( std::string_view text, std::size_t characters = 16 )
		{
			const auto  head = utf8::prefix( text, characters );
			std::string out( head );
			std::ranges::replace( out, '\n', ' ' );
			std::ranges::replace( out, '\t', ' ' );
			while ( !out.empty() && out.back() == ' ' )
			{
				out.pop_back();
			}
			return head.size() < text.size() ? out + "…" : out;
		}

		// Profiles of dictionaries in a priority list, in its order (titles not installed get an empty one).
		std::vector<dict::Profile> profilesOf( const std::vector<config::DictionaryPreference>& preferences, const std::vector<std::shared_ptr<const dict::Dictionary>>& installed )
		{
			std::vector<dict::Profile> profiles;
			profiles.reserve( preferences.size() );
			for ( const auto& preference : preferences )
			{
				const auto it = std::ranges::find_if( installed, [&]( const auto& d ) { return d->info().title == preference.title; } );
				profiles.push_back( it != installed.end() ? dict::profile( **it ) : dict::Profile{ .title = preference.title } );
			}
			return profiles;
		}

	} // namespace

	Daemon::Daemon( std::unique_ptr<platform::Backend> backend, config::Config config ) :
		backend_( std::move( backend ) ),
		store_( paths::dictionariesDir() ),
		config_path_( paths::configFile() ),
		config_( std::make_shared<const config::Config>( std::move( config ) ) ),
		config_watch_( config_path_ )
	{
		actions_       = std::make_unique<ThreadPool>( 2, false, "lg-actions" );
		audio_actions_ = std::make_unique<ThreadPool>( 2, false, "lg-audio" );
		stats_.setEnabled( this->config()->statistics, this->config()->statistics_translations );
		stats_.load( paths::stateDir() / "statistics.json" );
		if ( lang::findLanguage( this->config()->language ) == nullptr )
		{
			log::warn( "unsupported language \"{}\": text is looked up in the language of its script", this->config()->language );
		}
	}

	Daemon::~Daemon()
	{
		// It applies settings through everything below.
		config_thread_ = {};
		// Whatever was counted since the last write is kept.
		stats_.save();
		log::setTap( {} );
		// Requests being worked on end with the socket, and may be waiting for a translation.
		if ( translation_ )
		{
			translation_->stop();
		}
		// The socket goes first: a new daemon can take over at once, and no request reaches a half torn down one.
		ipc_.stop();
#ifndef _WIN32
		// So does the short folder a deep runtime directory gets for it (run() made it); removed only when empty.
		if ( const auto folder = std::filesystem::path( paths::ipcEndpoint() ).parent_path(); folder != paths::runtimeDir() )
		{
			std::error_code ec;
			std::filesystem::remove( folder, ec );
		}
#endif
		audio_actions_.reset();
		actions_.reset();
		capture_thread_ = {};
		render_thread_  = {};
		import_thread_  = {};
	}

	void Daemon::noteStartupProblem( text::Both problem, std::string fix )
	{
		const std::scoped_lock lock( problems_mutex_ );
		startup_problems_.emplace_back( std::move( problem ), std::move( fix ) );
	}

#ifdef _WIN32
	void Daemon::setAdministrator( bool elevated, bool run_as_administrator, std::string program )
	{
		elevated_             = elevated;
		run_as_administrator_ = run_as_administrator;
		program_              = std::move( program );
	}
#endif

	void Daemon::requestQuit()
	{
		if ( backend_ )
		{
			backend_->quit();
		}
		{
			const std::scoped_lock lock( quit_mutex_ );
			quit_ = true;
		}
		quit_signal_.notify_all();
	}

	int Daemon::run()
	{
		reloadDictionaries();
		// Before the IPC server starts: it serves "translate" and "translation.reload", and a daemon
		// without desktop integration returns below without reaching the rest of the startup.
		translation_ = std::make_unique<TranslationService>( [this]( std::uint64_t ticket, Result<std::string> translated, std::chrono::microseconds took ) { translationDone( ticket, std::move( translated ), took ); } );
		translation_->setPrecisions( precisions( config()->translation ), translate::precisionNamed( config()->translation.model ) );
		translation_->setEngine( config()->translation );

		registerHandlers();

#ifndef _WIN32
		// The socket's directory (a Windows named pipe has none).
		if ( auto dir = paths::ensureDirectory( std::filesystem::path( paths::ipcEndpoint() ).parent_path(), true ); !dir )
		{
			log::error( "{}", dir.error().message );
			return 1;
		}
#endif
		if ( auto started = ipc_.startForUser(); !started )
		{
			log::error( "{}", started.error().message );
			return 1;
		}
		log::info( "listening on {}", paths::ipcEndpoint() );

		import_thread_ = std::jthread( [this]( const std::stop_token& stop ) { importLoop( stop ); } );
		config_thread_ = std::jthread( [this]( const std::stop_token& stop ) { watchConfig( stop ); } );

		if ( !backend_ )
		{
			log::warn( "no desktop integration: serving lookups and imports only" );
			std::unique_lock lock( quit_mutex_ );
			quit_signal_.wait( lock, [this] { return quit_; } );
			return 0;
		}

		platform::Events events;
		events.scan          = [this]( platform::Point point, const platform::WindowInfo& window, bool sentence, bool pressed ) { onScan( point, window, sentence, pressed ); };
		events.pressed       = [this] { press_next_ = true; };
		events.click_outside = [this]( platform::Point ) { onClickOutside(); };
		events.selection     = [this]( std::string text, platform::Point point ) { onSelection( std::move( text ), point ); };
		// Turns of the wheel kept for a popup that never came go with the trigger, and so does the popup, with any lookup
		// still on its way to one: unless the pointer was taken onto it to use it (an entry to copy, a word to hear or
		// send to Anki), which a click elsewhere closes as before.
		events.trigger_released = [this] { onTriggerReleased(); };
		// The settings application shows whether the trigger is seen (Overview, Health).
		events.trigger_changed = [this, told = false]( bool held ) mutable {
			// The trigger going down is a sentence key press waiting to happen: the model loads now, so the translation
			// does not wait for it. It is let go of again once nothing has been translated for a while.
			if ( const auto cfg = config(); held && cfg->translation.enabled && !cfg->translation.sentence_key.empty() )
			{
				const lang::Language* language = lang::findLanguage( cfg->language );
				if ( language != nullptr && cfg->translation.translates( language->code() ) )
				{
					translation_->warm( *language );
				}
			}
			told = held ? !backend_->withheld( {} ) : told;
			if ( told )
			{
				ipc_.broadcast( "trigger.changed", held ? R"({"held":true})" : R"({"held":false})" );
			}
		};
		events.popup_action   = [this]( std::size_t entry, render::PopupAction action ) { onPopupAction( entry, action ); };
		events.adjust_length  = [this]( int delta ) { onAdjustLength( delta ); };
		events.source_closed  = [this] { onClickOutside(); };
		events.session_ending = [this] { stats_.save(); };
		if ( auto started = backend_->start( std::move( events ) ); !started )
		{
			log::error( "{}", started.error().message );
			return 1;
		}
		backend_->configure( *config() );

		capture_thread_ = std::jthread( [this]( const std::stop_token& stop ) { captureLoop( stop ); } );
		update_thread_  = std::jthread( [this]( const std::stop_token& stop ) { updateLoop( stop ); } );
		render_thread_  = std::jthread( [this]( const std::stop_token& stop ) { renderLoop( stop ); } );

		const auto  cfg = config();
		std::string trigger;
		for ( const auto& key : cfg->scan.trigger )
		{
			// Spelled as the user is shown it, so a log and a bug report name the same keys.
			trigger.append( trigger.empty() ? "" : " + " ).append( config::displayName( key ) );
		}
		log::info(
				"{} {} ready: backend {}, scale {:.3g}x, {} theme, {}, trigger {}",
				app_name,
				version,
				backend_->name(),
				backend_->scaleFactor(),
				backend_->prefersDarkTheme() ? "dark" : "light",
				backend_->supportsTransparency() ? "compositing" : "no compositor",
				trigger.empty() ? "(none)" : trigger
		);
		logSetup( *cfg );
		backend_->run();
		log::info( "shutting down" );
		return 0;
	}

	// What this daemon is working with, in the log: enough that a log alone says why a lookup did or did not happen,
	// without asking the user which settings they had.
	void Daemon::logSetup( const config::Config& cfg )
	{
		const auto  set = dictionaries_.load();
		std::string titles;
		for ( const auto& loaded : set->all() )
		{
			if ( titles.size() > 400 )
			{
				titles.append( ", ..." );
				break;
			}
			const auto& dictionary = *loaded.dictionary;
			// What each one brings, which is why a kanji or frequency list shows no words.
			std::string holds = "empty";
			if ( !dictionary.terms().empty() )
			{
				holds = std::format( "{} terms", dictionary.terms().size() );
			}
			else if ( !dictionary.kanji().empty() )
			{
				holds = std::format( "{} kanji", dictionary.kanji().size() );
			}
			else if ( !dictionary.meta().empty() )
			{
				holds = std::format( "{} frequencies or pitch accents", dictionary.meta().size() );
			}
			titles.append( titles.empty() ? "" : ", " ).append( loaded.name ).append( std::format( " ({})", holds ) );
		}
		log::info( "dictionaries: {}", titles.empty() ? "none installed or enabled" : titles );

		std::string languages;
		for ( const lang::Language* language : languagesInUse( cfg ) )
		{
			languages.append( languages.empty() ? "" : ", " ).append( language->name() );
		}
		const auto ocr = [&] -> std::string_view {
			switch ( cfg.scan.ocr )
			{
				case config::OcrMode::Off:
					return "off";
				case config::OcrMode::Always:
					return "always";
				case config::OcrMode::Fallback:
					break;
			}
			return "when an application exposes no text";
		}();
		log::info(
				"reading: languages {}, up to {} characters, accessibility {}, OCR {}, selections {}",
				languages.empty() ? "none" : languages,
				cfg.scan.max_length,
				cfg.scan.accessibility ? "on" : "off",
				ocr,
				cfg.scan.selection == config::SelectionMode::Off ? "off" : "on"
		);
		log::info(
				"popup: {} px wide, font {} px{}, highlight {}, audio {}, Anki {}",
				cfg.popup.width,
				cfg.popup.font_size,
				cfg.popup.font_family.empty() ? std::string() : std::format( " ({})", cfg.popup.font_family ),
				cfg.scan.highlight ? "on" : "off",
				[&] {
					if ( !cfg.audio.enabled )
					{
						return "off";
					}
					return cfg.audio.autoplay ? "on, playing by itself" : "on";
				}(),
				cfg.anki.enabled ? cfg.anki.deck : std::string( "off" )
		);
	}

	// ---------------------------------------------------------------------------------------------------------------------
	// Configuration and dictionaries
	// ---------------------------------------------------------------------------------------------------------------------

	Result<> Daemon::applyConfig( config::Config config, bool save )
	{
		const std::scoped_lock applying( apply_mutex_ );
		// An import's reloadDictionaries() must not store its older copy over this one; released before calling it.
		std::unique_lock reload_lock( reload_mutex_ );
		if ( save )
		{
			if ( auto saved = config.save( config_path_ ); !saved )
			{
				return saved;
			}
			config_watch_.own();
		}
		// Only an actual change applies, so --verbose survives unrelated edits.
		const auto previous = this->config();
		if ( const auto level = log::parseLevel( config.log_level ); level && previous && previous->log_level != config.log_level )
		{
			log::setLevel( *level );
		}

		auto snapshot = std::make_shared<const config::Config>( std::move( config ) );
		if ( !previous || previous->interface_language != snapshot->interface_language )
		{
			text::use( snapshot->interface_language );
		}
		config_.store( snapshot );
		reload_lock.unlock();
		stats_.setEnabled( snapshot->statistics, snapshot->statistics_translations );
		if ( translation_ )
		{
			translation_->setPrecisions( precisions( snapshot->translation ), translate::precisionNamed( snapshot->translation.model ) );
			translation_->setEngine( snapshot->translation );
		}
		log::info(
				"settings {}: scanning {}, OCR {}, accessibility {}, {} dictionaries",
				save ? "saved" : "reloaded",
				snapshot->paused ? "paused" : "on",
				[&] {
					if ( snapshot->scan.ocr == config::OcrMode::Off )
					{
						return "off";
					}
					return snapshot->scan.ocr == config::OcrMode::Always ? "always" : "as needed";
				}(),
				snapshot->scan.accessibility ? "on" : "off",
				dictionaries_.load()->all().size()
		);
		capture_requests_.post( { .refresh = true } );
		if ( backend_ )
		{
			backend_->post( [this, snapshot] {
				backend_->configure( *snapshot );
				if ( snapshot->paused )
				{
					dismiss();
				}
			} );
		}
		// Settings read from the file are not written back: the file may be another computer's, with other dictionaries.
		reloadDictionaries( save );
		ipc_.broadcast( "config.changed", "{}" );
		return {};
	}

	// `save`: a dictionary new here is written to the settings file; `removed`: a dictionary just removed (or replaced by
	// a newer revision) leaves the settings too.
	void Daemon::reloadDictionaries( bool save, std::string_view removed )
	{
		const std::scoped_lock applying( apply_mutex_ );
		const std::scoped_lock lock( reload_mutex_ );

		std::vector<Error> errors;
		auto               installed = std::make_shared<std::vector<std::shared_ptr<const dict::Dictionary>>>( store_.loadAll( &errors ) );
		{
			const std::scoped_lock problems_lock( problems_mutex_ );
			load_errors_.clear();
			for ( const auto& error : errors )
			{
				log::warn( "{}", error.message );
				load_errors_.push_back( error.message );
			}
		}

		// Keep the configured order, those not installed here included: forgetting them, a computer sharing the settings
		// file with another that has other dictionaries would write it back and forth for ever.
		auto cfg     = *config();
		bool changed = !removed.empty() && std::erase_if( cfg.dictionaries, [&]( const config::DictionaryPreference& preference ) { return preference.title == removed; } ) > 0;
		// A newly installed dictionary goes where it belongs (a word dictionary before names, kanji and frequency lists),
		// not simply last.
		if ( std::ranges::any_of( *installed, [&]( const auto& d ) { return cfg.dictionary( d->info().title ) == nullptr; } ) )
		{
			auto placed = profilesOf( cfg.dictionaries, *installed );
			for ( const auto& dictionary : *installed )
			{
				if ( cfg.dictionary( dictionary->info().title ) != nullptr )
				{
					continue;
				}
				auto       added = dict::profile( *dictionary );
				const auto at    = static_cast<std::ptrdiff_t>( dict::insertionPoint( placed, added ) );
				cfg.dictionaries.insert( cfg.dictionaries.begin() + at, { .title = dictionary->info().title, .enabled = true } );
				// Installing a dictionary of a language that is off until chosen chooses it.
				if ( const auto* language = lang::findLanguage( dict::dictionaryLanguage( *dictionary ) ); language != nullptr && language->offUntilChosen() )
				{
					std::erase( cfg.disabled_languages, language->code() );
				}
				placed.insert( placed.begin() + at, std::move( added ) );
				changed = true;
			}
		}

		std::vector<lookup::LoadedDictionary> enabled;
		for ( const auto& preference : cfg.dictionaries )
		{
			const auto it = std::ranges::find_if( *installed, [&]( const auto& d ) { return d->info().title == preference.title; } );
			if ( it == installed->end() || !preference.enabled )
			{
				continue;
			}
			( *it )->prefetchIndexes();
			enabled.push_back(
					{
							.dictionary = *it,
							.styles     = std::make_shared<const dict::StyleSheet>( dict::StyleSheet::parse( ( *it )->styles() ) ),
							.name       = ( *it )->info().title,
					}
			);
		}

		if ( changed )
		{
			// Never over a hand edit the watcher has yet to apply.
			if ( save && !config_watch_.pending() )
			{
				if ( auto saved = cfg.save( config_path_ ); !saved )
				{
					log::warn( "{}", saved.error().message );
				}
				config_watch_.own();
			}
			config_.store( std::make_shared<const config::Config>( std::move( cfg ) ) );
		}
		auto languages = std::make_shared<std::vector<std::string>>();
		for ( const auto& loaded : enabled )
		{
			if ( !loaded.dictionary->terms().empty() )
			{
				languages->push_back( dict::dictionaryLanguage( *loaded.dictionary ) );
			}
		}
		dictionary_languages_.store( std::move( languages ) );
		installed_.store( std::move( installed ) );
		dictionaries_.store( std::make_shared<const lookup::DictionarySet>( std::move( enabled ) ) );
		// OCR follows the languages of the dictionaries.
		capture_requests_.post( { .refresh = true } );
	}

	std::vector<const lang::Language*> Daemon::languagesInUse( const config::Config& cfg ) const
	{
		const auto codes = dictionary_languages_.load();
		return lang::languagesWithWords( lang::enabledLanguages( cfg.disabled_languages ), codes ? std::span<const std::string>( *codes ) : std::span<const std::string>() );
	}

	render::PopupStyle Daemon::styleFor( const config::Config& cfg ) const
	{
		const auto& popup = cfg.popup;
		const bool  dark  = popup.theme == config::Theme::Dark || ( popup.theme == config::Theme::Auto && backend_ && backend_->prefersDarkTheme() );

		const auto colour = []( const std::string& hex ) { return hex.empty() ? std::nullopt : render::Color::parse( hex ); };

		render::PopupStyle style;
		style.theme = render::Theme::make( schemeOf( popup.scheme ), dark ).withColors( colour( popup.background_color ), colour( popup.text_color ), colour( popup.accent_color ), colour( popup.border_color ) );
		for ( const auto& named : popup.colors )
		{
			if ( const auto value = render::Color::parse( named.value ) )
			{
				( void )style.theme.set( named.name, *value );
			}
		}
		style.scale            = popup.scale > 0.0 ? popup.scale : desktopScale( backend_.get() );
		style.width            = popup.width;
		style.max_height       = popup.max_height;
		style.font_size        = popup.font_size;
		style.font_family      = popup.font_family;
		style.show_frequencies = popup.show_frequencies;
		style.show_pitch       = popup.show_pitch;
		style.show_tags        = popup.show_tags;
		style.show_furigana    = popup.show_furigana;
		style.rounded          = !backend_ || backend_->supportsTransparency();
		style.audio_button     = popup.show_buttons && cfg.audio.enabled && !cfg.audio.sources.empty();
		style.anki_button      = popup.show_buttons && cfg.anki.enabled;
		style.button_size      = popup.button_size;
		style.design           = designOf( popup.design );
		style.padding          = popup.padding;
		style.corner_radius    = popup.corner_radius;
		style.border_width     = popup.border_width;
		style.opacity          = popup.opacity / 100.0;
		style.headword_size    = popup.headword_size;
		style.furigana_size    = popup.furigana_size;
		style.show_reading     = popup.show_reading;
		style.show_inflection  = popup.show_inflection;
		style.show_dictionary  = popup.show_dictionary;
		style.show_kanji       = popup.show_kanji;
		style.max_senses       = popup.max_senses;
		return style;
	}

	lookup::LookupOptions Daemon::lookupOptions( const config::Config& cfg )
	{
		return {
			.max_length       = static_cast<std::size_t>( cfg.scan.max_length ),
			.max_results      = static_cast<std::size_t>( cfg.popup.max_results ),
			.search_kanji     = cfg.scan.search_kanji,
			.max_dictionaries = static_cast<std::size_t>( cfg.popup.max_dictionaries ),
			.language         = lang::findLanguage( cfg.language ),
			.languages        = lang::enabledLanguages( cfg.disabled_languages ),
		};
	}

	lookup::LookupResult Daemon::sampleLookup( const std::shared_ptr<const lookup::DictionarySet>& set, const config::Config& cfg )
	{
		for ( const lang::Language* language : lang::enabledLanguages( cfg.disabled_languages ) )
		{
			for ( const std::string_view word : language->sampleWords() )
			{
				if ( auto result = ipc_translator_.lookup( set, word, lookupOptions( cfg ) ); !result.empty() )
				{
					return result;
				}
			}
		}
		return {};
	}

	// ---------------------------------------------------------------------------------------------------------------------
	// Pipeline
	// ---------------------------------------------------------------------------------------------------------------------

	void Daemon::forgetTranslation()
	{
		const std::scoped_lock lock( translating_mutex_ );
		translating_.reset();
	}

	void Daemon::onScan( platform::Point point, const platform::WindowInfo& window, bool sentence, bool sentence_pressed )
	{
		const bool press = std::exchange( press_next_, false );
		const auto cfg   = config();
		if ( window.own || cfg->paused )
		{
			return;
		}
		if ( std::ranges::any_of( cfg->scan.ignored_windows, [&]( const std::string& pattern ) { return globMatch( pattern, window.wm_class ); } ) )
		{
			return;
		}
		const bool over = backend_->popupVisible() && current_.chosen && onChosen( *current_.chosen, point );
		// On text chosen with the wheel: over it, or where it was read while its popup is still on its way.
		const bool choice = forced_length_ > 0 && ( over || sentence_key_.near( point.x, point.y ) );
		// Each press of the sentence key decides: where a translation was asked for it turns it off (the same text is
		// looked up without one), anywhere else it translates. Between presses the key stays down, so the choice holds
		// until the next one. Nothing is thrown away by pressing again: the screen as it was read and the translations
		// made are kept, and one being made goes on for whoever asks for it next.
		if ( sentence_pressed )
		{
			translation_off_ = !sentence_key_.press( point.x, point.y, over && current_.keeps );
			if ( translation_off_ )
			{
				log::debug( "translation: turned off with the sentence key" );
				forgetTranslation();
				// The translation still on show is as good as gone: the next press is not over one.
				current_.keeps = false;
				// What the wheel chose stays chosen: only the translation goes.
				post( { .point = point, .window = window, .length = forced_length_, .sentence = false }, true );
				return;
			}
		}
		// A translation stays while the pointer is over what it translates: the key let go, the pointer moving along the
		// sentence. So does text chosen with the wheel: the hand on the wheel moves the pointer by a few pixels, which
		// would otherwise look the word up afresh and undo the choice.
		else if ( ( over && current_.keeps ) || choice )
		{
			return;
		}
		// Turned off a moment ago: the key is still held, so nothing is translated until it is let go and pressed again.
		const bool translate = sentence && !translation_off_ && cfg->translation.enabled;
		if ( translate )
		{
			// The model loads while the screen is read: that of the language on show, else of the one text is read in first.
			const lang::Language* language = backend_->popupVisible() && current_.shown ? current_.shown->result.language : lang::findLanguage( cfg->language );
			if ( language != nullptr && cfg->translation.translates( language->code() ) )
			{
				translation_->warm( *language );
			}
		}
		// The sentence key over text chosen with the wheel translates just that text.
		if ( choice && translate )
		{
			post( { .length = forced_length_, .sentence = true }, true );
			return;
		}
		forced_length_ = 0;
		// What the next press of the key goes by: whether this spot is being translated.
		sentence_key_ = { .on = translate, .x = point.x, .y = point.y };
		post( { .point = point, .window = window, .sentence = translate, .press = press }, sentence_pressed );
	}

	void Daemon::post( CaptureRequest request, bool acted )
	{
		request.generation = ++generation_;
		if ( acted )
		{
			acted_.store( request.generation );
		}
		// A popup is on its way, unless nothing is found: turns of the wheel are kept for it.
		awaiting_       = true;
		const bool keep = request.press;
		capture_requests_.post( std::move( request ), keep );
	}

	void Daemon::onSelection( std::string text, platform::Point point )
	{
		if ( config()->paused )
		{
			return;
		}
		capture_requests_.post( { .generation = ++generation_, .point = point, .text = std::move( text ) } );
	}

	void Daemon::onTriggerReleased()
	{
		pending_wheel_   = 0;
		translation_off_ = false;
		sentence_key_.on = false;
		awaiting_        = false;
		if ( !backend_->pointerOnPopup() )
		{
			++generation_;
			dismiss();
		}
	}

	void Daemon::onClickOutside()
	{
		if ( backend_->popupVisible() )
		{
			++generation_;
			dismiss();
		}
	}

	void Daemon::dismiss()
	{
		if ( current_.shown )
		{
			log::debug( "popup closed" );
		}
		backend_->hidePopup();
		backend_->hideHighlight();
		current_ = {};
		// The text the wheel chose goes with its popup: pressing the trigger there again looks it up afresh.
		forced_length_   = 0;
		sentence_key_.on = false;
		awaiting_        = false;
		shown_key_.store( 0 );
		cancelled_.store( generation_.load() );
		autoplayed_.clear();
	}

	// A popup belongs to the latest scan, or shows exactly what the latest scan found (the pointer moved within the same
	// text meanwhile), and nothing was dismissed since it was asked for: the fuller image of a popup closed a moment ago, an
	// Anki check mark or a translation arriving late must not bring it back.
	bool Daemon::current( std::uint64_t generation, std::uint64_t key ) const
	{
		return generation > cancelled_.load() && ( generation == generation_.load() || ( key != 0 && key == latest_key_.load() ) );
	}

	// Whether what a capture found is already on screen, or on its way there.
	bool Daemon::showing( std::uint64_t key, std::uint64_t posted_key, std::uint64_t posted_generation ) const
	{
		return key != 0 && ( key == shown_key_.load() || ( key == posted_key && posted_generation > cancelled_.load() ) );
	}

	void Daemon::onAdjustLength( int delta )
	{
		log::debug( "length step {:+}", delta );
		// The popup is still on its way (a slow capture, OCR, is reading): the turn is kept for it. With none coming
		// (nothing was found here) a turn is for nothing, and not for whatever is pointed at next.
		if ( !backend_->popupVisible() )
		{
			pending_wheel_ = awaiting_ ? pending_wheel_ + delta : 0;
			return;
		}
		if ( !current_.shown || current_.shown->result.text.empty() )
		{
			return;
		}
		// One more than was read asks for the rest of the sentence, over its other lines.
		const auto available = static_cast<int>( std::max( current_.shown->available, utf8::length( current_.shown->result.text ) ) ) + ( current_.shown->whole ? 0 : 1 );
		const int  now       = forced_length_ > 0 ? forced_length_ : static_cast<int>( current_.shown->result.matched_length );
		forced_length_       = std::clamp( now + delta, 1, std::max( 1, available ) );
		// A translation asked for with the sentence key follows: it translates the text chosen now.
		post( { .length = forced_length_, .sentence = current_.keeps || sentence_key_.on }, true );
	}

	void Daemon::onPopupAction( std::size_t entry, render::PopupAction action )
	{
		log::debug( "popup action {} on entry {}", action == render::PopupAction::Audio ? "audio" : "anki", entry );
		const auto& shown = current_.shown;
		if ( !shown || entry >= shown->result.terms.size() )
		{
			return;
		}
		if ( action == render::PopupAction::Audio )
		{
			// The middle button plays a pronunciation without a speaker to aim at, so it can be pressed when there is
			// nothing to play; silence would look like a fault.
			if ( const auto cfg = config(); !cfg->audio.enabled || cfg->audio.sources.empty() )
			{
				backend_->showBadge( text::tr( "Pronunciations are turned off" ), std::chrono::milliseconds( 1400 ) );
				return;
			}
			playAudio( shown, entry, true );
		}
		else if ( entry < current_.notes.size() && current_.notes[entry] == render::NoteState::Exists && !config()->anki.allow_duplicates )
		{
			backend_->showBadge( text::tr( "Already in Anki" ), std::chrono::milliseconds( 1400 ) );
		}
		else
		{
			addToAnki( shown, entry );
		}
	}

	void Daemon::playAudio( std::shared_ptr<const Shown> shown, std::size_t entry, bool report )
	{
		( void )audio_actions_->submit( [this, shown = std::move( shown ), entry, settings = config()->audio, report, asked = ++audio_asked_] {
			const auto& term    = shown->result.terms[entry];
			const auto  started = std::chrono::steady_clock::now();
			auto        clip    = audio_.find( term.expression, term.reading, shown->result.language, settings );
			if ( clip && asked != audio_asked_.load() )
			{
				return;
			}
			auto       played = clip ? audio_.play( term.expression, term.reading, shown->result.language, settings ) : Result<>( std::unexpected( clip.error() ) );
			const auto took   = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - started );
			if ( played )
			{
				log::info( "audio: played «{}» in {} ms", term.expression, took.count() );
				stats_.recordAudio();
				return;
			}
			log::warn( "audio: «{}» not played: {}", term.expression, played.error().message );
			if ( report )
			{
				backend_->post( [this, message = played.error().message.shown()] { backend_->showBadge( message, std::chrono::milliseconds( 1800 ) ); } );
			}
		} );
	}

	void Daemon::checkNotes( CurrentPopup popup )
	{
		( void )actions_->submit( [this, popup = std::move( popup ), cfg = config()]() mutable {
			// Popups change quickly while the pointer moves; only the one still on screen is checked.
			if ( !current( popup.generation, popup.key ) )
			{
				return;
			}
			const NoteContext context{ .sentence = popup.shown->sentence, .sentence_offset = popup.shown->sentence_offset };
			auto              addable = canAddNotes( cfg->anki, popup.shown->result, context );
			if ( !addable || !current( popup.generation, popup.key ) || std::ranges::all_of( *addable, []( bool can ) { return can; } ) )
			{
				return;
			}
			popup.notes.clear();
			for ( const bool can : *addable )
			{
				popup.notes.push_back( can ? render::NoteState::New : render::NoteState::Exists );
			}
			render_requests_.post( { .generation = popup.generation, .shown = popup.shown, .anchor = popup.anchor, .highlight = popup.highlight, .notes = std::move( popup.notes ), .source = popup.source, .key = popup.key, .chosen = popup.chosen, .keeps = popup.keeps } );
		} );
	}

	void Daemon::addToAnki( std::shared_ptr<const Shown> shown, std::size_t entry )
	{
		const auto cfg = config();
		backend_->showBadge( text::tr( "Adding…" ), std::chrono::seconds( 20 ) );
		( void )actions_->submit( [this, shown = std::move( shown ), entry, cfg, generation = current_.generation] {
			const auto& term = shown->result.terms[entry];
			NoteContext context{ .sentence = shown->sentence, .sentence_offset = shown->sentence_offset };
			const bool  wants_audio = cfg->audio.enabled && std::ranges::any_of( cfg->anki.fields, []( const config::AnkiField& field ) { return field.value.contains( "{audio}" ); } );
			if ( wants_audio )
			{
				if ( auto clip = audio_.find( term.expression, term.reading, shown->result.language, cfg->audio ) )
				{
					context.audio = *clip;
				}
			}
			auto       added   = addNote( cfg->anki, shown->result, term, context );
			text::Both message = added ? text::both( "Added to Anki ✓" ) : added.error().message;
			if ( added )
			{
				log::info( "anki: added «{}» to {} ({})", term.expression, cfg->anki.deck, cfg->anki.model );
				stats_.recordAnki();
			}
			else
			{
				log::warn( "anki: {}", message );
			}
			const bool present = added.has_value() || message.english == already_in_anki;
			backend_->post( [this, message = message.shown(), ok = added.has_value(), present, generation, entry] {
				backend_->showBadge( message, std::chrono::milliseconds( ok ? 1400 : 2600 ) );
				// The button turns into a check mark once Anki has the note.
				if ( present && current_.generation == generation && current_.shown )
				{
					auto notes = current_.notes;
					notes.resize( std::max( notes.size(), current_.shown->result.terms.size() ), render::NoteState::Unknown );
					notes[entry] = render::NoteState::Exists;
					render_requests_.post( { .generation = generation, .shown = current_.shown, .anchor = current_.anchor, .highlight = current_.highlight, .notes = std::move( notes ), .source = current_.source, .key = current_.key, .chosen = current_.chosen, .keeps = current_.keeps } );
				}
			} );
		} );
	}

	void Daemon::refreshCapture( CaptureState& state, const config::Config& cfg )
	{
		const auto& scan = cfg.scan;
		// The capture words its state in the language of the interface.
		std::string wanted = std::format( "{}|{}|{}|{}|{}|{}", cfg.interface_language, scan.accessibility, static_cast<int>( scan.ocr ), scan.ocr_vertical, scan.ocr_model, static_cast<int>( scan.ocr_engine ) );
		for ( const auto& pattern : scan.ocr_windows )
		{
			wanted.append( "|" ).append( pattern );
		}
		// OCR only loads the recognisers of the languages in use.
		const auto in_use = languagesInUse( cfg );
		for ( const lang::Language* language : in_use )
		{
			wanted.append( "|+" ).append( language->code() );
		}
		if ( state.capture && wanted == state.signature && state.resets == capture_resets_.load() )
		{
			return;
		}
		state.last.reset();
		state.capture.reset();
		config::Config effective = cfg;
		effective.disabled_languages.clear();
		for ( const lang::Language* language : lang::languages() )
		{
			if ( !std::ranges::contains( in_use, language ) )
			{
				effective.disabled_languages.emplace_back( language->code() );
			}
		}
		state.capture      = backend_->createTextCapture( effective );
		state.upkeep       = state.capture ? state.capture->idle() : std::nullopt;
		state.signature    = std::move( wanted );
		state.resets       = capture_resets_.load();
		text::Both label   = state.capture ? state.capture->describe() : text::both( "unavailable" );
		text::Both problem = state.capture ? state.capture->problem() : text::both( "the text capture could not be created" );
		if ( problem.empty() )
		{
			log::info( "text capture: {}", label );
		}
		else
		{
			// A warning rather than news: the health report counts this as an error, and only warnings and errors reach
			// its recent problems and the settings application's log panel. One entry per line, so the line breaks
			// meant for the report do not turn into entries of their own here.
			std::string flat = problem.english;
			std::ranges::replace( flat, '\n', ' ' );
			log::warn( "text capture: {} - {}", label, flat );
		}
		{
			const std::scoped_lock lock( capture_status_mutex_ );
			capture_status_  = std::move( label );
			capture_problem_ = std::move( problem );
		}
		// The settings application shows what is read now as soon as it is ready, after a download too.
		ipc_.broadcast( "status.changed", statusJson() );
	}

	Daemon::Reading Daemon::readRequest( CaptureState& state, CaptureRequest& request, const config::Config& cfg )
	{
		Reading reading;
		if ( request.length > 0 )
		{
			// Text chosen with the wheel beyond what was read: the whole sentence at the same spot, over all its lines.
			if ( state.last && !state.last_whole && state.capture && static_cast<std::size_t>( request.length ) > reach( *state.last ) )
			{
				if ( auto whole = readScreen( state, state.last_point, state.last_window, cfg, true, reading ) )
				{
					state.last = std::move( whole );
				}
				state.last_whole = true;
			}
			reading.captured = state.last;
			reading.whole    = state.last_whole;
			if ( reading.captured )
			{
				reachSentenceEnd( *reading.captured );
			}
		}
		else if ( request.text )
		{
			reading.captured = platform::CapturedText{ .text = std::move( *request.text ), .character = pointBox( request.point ) };
		}
		else if ( state.capture )
		{
			reading.captured = readScreen( state, request.point, request.window, cfg, request.sentence, reading );
			reading.whole    = request.sentence;
		}
		return reading;
	}

	std::optional<platform::CapturedText> Daemon::readScreen( CaptureState& state, platform::Point point, const platform::WindowInfo& window, const config::Config& cfg, bool sentence, Reading& reading )
	{
		std::optional<platform::CapturedText> captured;
		const auto                            started = std::chrono::steady_clock::now();
		{
			const BusyMark busy( capture_busy_since_ );
			captured = state.capture->capture( point, window, { .characters = static_cast<std::size_t>( cfg.scan.max_length ), .sentence = sentence } );
		}
		reading.took = std::chrono::duration_cast<std::chrono::microseconds>( std::chrono::steady_clock::now() - started );
		log::debug( "capture: {} characters in {} ms at {},{}{}", characters( captured ), reading.took.count() / 1000, point.x, point.y, sentence ? " (the whole sentence)" : "" );
		if ( captured && captured->origin != nullptr )
		{
			reading.source = captured->origin->name();
		}
		const auto enabled = lang::enabledLanguages( cfg.disabled_languages );
		if ( captured )
		{
			startAtWord( *captured, wordLanguage( *captured, lang::findLanguage( cfg.language ), enabled ) );
		}
		// Interface text in other languages would only bring up noise.
		if ( captured && cfg.scan.known_languages_only && !lang::startsInKnownScript( captured->text, enabled, captured->sentence ) )
		{
			reading.unread = std::move( captured->text );
			captured.reset();
		}
		return captured;
	}

	void Daemon::recordScreenLookup( const CaptureRequest& request, const lookup::LookupResult& result, std::string_view source, std::string_view text )
	{
		if ( text.empty() )
		{
			return;
		}
		++lookups_;
		lookup_nanoseconds_ += static_cast<std::uint64_t>( result.elapsed.count() );
		// The tally that outlives the daemon: what was read, in which language, through what. Only lookups the
		// user asked for by pointing at text, not the trials behind previews and health checks.
		if ( request.text )
		{
			return;
		}
		stats_.recordLookup(
				result.terms.empty() ? std::string_view() : result.terms.front().expression,
				result.language != nullptr ? result.language->code() : std::string_view(),
				source,
				utf8::length( text ),
				std::chrono::duration_cast<std::chrono::microseconds>( result.elapsed )
		);
		// Written now and then rather than after every word: a few dozen lookups cost one small file.
		if ( ++unsaved_stats_ >= 25 )
		{
			unsaved_stats_ = 0;
			stats_.save();
		}
	}

	void Daemon::diagnoseCapture( CaptureState& state, CaptureRequest& request, const config::Config& cfg )
	{
		refreshCapture( state, cfg );
		std::vector<health::Check> checks;
		if ( state.capture )
		{
			const BusyMark busy( capture_busy_since_ );
			state.capture->diagnose( checks );
		}
		request.diagnose->set_value( std::move( checks ) );
	}

	bool Daemon::overtaken( const CaptureRequest& request ) const
	{
		if ( !request.press || ( request.generation == generation_.load() && request.generation > cancelled_.load() && request.generation >= acted_.load() ) )
		{
			return false;
		}
		log::trace( "lookup: the press at {},{} was let go or followed by another, so it is not shown", request.point.x, request.point.y );
		return true;
	}

	void Daemon::captureLoop( const std::stop_token& stop )
	{
		thread::setName( "lg-capture" );
		CaptureState state;
		refreshCapture( state, *config() );
		lookup::Translator translator;
		std::uint64_t      posted_key        = 0;
		std::uint64_t      posted_generation = 0;

		CaptureReport reported;

		while ( !stop.stop_requested() )
		{
			auto request = state.upkeep ? capture_requests_.wait( stop, *state.upkeep ) : capture_requests_.wait( stop );
			if ( !request )
			{
				// Nothing asked for a while: the capture's upkeep.
				if ( state.capture && !stop.stop_requested() )
				{
					state.upkeep = state.capture->idle();
				}
				continue;
			}
			if ( request->refresh )
			{
				refreshCapture( state, *config() );
				continue;
			}
			if ( request->diagnose )
			{
				diagnoseCapture( state, *request, *config() );
				continue;
			}
			if ( request->generation != generation_.load() && !request->probe && !request->press )
			{
				log::trace( "capture: skipped the one asked for at {},{}: a newer press, or the trigger let go, came first", request->point.x, request->point.y );
				continue;
			}
			const auto cfg = config();
			refreshCapture( state, *cfg );

			auto [captured, source, unread, took, whole] = readRequest( state, *request, *cfg );

			if ( request->probe )
			{
				request->probe->set_value( inspect( state, *request, std::move( captured ), took ) );
				continue;
			}

			state.keep( *request, captured, whole );
			// Asked for before the sentence key or the wheel asked for something else, which is what is wanted now: its
			// popup would only flash by, and its sentence be translated for nobody. A key press is still looked up.
			if ( request->generation < acted_.load() && !request->press )
			{
				continue;
			}
			if ( !captured )
			{
				captured = platform::CapturedText{};
			}
			auto options = lookupOptions( *cfg );
			if ( request->length > 0 )
			{
				options.max_length = static_cast<std::size_t>( request->length );
				options.selection  = true;
			}
			const auto looked_up = textToLookUp( *captured, request->text && cfg->scan.known_languages_only, options );
			auto       result    = translator.lookup( dictionaries_.load(), looked_up, options );
			showWholeChoice( result, captured->text, request->length );
			// A selection no entry covers is shown as it is: with furigana over its kanji where the language has them.
			if ( result.selected > result.matched_length && cfg->popup.show_furigana )
			{
				auto words           = lookupOptions( *cfg );
				result.selected_ruby = translator.readings( dictionaries_.load(), utf8::prefix( result.text, result.selected ), std::move( words ) );
			}
			log::debug( "lookup: {} terms in {} us", result.terms.size(), std::chrono::duration_cast<std::chrono::microseconds>( result.elapsed ).count() );
			traceLookup( *request, *captured, result, source, unread, took );
			// Only real lookups count towards the statistics shown in the settings application.
			recordScreenLookup( *request, result, source, captured->text );
			if ( !request->text && request->length == 0 )
			{
				reportCapture( *request, captured->text, unread, source, std::chrono::duration_cast<std::chrono::milliseconds>( took ), result.terms.size() + result.kanji.size(), reported );
			}
			// A press that has had its lookup but is no longer wanted is not shown, translated or played.
			if ( overtaken( *request ) )
			{
				continue;
			}

			// A sentence asked for with the sentence key, or a selection no entry covers, is translated as well.
			Translating translating = translationFor( *request, *captured, result, *cfg );

			if ( result.empty() && !translating.shown )
			{
				nothingFound( request->generation, cfg->scan.hide_on_no_result );
				continue;
			}

			const bool  keeps     = request->sentence && translating.shown.has_value();
			const bool  chosen    = keeps || request->length > 0;
			const Marks marks     = cfg->scan.highlight || chosen ? marksFor( state, *request, *captured, result.matched_length, keeps ) : Marks{};
			const auto  highlight = cfg->scan.highlight ? marks.highlight : std::vector<platform::Rect>{};
			const auto  anchor    = spanning( highlight ).value_or( captured->character );
			// Moving within the same text finds the same thing again: the popup on screen, or the one on its way, stays.
			const std::string_view translated_from = translating.shown ? std::string_view( translating.shown->source ) : std::string_view();
			const std::uint64_t    key             = popupKey( !request->text.has_value(), *captured, result.matched_length, request->length, anchor, translated_from );
			latest_key_.store( key );
			if ( showing( key, posted_key, posted_generation ) )
			{
				continue;
			}
			posted_key                    = key;
			posted_generation             = request->generation;
			const auto    available       = reach( *captured );
			const auto    sentence_offset = captured->sentence.empty() ? 0 : captured->sentence_offset;
			std::string   sentence        = captured->sentence.empty() ? captured->text : std::move( captured->sentence );
			auto          shown           = std::make_shared<const Shown>( Shown{ .result = std::move( result ), .sentence = std::move( sentence ), .sentence_offset = sentence_offset, .available = available, .whole = whole, .translation = std::move( translating.shown ) } );
			RenderRequest render{ .generation = request->generation, .shown = std::move( shown ), .anchor = anchor, .highlight = highlight, .source = request->length > 0 ? state.last_window.id : request->window.id, .key = key, .chosen = chosen ? marks.chosen : std::nullopt, .keeps = keeps };
			// Posted under the lock translations are posted under, so a late one never takes the place of this newer popup.
			const std::scoped_lock lock( translating_mutex_ );
			translating_.reset();
			if ( translating.language != nullptr )
			{
				translating_          = render;
				translating_language_ = translating.language;
				translation_->request( ++translating_ticket_, *translating.language, std::move( translating.text ) );
			}
			// Remembered from before: shown at once, and counted as a translation seen.
			else if ( translating.from != nullptr && render.shown->translation && !render.shown->translation->text.empty() )
			{
				stats_.recordTranslation( translating.from->code(), utf8::length( render.shown->translation->source ), std::chrono::microseconds::zero() );
			}
			render_requests_.post( std::move( render ) );
		}
	}

	void Daemon::nothingFound( std::uint64_t generation, bool hide )
	{
		latest_key_.store( 0 );
		backend_->post( [this, generation, hide] {
			if ( generation != generation_.load() )
			{
				return;
			}
			// Nothing to translate there: the next press of the sentence key asks afresh.
			sentence_key_.on = false;
			// Nothing here: turns of the wheel waiting for a popup are not for the next one.
			pending_wheel_ = 0;
			awaiting_      = false;
			if ( hide )
			{
				dismiss();
			}
		} );
	}

	std::string Daemon::translationSource( const CaptureRequest& request, const platform::CapturedText& captured, const lookup::LookupResult& result, const config::Config& cfg )
	{
		if ( !cfg.translation.enabled )
		{
			return {};
		}
		if ( request.sentence && !request.text )
		{
			// The text chosen with the wheel, else the sentence around the pointer. Not when that is one word the
			// dictionary has: its entry says what it means, while a model makes up a sentence for a word on its own
			// (ひらがな came out as "It's a mess").
			if ( request.length > 0 )
			{
				return static_cast<std::size_t>( request.length ) <= result.matched_length ? std::string() : oneLine( utf8::prefix( captured.text, static_cast<std::size_t>( request.length ) ) );
			}
			if ( captured.sentence.empty() )
			{
				return bareLength( captured.text ) <= result.matched_length ? std::string() : oneLine( captured.text );
			}
			const auto [begin, end] = sentenceSpan( captured.sentence, captured.sentence_offset );
			const auto sentence     = std::string_view( captured.sentence ).substr( begin, end - begin );
			return begin == captured.sentence_offset && bareLength( sentence ) <= result.matched_length ? std::string() : oneLine( sentence );
		}
		if ( request.length > 0 )
		{
			return {};
		}
		if ( request.text && cfg.translation.selections )
		{
			// More than the longest entry found covers: more than a word.
			std::string selection = oneLine( captured.text );
			const auto  length    = utf8::length( selection );
			if ( length >= 2 && length > result.matched_length )
			{
				return selection;
			}
		}
		return {};
	}

	Daemon::Translating Daemon::translationFor( const CaptureRequest& request, const platform::CapturedText& captured, const lookup::LookupResult& result, const config::Config& cfg ) const
	{
		Translating out;
		std::string source_text = translationSource( request, captured, result, cfg );
		const auto* language    = source_text.empty() ? nullptr : lang::translationLanguage( source_text, lang::findLanguage( cfg.language ), lang::enabledLanguages( cfg.disabled_languages ) );
		// Told apart among all the languages that are on, so text in one whose translation is off is not taken for another.
		if ( language == nullptr || !cfg.translation.translates( language->code() ) )
		{
			return out;
		}
		out.from = language;
		render::Translation shown{ .source = source_text, .text = {}, .problem = translation_->problem( *language ).shown() };
		if ( shown.problem.empty() )
		{
			if ( auto known = translation_->cached( *language, source_text ) )
			{
				shown.text = std::move( *known );
			}
			else
			{
				out.language = language;
				out.text     = std::move( source_text );
			}
		}
		out.shown = std::move( shown );
		return out;
	}

	Daemon::Marks Daemon::marksFor( const CaptureState& state, const CaptureRequest& request, const platform::CapturedText& captured, std::size_t matched, bool translated )
	{
		Marks marks;
		if ( !state.capture || request.text )
		{
			return marks;
		}
		// A length chosen with the wheel is marked as chosen; otherwise the match.
		marks.highlight = state.capture->lineBounds( captured, request.length > 0 ? static_cast<std::size_t>( request.length ) : matched );
		marks.chosen    = request.length > 0 || translated ? spanning( marks.highlight ) : std::nullopt;
		// A whole sentence being translated: all of it chosen, and highlighted from its start line by line. A capture that
		// has one rectangle only for text on several lines would cover what lies between them: the word stays marked then.
		if ( translated && request.length == 0 && !captured.sentence.empty() && captured.sentence_offset <= captured.sentence.size() )
		{
			const auto [begin, end]      = sentenceSpan( captured.sentence, captured.sentence_offset );
			platform::CapturedText whole = captured;
			whole.rewound += utf8::length( std::string_view( captured.sentence ).substr( begin, captured.sentence_offset - begin ) );
			whole.text = captured.sentence.substr( begin, end - begin );
			auto lines = state.capture->lineBounds( whole, utf8::length( whole.text ) );
			if ( const auto all = spanning( lines ) )
			{
				marks.chosen   = all;
				const int word = marks.highlight.empty() ? captured.character.height : marks.highlight.front().height;
				if ( lines.size() > 1 || ( word > 0 && all->height <= ( word * 8 ) / 5 ) )
				{
					marks.highlight = std::move( lines );
				}
			}
		}
		if ( translated && !marks.chosen )
		{
			marks.chosen = captured.character;
		}
		return marks;
	}

	void Daemon::translationDone( std::uint64_t ticket, Result<std::string> translation, std::chrono::microseconds took )
	{
		const std::scoped_lock lock( translating_mutex_ );
		if ( ticket != translating_ticket_ || !translating_.has_value() )
		{
			return;
		}
		RenderRequest request = std::move( *translating_ );
		translating_.reset();
		if ( !request.shown || !current( request.generation, request.key ) )
		{
			return;
		}
		const std::optional<render::Translation>& waiting = request.shown->translation;
		if ( !waiting.has_value() )
		{
			return;
		}
		render::Translation finished = *waiting;
		if ( tracer_.on() )
		{
			tracer_.send( request.generation, { { .stage = Stage::Translate, .took = took } }, [&]( json::Writer& out ) { out.field( "translated", translation.has_value() && !translation->empty() ); } );
		}
		if ( !translation )
		{
			finished.problem = text::tr( "No translation: {}", translation.error().message );
		}
		else if ( translation->empty() )
		{
			finished.problem = text::tr( "There is nothing to translate." );
		}
		else
		{
			finished.text = std::move( *translation );
			stats_.recordTranslation( translating_language_ != nullptr ? translating_language_->code() : std::string_view(), utf8::length( finished.source ), took );
		}
		auto shown         = std::make_shared<Shown>( *request.shown );
		shown->translation = std::move( finished );
		request.shown      = std::move( shown );
		render_requests_.post( std::move( request ) );
	}

	void Daemon::updateLoop( const std::stop_token& stop )
	{
		// It starts programs; the daemon that made way for this one started a look for updates.
		if ( process::guarded() )
		{
			return;
		}
		thread::setName( "lg-update" );
		using namespace std::chrono_literals;
		// Not while everything starts; then at most every hour, when nobody has touched the keyboard or mouse for a few
		// minutes (a game is not interrupted), or after a day of waiting for such a moment anyway.
		constexpr auto first    = 10min;
		constexpr auto interval = 1h;
		constexpr auto idle     = 3min;
		constexpr auto patience = 24h;
		constexpr auto look     = 1min;

		std::mutex                  mutex;
		std::condition_variable_any sleeping;
		const auto                  sleep = [&]( std::chrono::steady_clock::duration duration ) {
			std::unique_lock lock( mutex );
			return !sleeping.wait_for( lock, stop, duration, [] { return false; } ) && !stop.stop_requested();
		};
		// By the clock on the wall: the steady one stands still while the computer sleeps.
		auto last = std::chrono::system_clock::now() - interval + first;
#ifndef _WIN32
		std::optional<std::filesystem::file_time_type> replaced;
#endif
		while ( sleep( look ) )
		{
#ifndef _WIN32
			// This copy replaced by a newer one (an update, a package installed over it, a download put in place of the
			// AppImage, a new Lexiglance.app dragged over it, a rebuild): its daemon takes over. Otherwise this one would run the old version until the next
			// login, and find the version already installed as an update.
			if ( process::replacementReady( replaced ) )
			{
				const auto program  = process::programFile();
				const bool appimage = program != process::executable();
				log::info( "update: {} was replaced; its daemon takes over", program.string() );
				if ( !process::startDetached( program, appimage ? std::vector<std::string>{ "--daemon", "--replace" } : std::vector<std::string>{ "--replace" } ) )
				{
					log::warn( "update: cannot start {}", program.string() );
				}
				return;
			}
#endif
			const auto now = std::chrono::system_clock::now();
			// A clock that was set back must not put the next look off.
			last = std::min( last, now );
			if ( now - last < interval )
			{
				continue;
			}
			const auto input = backend_ ? backend_->lastInput() : std::chrono::steady_clock::time_point{};
			if ( std::chrono::steady_clock::now() - input < idle && now - last < interval + patience )
			{
				continue;
			}
			last               = now;
			const auto program = process::sibling( "lexiglance" );
			if ( program.empty() )
			{
				log::debug( "update: no settings application beside the daemon to look for updates with" );
				continue;
			}
			const std::array<std::string, 1> arguments{ "--background-update" };
			log::info( "update: looking for a newer version ({})", program.string() );
#ifdef _WIN32
			const bool elevated = elevated_;
#else
			const bool elevated = false;
#endif
			if ( !startUpdateCheck( program, arguments, elevated ) )
			{
				log::warn( "update: cannot start {}", program.string() );
			}
		}
	}

	void Daemon::watchConfig( const std::stop_token& stop )
	{
		thread::setName( "lg-config" );
		std::mutex                  mutex;
		std::condition_variable_any sleeping;
		std::unique_lock            lock( mutex );
		while ( !sleeping.wait_for( lock, stop, std::chrono::seconds( 2 ), [] { return false; } ) && !stop.stop_requested() )
		{
			// Checked, read and applied in one go: no save of the daemon's own comes in between, nor is taken for someone else's.
			const std::scoped_lock applying( apply_mutex_ );
			if ( !config_watch_.changed() )
			{
				continue;
			}
			// Read here rather than with Config::load, which takes a file it cannot open for the defaults.
			std::ifstream     in( config_path_, std::ios::binary );
			const std::string text( ( std::istreambuf_iterator<char>( in ) ), std::istreambuf_iterator<char>() );
			auto              loaded = in ? config::Config::parse( text ) : fail( "cannot open it" );
			if ( !loaded )
			{
				// Kept aside, as at start-up: the next save writes the settings in use over the edit.
				auto broken = config_path_;
				broken += ".broken";
				std::error_code copied;
				std::filesystem::copy_file( config_path_, broken, std::filesystem::copy_options::overwrite_existing, copied );
				log::warn( "settings: {} was changed but cannot be read ({}), so the settings in use stay; {}", config_path_.string(), loaded.error().message, copied ? std::format( "it cannot be copied aside ({})", copied.message() ) : std::format( "the edit is kept as {} until the next one", broken.string() ) );
				continue;
			}
			log::info( "settings: {} was changed outside Lexiglance; applying it", config_path_.string() );
			if ( auto applied = applyConfig( std::move( *loaded ), false ); !applied )
			{
				log::warn( "settings: {}", applied.error().message );
			}
		}
	}

	void Daemon::renderLoop( const std::stop_token& stop )
	{
		thread::setName( "lg-render" );
		render::PopupRenderer renderer;
		auto                  style = styleFor( *config() );
		renderer.setStyle( style );
		renderer.warmUp();

		// A first image holds what fits on screen, which is quick while the pointer moves; the whole popup follows once no
		// newer request came for a moment (the pointer rests).
		std::optional<RenderRequest> rest;
		while ( !stop.stop_requested() )
		{
			auto       request  = rest ? render_requests_.wait( stop, std::chrono::milliseconds( 250 ) ) : render_requests_.wait( stop );
			const bool complete = !request.has_value();
			if ( complete )
			{
				request = std::exchange( rest, std::nullopt );
			}
			rest.reset();
			if ( !request || !current( request->generation, request->key ) )
			{
				continue;
			}
			const auto cfg    = config();
			auto       wanted = styleFor( *cfg );
			if ( wanted != style )
			{
				style = std::move( wanted );
				renderer.setStyle( style );
			}

			const int                                 visible = complete ? 0 : style.px( style.max_height ) + style.px( 60 );
			const auto                                started = std::chrono::steady_clock::now();
			std::shared_ptr<const render::PopupImage> image;
			{
				const BusyMark busy( render_busy_since_ );
				image = renderer.render( request->shown->result, request->notes, visible, request->shown->translation ? &*request->shown->translation : nullptr );
			}
			log::debug( "render: {} terms in {} ms{}", request->shown->result.terms.size(), std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - started ).count(), complete ? " (the rest)" : "" );
			// Traced from here to the popup on screen as its showing, the wait for the desktop's thread included.
			const auto posted = tracer_.on() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
			if ( posted != std::chrono::steady_clock::time_point{} )
			{
				tracer_.send( request->generation, { { .stage = Stage::Render, .took = posted - started } }, [&]( json::Writer& out ) { out.field( "terms", request->shown->result.terms.size() ).field( "rest", complete ); } );
			}
			if ( !image )
			{
				continue;
			}
			const bool whole = complete || image->complete() || image->height() < visible;
			if ( !whole )
			{
				rest = *request;
			}
			auto shown = request->shown;

			// The colour as the shape can use it: a highlighter left fully opaque would cover the word it marks.
			const auto color = render::highlightTint(
					render::Color::parse( cfg->popup.highlight_color ).value_or( render::Color{ .r = 0.35, .g = 0.63, .b = 1.0, .a = 0.35 } ),
					platform::lookFor( cfg->popup ).shape
			);
			backend_->post( [this, generation = request->generation, image = std::move( image ), shown = std::move( shown ), notes = request->notes, style, anchor = request->anchor, highlight = request->highlight, source = request->source, key = request->key, chosen = request->chosen, keeps = request->keeps, color, autoplay = cfg->audio.autoplay, whole, posted] {
				// A translation asked for before the latest press of the sentence key or turn of the wheel, which the screen
				// lags behind: shown, it would make the next press turn it off rather than on.
				if ( !current( generation, key ) || ( keeps && generation < acted_.load() ) )
				{
					return;
				}
				if ( !highlight.empty() )
				{
					backend_->showHighlight( highlight, color );
				}
				else
				{
					backend_->hideHighlight();
				}
				const bool first = shown_key_.load() != key;
				awaiting_        = false;
				backend_->showPopup( { .image = image, .style = style, .anchor = anchor, .source = source } );
				if ( posted != std::chrono::steady_clock::time_point{} )
				{
					tracer_.send( generation, { { .stage = Stage::Show, .took = std::chrono::steady_clock::now() - posted } }, [&]( json::Writer& out ) { out.field( "x", anchor.x ).field( "y", anchor.y ); } );
				}
				current_ = { .generation = generation, .shown = shown, .anchor = anchor, .highlight = highlight, .notes = notes, .source = source, .key = key, .chosen = chosen, .keeps = keeps };
				last_popup_.store( shown );
				shown_key_.store( key );
				// Turns of the wheel that came before the popup did.
				if ( pending_wheel_ != 0 )
				{
					onAdjustLength( std::exchange( pending_wheel_, 0 ) );
				}
				// A popup of its own, not the fuller image of the one already up.
				if ( first )
				{
					stats_.recordPopup();
				}
				// Autoplay once per word, not on every rescan while the pointer moves over it.
				if ( autoplay && style.audio_button && !shown->result.terms.empty() )
				{
					std::string word = std::format( "{}\t{}", shown->result.terms.front().expression, shown->result.terms.front().reading );
					if ( word != autoplayed_ )
					{
						autoplayed_ = std::move( word );
						playAudio( shown, 0, false );
					}
				}
				// Mark entries Anki already has; only the final image of a popup asks.
				if ( whole && style.anki_button && notes.empty() )
				{
					checkNotes( current_ );
				}
			} );
		}
	}

	void Daemon::reportCapture( const CaptureRequest& request, std::string_view text, std::string_view unread, std::string_view source, std::chrono::milliseconds took, std::size_t entries, CaptureReport& reported )
	{
		if ( backend_->withheld( request.window ) )
		{
			return;
		}
		const text::Both summary = !text.empty()   ? text::both( "«{}» read through {} in {} ms, entries: {}", excerpt( text ), source, took.count(), entries )
		                         : !unread.empty() ? text::both( "«{}» read through {} in {} ms, but it is in none of the supported languages", excerpt( unread ), source, took.count() )
		                                           : text::both( "nothing readable there ({} ms)", took.count() );
		const text::Both where   = request.window.wm_class.empty() ? text::both( "at {},{}", request.point.x, request.point.y )
		                                                           : text::both( "at {},{} in {}", request.point.x, request.point.y, request.window.wm_class );

		const auto now = std::chrono::steady_clock::now();
		{
			const std::scoped_lock lock( problems_mutex_ );
			last_capture_      = text::both( "{} ({})", summary, where );
			last_capture_time_ = now;
		}
		// Shown live in the settings application; a few a second are plenty.
		if ( now - reported.at < std::chrono::milliseconds( 150 ) && summary.english == reported.summary )
		{
			return;
		}
		reported = { .at = now, .summary = summary.english };
		// The same line the settings application shows, so a log says what was looked up where and what came of it.
		// Throttled with the report, so moving the pointer along a line does not fill the file.
		log::info( "lookup: {} {}", summary, where );
		json::Writer out;
		out.beginObject().field( "summary", summary ).field( "where", where ).field( "window", request.window.wm_class ).field( "found", !text.empty() ).field( "entries", entries ).endObject();
		ipc_.broadcast( "capture.result", out.str() );
	}

	// ---------------------------------------------------------------------------------------------------------------------
	// Imports
	// ---------------------------------------------------------------------------------------------------------------------

	void Daemon::importLoop( const std::stop_token& stop )
	{
		thread::setName( "lg-imports" );
		while ( true )
		{
			ImportJob job;
			{
				std::unique_lock lock( import_mutex_ );
				if ( !import_ready_.wait( lock, stop, [this] { return !imports_.empty(); } ) )
				{
					return;
				}
				job = std::move( imports_.front() );
				imports_.pop_front();
			}
			runImport( job, stop );
		}
	}

	void Daemon::runImport( const ImportJob& job, const std::stop_token& stop )
	{
		const auto started = [&] {
			json::Writer out;
			out.beginObject().field( "job", job.id ).field( "path", job.path.string() ).endObject();
			return out.take();
		}();
		ipc_.broadcast( "import.started", started );

		// The loop's stop token, not import_thread_'s: run() may still be assigning that when the first job starts.
		dict::ImportOptions options;
		options.background  = true;
		options.stop        = stop;
		auto last_report    = std::chrono::steady_clock::time_point{};
		options.on_progress = [&]( const dict::ImportProgress& progress ) {
			const auto now = std::chrono::steady_clock::now();
			if ( now - last_report < std::chrono::milliseconds( 100 ) && progress.done != progress.total )
			{
				return;
			}
			last_report = now;
			json::Writer out;
			out.beginObject().field( "job", job.id ).field( "stage", progress.stage ).field( "done", progress.done ).field( "total", progress.total ).endObject();
			ipc_.broadcast( "import.progress", out.str() );
		};

		const auto summary = [&]() -> Result<dict::ImportSummary> {
			// A bad archive (one that runs the parser out of memory) fails its import, not the daemon.
			try
			{
				return store_.install( job.path, options, job.replace, job.replaces );
			}
			catch ( const std::exception& e )
			{
				return fail( "{}", e.what() );
			}
		}();
		// Any program of the user can ask for an import: only what was downloaded for one goes.
		if ( job.delete_source && paths::isDownload( job.path ) )
		{
			std::error_code ec;
			std::filesystem::remove( job.path, ec );
		}

		// An older revision the import replaced goes from the settings too.
		std::string  replaced;
		json::Writer out;
		out.beginObject().field( "job", job.id ).field( "ok", summary.has_value() );
		if ( summary )
		{
			log::info( "imported {} ({} terms, {} meta, {} kanji) in {:.2f}s", summary->title, summary->terms, summary->meta, summary->kanji, summary->seconds );
			if ( !job.replaces.empty() && job.replaces != summary->title && store_.remove( job.replaces ) )
			{
				replaced = job.replaces;
			}
			out.field( "title", summary->title )
					.field( "terms", summary->terms )
					.field( "meta", summary->meta )
					.field( "kanji", summary->kanji )
					.field( "seconds", summary->seconds );
		}
		else
		{
			log::warn( "import of {} failed: {}", job.path.string(), summary.error().message );
			out.field( "error", summary.error().message );
		}
		out.endObject();

		reloadDictionaries( true, replaced );
		ipc_.broadcast( "import.finished", out.str() );
		ipc_.broadcast( "dictionaries.changed", "{}" );
	}

	// ---------------------------------------------------------------------------------------------------------------------
	// IPC
	// ---------------------------------------------------------------------------------------------------------------------

	std::string Daemon::statusJson() const
	{
		const auto   cfg     = config();
		const auto   lookups = lookups_.load();
		json::Writer out;
		out.beginObject();
		out.field( "version", version );
		out.field( "protocol", protocol_version );
		out.field( "pid", static_cast<std::int64_t>( ::getpid() ) );
		// Which copy of Lexiglance this is (the AppImage it came from, else this executable), for the settings application
		// of the installed copy to replace another copy's daemon with its own.
#ifdef _WIN32
		out.field( "program", program_.empty() ? process::executable().string() : program_ );
#else
		const char* appimage = std::getenv( "APPIMAGE" );
		out.field( "program", appimage != nullptr && *appimage != '\0' ? std::string( appimage ) : process::executable().string() );
#endif
		out.field( "uptime", std::chrono::duration_cast<std::chrono::seconds>( std::chrono::steady_clock::now() - started_ ).count() );
		out.field( "backend", backend_ ? backend_->name() : std::string_view( "none" ) );
#ifdef _WIN32
		// Run as administrator (Overview -> Startup): whether this daemon has those rights, and whether it is set up.
		out.field( "administrator", elevated_ );
		out.field( "run_as_administrator", run_as_administrator_ );
#endif
		{
			const std::scoped_lock lock( capture_status_mutex_ );
			out.field( "capture", capture_status_ );
			writeSimulated( out, capture_problem_ );
		}
		out.field( "paused", cfg->paused );
		out.field( "scale", backend_ ? backend_->scaleFactor() : 1.0 );
		out.field( "dark_theme", backend_ && backend_->prefersDarkTheme() );
		out.field( "transparency", backend_ && backend_->supportsTransparency() );
		out.field( "dictionaries", dictionaries_.load()->all().size() );
		out.key( "languages" ).beginArray();
		for ( const lang::Language* language : languagesInUse( *config() ) )
		{
			out.value( language->code() );
		}
		out.endArray();
		out.field( "lookups", lookups );
		out.field( "average_lookup_us", lookups > 0 ? static_cast<double>( lookup_nanoseconds_.load() ) / static_cast<double>( lookups ) / 1000.0 : 0.0 );
		out.field( "config_path", config_path_.string() );
		out.field( "dictionaries_dir", store_.directory().string() );
		out.endObject();
		return out.take();
	}

	void Daemon::registerActionHandlers()
	{
		ipc_.onSlow( "audio.play", [this]( const json::Value& params ) -> Result<std::string> {
			auto done = audio_actions_->submit( [this, expression = std::string( params["expression"].asString() ), reading = std::string( params["reading"].asString() ), cfg = config()] {
				return audio_.play( expression, reading, &lang::languageOf( expression, lang::findLanguage( cfg->language ), lang::enabledLanguages( cfg->disabled_languages ) ), cfg->audio );
			} );
			if ( done.wait_for( std::chrono::seconds( 20 ) ) != std::future_status::ready )
			{
				return fail( "Playing the pronunciation took too long." );
			}
			if ( auto played = done.get(); !played )
			{
				return std::unexpected( played.error() );
			}
			return "{}";
		} );

		ipc_.onSlow( "anki.add", [this]( const json::Value& params ) -> Result<std::string> {
			const auto text  = params["text"].asString();
			const auto entry = static_cast<std::size_t>( std::max<std::int64_t>( 0, params["entry"].asInt( 0 ) ) );
			auto       shown = std::make_shared<Shown>();
			// Not ipc_translator_: this runs on a worker, beside the IPC thread.
			lookup::Translator translator;
			auto               options = lookupOptions( *config() );
			options.max_length         = static_cast<std::size_t>( std::max<std::int64_t>( 1, params["max_length"].asInt( static_cast<std::int64_t>( options.max_length ) ) ) );
			shown->result              = translator.lookup( dictionaries_.load(), text, options );
			shown->sentence            = std::string( params["sentence"].asString( text ) );
			if ( entry >= shown->result.terms.size() )
			{
				return fail( "no such entry" );
			}
			auto done = actions_->submit( [this, shown, entry, cfg = config()]() -> Result<std::int64_t> {
				const auto& term = shown->result.terms[entry];
				NoteContext context{ .sentence = shown->sentence, .sentence_offset = shown->sentence.find( textOf( shown->result ) ) };
				const bool  wants_audio = cfg->audio.enabled && std::ranges::any_of( cfg->anki.fields, []( const config::AnkiField& field ) { return field.value.contains( "{audio}" ); } );
				if ( wants_audio )
				{
					if ( auto clip = audio_.find( term.expression, term.reading, shown->result.language, cfg->audio ) )
					{
						context.audio = *clip;
					}
				}
				return addNote( cfg->anki, shown->result, term, context );
			} );
			if ( done.wait_for( std::chrono::seconds( 30 ) ) != std::future_status::ready )
			{
				return fail( "Anki timed out" );
			}
			auto added = done.get();
			if ( !added )
			{
				return std::unexpected( added.error() );
			}
			return std::format( "{{\"note\":{}}}", *added );
		} );
	}

	void Daemon::registerHandlers()
	{
		registerActionHandlers();
		ipc_.on( "status", [this]( const json::Value& ) -> Result<std::string> { return statusJson(); } );

		ipc_.on( "config.get", [this]( const json::Value& ) -> Result<std::string> { return "{\"config\":" + config()->toJson( false ) + "}"; } );

		ipc_.on( "config.set", [this]( const json::Value& params ) -> Result<std::string> {
			auto parsed = config::Config::fromJson( params["config"] );
			if ( !parsed )
			{
				return std::unexpected( parsed.error() );
			}
			if ( auto applied = applyConfig( std::move( *parsed ), true ); !applied )
			{
				return std::unexpected( applied.error() );
			}
			return "{}";
		} );

		ipc_.on( "scan.pause", [this]( const json::Value& params ) -> Result<std::string> {
			auto cfg   = *config();
			cfg.paused = params["paused"].isBool() ? params["paused"].asBool() : !cfg.paused;
			if ( auto applied = applyConfig( std::move( cfg ), true ); !applied )
			{
				return std::unexpected( applied.error() );
			}
			ipc_.broadcast( "status.changed", statusJson() );
			return std::format( "{{\"paused\":{}}}", config()->paused );
		} );

		ipc_.on( "dictionaries.list", [this]( const json::Value& ) -> Result<std::string> {
			const auto   cfg       = config();
			const auto   installed = installed_.load();
			json::Writer out;
			out.beginObject().key( "dictionaries" ).beginArray();
			for ( const auto& preference : cfg->dictionaries )
			{
				const auto it = std::ranges::find_if( *installed, [&]( const auto& d ) { return d->info().title == preference.title; } );
				if ( it != installed->end() )
				{
					ipc::writeDictionary( out, **it, preference.enabled );
				}
			}
			out.endArray().endObject();
			return out.take();
		} );

		ipc_.on( "dictionaries.import", [this]( const json::Value& params ) -> Result<std::string> {
			const auto path = std::string( params["path"].asString() );
			if ( path.empty() )
			{
				return fail( "missing \"path\"" );
			}
			const auto id = next_job_++;
			{
				const std::scoped_lock lock( import_mutex_ );
				imports_.push_back(
						{
								.id            = id,
								.path          = path,
								.replace       = params["replace"].asBool(),
								.delete_source = params["delete_source"].asBool(),
								.replaces      = std::string( params["replaces"].asString() ),
						}
				);
			}
			import_ready_.notify_one();
			return std::format( "{{\"job\":{}}}", id );
		} );

		ipc_.on( "dictionaries.remove", [this]( const json::Value& params ) -> Result<std::string> {
			if ( auto removed = store_.remove( params["title"].asString() ); !removed )
			{
				return std::unexpected( removed.error() );
			}
			reloadDictionaries( true, params["title"].asString() );
			ipc_.broadcast( "dictionaries.changed", "{}" );
			return "{}";
		} );

		// The priority list in its smart order: word dictionaries (Jitendex, JMdict first), names, grammar, specialised,
		// monolingual, kanji, frequency and pitch lists. Whether each is enabled stays as it was.
		// `dry_run` only tells the order.
		ipc_.on( "dictionaries.sort", [this]( const json::Value& params ) -> Result<std::string> {
			auto       cfg       = *config();
			const auto installed = installed_.load();
			// Those installed here; another computer's (sharing the settings file) stay after them as they are.
			std::vector<config::DictionaryPreference> here;
			std::vector<config::DictionaryPreference> elsewhere;
			for ( const auto& preference : cfg.dictionaries )
			{
				( std::ranges::any_of( *installed, [&]( const auto& d ) { return d->info().title == preference.title; } ) ? here : elsewhere ).push_back( preference );
			}
			const auto                                profiles = profilesOf( here, *installed );
			std::vector<config::DictionaryPreference> sorted;
			sorted.reserve( cfg.dictionaries.size() );
			json::Writer out;
			out.beginObject().key( "order" ).beginArray();
			for ( const std::size_t index : dict::smartOrder( profiles ) )
			{
				sorted.push_back( here[index] );
				out.beginObject().field( "title", here[index].title ).field( "kind", dict::kindName( dict::classify( profiles[index] ) ) ).endObject();
			}
			out.endArray().endObject();
			if ( params["dry_run"].asBool() )
			{
				return out.take();
			}
			sorted.insert( sorted.end(), elsewhere.begin(), elsewhere.end() );
			cfg.dictionaries = std::move( sorted );
			if ( auto applied = applyConfig( std::move( cfg ), true ); !applied )
			{
				return std::unexpected( applied.error() );
			}
			ipc_.broadcast( "dictionaries.changed", "{}" );
			return out.take();
		} );

		ipc_.on( "dictionaries.reload", [this]( const json::Value& ) -> Result<std::string> {
			reloadDictionaries();
			ipc_.broadcast( "dictionaries.changed", "{}" );
			return "{}";
		} );

		// A language was installed, changed or removed. Its models may have changed while its file did not, so everything
		// made for a language is made again.
		ipc_.on( "languages.reload", [this]( const json::Value& ) -> Result<std::string> {
			lang::reload();
			++capture_resets_;
			translation_->reload();
			reloadDictionaries();
			ipc_.broadcast( "languages.changed", "{}" );
			ipc_.broadcast( "dictionaries.changed", "{}" );
			json::Writer out;
			out.beginObject().key( "languages" ).beginArray();
			for ( const lang::Language* language : lang::languages() )
			{
				out.beginObject().field( "code", language->code() ).field( "name", language->name() ).endObject();
			}
			out.endArray().key( "problems" ).beginArray();
			for ( const lang::OwnLanguage& own : lang::ownLanguages() )
			{
				if ( !own.problem.empty() )
				{
					out.beginObject().field( "file", own.file.string() ).field( "problem", own.problem ).endObject();
				}
			}
			out.endArray().endObject();
			return out.take();
		} );

		registerLookupHandlers();
		registerTranslationHandlers();
		registerDeveloperHandlers();
	}

	void Daemon::registerTranslationHandlers()
	{
		ipc_.onSlow( "translate", [this]( const json::Value& params ) -> Result<std::string> {
			const std::string     text( params["text"].asString() );
			const auto            cfg      = config();
			const auto            code     = params["language"].asString();
			const lang::Language* language = code.empty() ? lang::translationLanguage( text, lang::findLanguage( cfg->language ), lang::enabledLanguages( cfg->disabled_languages ) ) : lang::findLanguage( code );
			if ( language == nullptr )
			{
				return code.empty() ? fail( "the text is in none of the languages that can be translated" ) : fail( "unknown language {}", code );
			}
			if ( code.empty() && !cfg->translation.translates( language->code() ) )
			{
				return fail( "translating {} is turned off (Translation page)", language->name() );
			}
			if ( auto problem = translation_->problem( *language ); !problem.empty() )
			{
				return fail( "{}", problem );
			}
			auto translated = translation_->translateNow( *language, text, std::chrono::seconds( 60 ) );
			if ( !translated )
			{
				return std::unexpected( translated.error() );
			}
			json::Writer out;
			out.beginObject().field( "language", language->code() ).field( "translation", *translated ).endObject();
			return out.take();
		} );

		// What the server in the settings, or the one given (as typed, before it is saved), offers to translate with.
		ipc_.onSlow( "translation.server_models", [this]( const json::Value& params ) -> Result<std::string> {
			config::TranslationServer server = config()->translation.server;
			if ( params["url"].isString() )
			{
				server = { .url = std::string( params["url"].asString() ), .model = {}, .key = std::string( params["key"].asString() ) };
			}
			const auto names = serverModels( server );
			if ( !names )
			{
				return std::unexpected( names.error() );
			}
			json::Writer out;
			out.beginObject().key( "models" ).beginArray();
			for ( const std::string& name : *names )
			{
				out.value( name );
			}
			out.endArray().endObject();
			return out.take();
		} );

		// Models downloaded or removed: loaded afresh when next needed.
		ipc_.on( "translation.reload", [this]( const json::Value& ) -> Result<std::string> {
			translation_->reload();
			return std::string( "{}" );
		} );
	}

	void Daemon::registerLookupHandlers()
	{
		ipc_.on( "lookup", [this]( const json::Value& params ) -> Result<std::string> {
			const auto format   = params["markup"].asString( "html" );
			const auto markup   = markupFor( format );
			auto       options  = lookupOptions( *config() );
			options.max_length  = static_cast<std::size_t>( std::max<std::int64_t>( 1, params["max_length"].asInt( static_cast<std::int64_t>( options.max_length ) ) ) );
			const auto   result = ipc_translator_.lookup( dictionaries_.load(), params["text"].asString(), options );
			json::Writer out;
			ipc::writeLookup( out, result, markup );
			return out.take();
		} );

		ipc_.on( "popup.show", [this]( const json::Value& params ) -> Result<std::string> {
			if ( !backend_ )
			{
				return fail( "no desktop integration available" );
			}
			// Without a text, a word the dictionaries have.
			const std::string_view text   = params["text"].asString();
			auto                   result = text.empty() ? sampleLookup( dictionaries_.load(), *config() ) : ipc_translator_.lookup( dictionaries_.load(), text, lookupOptions( *config() ) );
			if ( result.empty() )
			{
				return fail( "no results" );
			}
			// Shared with the task: it may run after this handler has given up waiting.
			auto where  = std::make_shared<std::promise<platform::Point>>();
			auto future = where->get_future();
			backend_->post( [this, where] { where->set_value( backend_->pointer() ); } );
			if ( future.wait_for( std::chrono::seconds( 2 ) ) != std::future_status::ready )
			{
				return fail( "desktop is not responding" );
			}
			std::string sentence = text.empty() ? result.text : std::string( text );
			auto        shown    = std::make_shared<const Shown>( Shown{ .result = std::move( result ), .sentence = std::move( sentence ) } );
			render_requests_.post( { .generation = ++generation_, .shown = std::move( shown ), .anchor = pointBox( future.get() ) } );
			return "{}";
		} );

		ipc_.on( "popup.hide", [this]( const json::Value& ) -> Result<std::string> {
			if ( backend_ )
			{
				++generation_;
				backend_->post( [this] { dismiss(); } );
			}
			return "{}";
		} );

		ipc_.on( "popup.preview", [this]( const json::Value& params ) -> Result<std::string> {
			config::Config cfg = *config();
			if ( params["config"].isObject() )
			{
				auto parsed = config::Config::fromJson( params["config"] );
				if ( !parsed )
				{
					return std::unexpected( parsed.error() );
				}
				cfg = std::move( *parsed );
			}
			// Without a text (or with one no dictionary has) the preview shows a word the dictionaries have; with `last`, what
			// the latest popup showed.
			const auto set    = dictionaries_.load();
			const auto last   = params["last"].asBool() ? last_popup_.load() : nullptr;
			auto       result = last ? last->result : ipc_translator_.lookup( set, params["text"].asString(), lookupOptions( cfg ) );
			if ( params["last"].asBool() && !last )
			{
				return fail( "no popup was shown yet" );
			}
			if ( result.empty() )
			{
				result = sampleLookup( set, cfg );
			}
			if ( result.empty() )
			{
				return fail( "No dictionary has a word to show here. Install or enable one on the Dictionaries page." );
			}

			if ( !preview_renderer_ )
			{
				preview_renderer_ = std::make_unique<render::PopupRenderer>();
			}
			auto style    = styleFor( cfg );
			style.rounded = true;
			preview_renderer_->setStyle( style );
			const auto image = preview_renderer_->render( result );
			if ( !image )
			{
				return fail( "nothing to render" );
			}

			const auto size    = render::popupSize( *image, style );
			auto*      surface = cairo_image_surface_create( CAIRO_FORMAT_ARGB32, size.width, size.height );
			cairo_t*   cr      = cairo_create( surface );
			render::composePopup( cr, *image, 0, size, style );
			cairo_destroy( cr );
			std::string png;
			cairo_surface_write_to_png_stream( surface, &appendPng, &png );
			cairo_surface_destroy( surface );

			json::Writer out;
			out.beginObject().field( "width", size.width ).field( "height", size.height ).field( "scale", style.scale ).field( "png", base64( png ) ).endObject();
			return out.take();
		} );

		ipc_.on( "highlight.preview", [this]( const json::Value& params ) -> Result<std::string> {
			config::Config cfg = *config();
			if ( params["config"].isObject() )
			{
				auto parsed = config::Config::fromJson( params["config"] );
				if ( !parsed )
				{
					return std::unexpected( parsed.error() );
				}
				cfg = std::move( *parsed );
			}
			const auto scale  = styleFor( cfg ).scale;
			const auto colour = render::Color::parse( cfg.popup.highlight_color ).value_or( render::Color{ .r = 0.35, .g = 0.63, .b = 1.0, .a = 0.35 } );
			// As wide as the popup, so the settings show the two previews one above the other, lined up.
			const int    width   = static_cast<int>( std::lround( cfg.popup.width * scale ) );
			auto*        surface = render::highlightPreview( platform::lookFor( cfg.popup ), colour, cfg.popup.highlight_auto, scale, width );
			json::Writer out;
			out.beginObject()
					.field( "width", cairo_image_surface_get_width( surface ) )
					.field( "height", cairo_image_surface_get_height( surface ) )
					.field( "scale", scale )
					.field( "png", pngBase64( surface ) )
					.endObject();
			cairo_surface_destroy( surface );
			return out.take();
		} );

		ipc_.on( "keys.record", [this]( const json::Value& ) -> Result<std::string> {
			if ( !backend_ )
			{
				return fail( "no desktop integration available" );
			}
			backend_->post( [this] {
				backend_->recordChord( [this]( const std::vector<std::string>& keys ) {
					json::Writer out;
					out.beginObject().key( "keys" ).beginArray();
					for ( const auto& key : keys )
					{
						out.value( key );
					}
					out.endArray().endObject();
					ipc_.broadcast( "keys.recorded", out.str() );
				} );
			} );
			return "{}";
		} );

		ipc_.on( "keys.cancel", [this]( const json::Value& ) -> Result<std::string> {
			if ( backend_ )
			{
				backend_->post( [this] { backend_->cancelRecording(); } );
			}
			return "{}";
		} );

		// One check at a time: two would take the capture thread's diagnosis from each other.
		ipc_.onSlow( "health", [this]( const json::Value& params ) -> Result<std::string> {
			const std::scoped_lock lock( health_mutex_ );
			return healthJson( params["interactive"].asBool() );
		} );

		// The tally behind the Statistics page. Written to disk when asked for, so the figures a second daemon would
		// read are never behind what this one shows.
		ipc_.on( "stats", [this]( const json::Value& ) -> Result<std::string> {
			stats_.save();
			return stats_.json();
		} );

		// Asked for after every lookup (the tray's menu, the Search page), so unlike "stats" it writes nothing.
		ipc_.on( "stats.recent", [this]( const json::Value& ) -> Result<std::string> { return stats_.recentJson(); } );

		ipc_.on( "stats.reset", [this]( const json::Value& ) -> Result<std::string> {
			stats_.reset();
			return "{}";
		} );

		ipc_.on( "capture.reset", [this]( const json::Value& ) -> Result<std::string> {
			++capture_resets_;
			capture_requests_.post( { .refresh = true } );
			return "{}";
		} );

		ipc_.on( "shutdown", [this]( const json::Value& ) -> Result<std::string> {
			requestQuit();
			return "{}";
		} );
	}

} // namespace lexiglance::daemon
