#include "Translation.h"

#include "Anki.h"

#include <lexiglance/core/Log.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Thread.h>
#include <lexiglance/core/Utf8.h>
#include <lexiglance/ocr/Onnx.h>
#include <lexiglance/translate/Model.h>

#include <algorithm>
#include <format>
#include <future>

#ifdef __GLIBC__
	#include <malloc.h>
#endif

namespace lexiglance::daemon
{

	namespace
	{

		// Models unused this long are let go.
		constexpr auto idle_unload = std::chrono::minutes( 10 );
		// Held at once: the language being read and the one beside it. Each is several hundred megabytes (up to a
		// gigabyte in full precision), so a third one makes the least recently used go.
		constexpr std::size_t most_models = 2;
		// Translations kept: this many at most, each for this long, and longer the more often it is asked for again (a
		// sentence read over and over is translated once), but never beyond the longest.
		constexpr std::size_t cache_size    = 256;
		constexpr auto        cache_time    = std::chrono::minutes( 10 );
		constexpr auto        cache_longest = std::chrono::hours( 2 );

		std::chrono::steady_clock::duration keptFor( std::uint32_t uses )
		{
			return std::min<std::chrono::steady_clock::duration>( cache_longest, cache_time * uses );
		}

		std::string cacheKey( const lang::Language& language, std::string_view text )
		{
			return std::format( "{}\n{}", language.code(), text );
		}

		// The model's, or while it is not downloaded that of the model it replaces.
		std::filesystem::path modelDirectory( const lang::Language& language )
		{
			return paths::translationDir() / translate::inUse( language, paths::translationDir() ).directory();
		}

		// Threads for one translation: enough to be quick, few enough to leave a game its cores.
		int threads()
		{
			return static_cast<int>( std::clamp( std::thread::hardware_concurrency() / 4U, 1U, 4U ) );
		}

		std::string join( const std::vector<std::string>& items, std::string_view separator )
		{
			std::string text;
			for ( const std::string& item : items )
			{
				text.append( text.empty() ? "" : separator ).append( item );
			}
			return text;
		}

		// The languages that still translate with the model before their present one. Nothing this large is downloaded
		// unasked, so it stays in use until someone hears of the newer one.
		std::vector<std::string> olderModels( std::span<const lang::Language* const> languages )
		{
			std::vector<std::string> older;
			for ( const lang::Language* language : languages )
			{
				if ( &translate::inUse( *language, paths::translationDir() ) != &language->translationModel() )
				{
					older.emplace_back( language->name() );
				}
			}
			return older;
		}

	} // namespace

	std::string oneLine( std::string_view text )
	{
		constexpr std::size_t most = 1000;
		std::string           line;
		for ( const char c : text )
		{
			const bool space = c == ' ' || c == '\t' || c == '\n' || c == '\r';
			if ( space )
			{
				if ( !line.empty() && line.back() != ' ' )
				{
					line.push_back( ' ' );
				}
				continue;
			}
			line.push_back( c );
		}
		while ( !line.empty() && line.back() == ' ' )
		{
			line.pop_back();
		}
		if ( line.size() > most )
		{
			std::size_t cut = most;
			while ( cut > 0 && ( static_cast<unsigned char>( line[cut] ) & 0xC0U ) == 0x80U )
			{
				--cut;
			}
			line.resize( cut );
		}
		return line;
	}

	std::pair<std::size_t, std::size_t> sentenceSpan( std::string_view sentence, std::size_t offset )
	{
		const auto [text, at] = sentenceAround( sentence, offset );
		const auto begin      = std::min( offset, sentence.size() ) - at;
		const auto label      = lang::speakerLabel( text, true );
		return { label <= at ? begin + label : begin, begin + text.size() };
	}

	TranslationService::TranslationService( Done done ) :
		done_( std::move( done ) ),
		thread_( [this]( const std::stop_token& stop ) { run( stop ); } )
	{
	}

	TranslationService::~TranslationService()
	{
		stop();
		thread_.request_stop();
		wake_.notify_all();
	}

	std::optional<std::string> TranslationService::cached( const lang::Language& language, std::string_view text )
	{
		const std::string      key = cacheKey( language, text );
		const std::scoped_lock lock( mutex_ );
		const auto             now = std::chrono::steady_clock::now();
		const auto             it  = std::ranges::find( cache_, key, &Remembered::key );
		if ( it == cache_.end() )
		{
			return std::nullopt;
		}
		if ( it->until <= now )
		{
			cache_.erase( it );
			return std::nullopt;
		}
		// Asked for again: kept longer.
		it->until = now + keptFor( ++it->uses );
		cache_.splice( cache_.begin(), cache_, it );
		return cache_.front().text;
	}

	void TranslationService::request( std::uint64_t ticket, const lang::Language& language, std::string text )
	{
		{
			const std::scoped_lock lock( mutex_ );
			if ( active_ && active_->language == &language && active_->text == text )
			{
				active_->ticket = ticket;
				pending_.reset();
				return;
			}
			pending_ = Request{ .ticket = ticket, .language = &language, .text = std::move( text ) };
		}
		wake_.notify_all();
	}

	Result<std::string> TranslationService::translateNow( const lang::Language& language, std::string text, std::chrono::seconds timeout )
	{
		// Shared: this may stop waiting before the translation thread is done.
		auto promise = std::make_shared<std::promise<Result<std::string>>>();
		auto answer  = promise->get_future();
		{
			const std::scoped_lock lock( mutex_ );
			jobs_.emplace_back( [this, &language, text = std::move( text ), promise] {
				last_used_ = std::chrono::steady_clock::now();
				promise->set_value( translate( language, text, [this] { return stopping_.load(); } ) );
			} );
		}
		wake_.notify_all();
		if ( answer.wait_for( timeout ) != std::future_status::ready )
		{
			return fail( "the translation took longer than {} seconds", timeout.count() );
		}
		return answer.get();
	}

	std::string TranslationService::unavailable( const lang::Language& language )
	{
		const auto& model = language.translationModel();
		if ( model.empty() )
		{
			return std::format( "{} has no translation model.", language.name() );
		}
		if ( !translate::downloaded( modelDirectory( language ), translate::Precision::Compact ) )
		{
			return std::format( "Translating {} needs its model. Download it on the Translation page.", language.name() );
		}
		return {};
	}

	std::string TranslationService::problem( const lang::Language& language ) const
	{
		std::string problem = unavailable( language );
		if ( problem.empty() )
		{
			return problem;
		}
		const std::scoped_lock lock( mutex_ );
		if ( !ChatModel::covers( engine_, language ) )
		{
			return problem;
		}
		if ( engine_.engine == "file" && ChatModel::file( engine_ ).empty() )
		{
			return "The model file to translate with is not there. Choose one on the Translation page.";
		}
		if ( engine_.engine == "file" && ChatModel::runner().empty() )
		{
			return "Translating with a model file needs llama.cpp. Download it on the Translation page.";
		}
		return {};
	}

	void TranslationService::setEngine( const config::TranslationSettings& settings )
	{
		{
			const std::scoped_lock lock( mutex_ );
			if ( engine_.engine == settings.engine && engine_.file == settings.file && engine_.server == settings.server && engine_.prompt == settings.prompt )
			{
				return;
			}
			engine_ = settings;
			cache_.clear();
			reload_ = true;
		}
		wake_.notify_all();
	}

	Result<std::string> TranslationService::translate( const lang::Language& language, const std::string& text, const std::function<bool()>& given_up )
	{
		bool covered = false;
		{
			const std::scoped_lock lock( mutex_ );
			covered = ChatModel::covers( engine_, language );
		}
		if ( covered )
		{
			auto translated = chat_.translate( language, text, given_up );
			if ( translated )
			{
				remember( language, text, *translated );
				return translated;
			}
			if ( ( given_up && given_up() ) || !unavailable( language ).empty() )
			{
				return translated;
			}
			// Not remembered: the next time may be the language model's again.
			log::warn( "translation: {}; the {} model translates instead", translated.error().message, language.name() );
		}
		auto loaded = model( language );
		if ( !loaded )
		{
			return std::unexpected( loaded.error() );
		}
		auto translated = ( *loaded )->translate( text, given_up );
		if ( translated && !covered )
		{
			remember( language, text, *translated );
		}
		return translated;
	}

	void TranslationService::setPrecisions( std::map<std::string, translate::Precision> languages, translate::Precision others )
	{
		{
			const std::scoped_lock lock( mutex_ );
			if ( precisions_ == languages && others_ == others )
			{
				return;
			}
			precisions_ = std::move( languages );
			others_     = others;
			cache_.clear();
			reload_ = true;
		}
		wake_.notify_all();
	}

	translate::Precision TranslationService::precisionFor( const lang::Language& language ) const
	{
		const std::scoped_lock lock( mutex_ );
		const auto             it = precisions_.find( std::string( language.code() ) );
		return it != precisions_.end() ? it->second : others_;
	}

	void TranslationService::warm( const lang::Language& language )
	{
		if ( !problem( language ).empty() )
		{
			return;
		}
		{
			const std::scoped_lock lock( mutex_ );
			if ( std::exchange( warming_, true ) )
			{
				return;
			}
			jobs_.emplace_back( [this, &language, covered = ChatModel::covers( engine_, language )] {
				{
					const std::scoped_lock done( mutex_ );
					warming_ = false;
				}
				last_used_ = std::chrono::steady_clock::now();
				if ( covered )
				{
					chat_.warm();
				}
				else if ( auto loaded = model( language ); !loaded )
				{
					log::debug( "translation: {}", loaded.error().message );
				}
			} );
		}
		wake_.notify_all();
	}

	void TranslationService::reload()
	{
		{
			const std::scoped_lock lock( mutex_ );
			cache_.clear();
			reload_ = true;
		}
		wake_.notify_all();
	}

	Result<translate::Model*> TranslationService::model( const lang::Language& language )
	{
		const auto        path      = modelDirectory( language );
		const std::string directory = path.filename().string();
		const auto        wanted    = precisionFor( language );
		// The weights asked for, or the others while only they are downloaded.
		const auto precision = translate::downloaded( path, wanted ).value_or( wanted );
		const auto it        = models_.find( directory );
		if ( it != models_.end() && it->second.precision == precision )
		{
			it->second.used = std::chrono::steady_clock::now();
			return it->second.model.get();
		}
		if ( std::string missing = unavailable( language ); !missing.empty() )
		{
			return fail( "{}", missing );
		}
		// Another precision was asked for since: that model goes, so both are never held at once.
		if ( it != models_.end() )
		{
			log::debug( "translation: {} was loaded in {}, {} was asked for", directory, translate::precisionName( it->second.precision ), translate::precisionName( precision ) );
			models_.erase( it );
		}
		const auto started = std::chrono::steady_clock::now();
		auto       loaded  = translate::Model::load( path, precision, paths::onnxRuntimeDir(), threads() );
		if ( !loaded )
		{
			return fail( "the {} translation model does not load: {}", language.name(), loaded.error().message );
		}
		// Room for it: the model that has gone longest without translating goes (the health check tries every one).
		while ( models_.size() >= most_models )
		{
			const auto oldest = std::ranges::min_element( models_, {}, []( const auto& held ) { return held.second.used; } );
			log::debug( "translation: {} let go of, {} models are kept", oldest->first, most_models );
			models_.erase( oldest );
		}
		log::info( "translation: {} ({}) loaded in {} ms", directory, translate::precisionName( precision ), std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - started ).count() );
		return models_.emplace( directory, Loaded{ .precision = precision, .used = std::chrono::steady_clock::now(), .model = std::move( *loaded ) } ).first->second.model.get();
	}

	void TranslationService::remember( const lang::Language& language, const std::string& text, const std::string& translation )
	{
		const std::scoped_lock lock( mutex_ );
		// Made with a model the settings have let go of since.
		if ( reload_ )
		{
			return;
		}
		const auto now = std::chrono::steady_clock::now();
		std::erase_if( cache_, [&]( const Remembered& kept ) { return kept.until <= now; } );
		cache_.push_front( { .key = cacheKey( language, text ), .text = translation, .uses = 1, .until = now + keptFor( 1 ) } );
		if ( cache_.size() > cache_size )
		{
			cache_.pop_back();
		}
	}

	void TranslationService::run( const std::stop_token& stop )
	{
		thread::setName( "lg-translate" );
		while ( !stop.stop_requested() )
		{
			std::optional<Request>                     request;
			std::optional<config::TranslationSettings> engine;
			Task                                       job;
			bool                                       unload = false;
			{
				std::unique_lock lock( mutex_ );
				const bool       woken = wake_.wait_for( lock, stop, idle_unload, [this] { return pending_.has_value() || !jobs_.empty() || reload_; } );
				if ( stop.stop_requested() )
				{
					return;
				}
				unload = reload_ || ( !woken && std::chrono::steady_clock::now() - last_used_ >= idle_unload );
				if ( std::exchange( reload_, false ) )
				{
					engine = engine_;
				}
				if ( !jobs_.empty() )
				{
					job = std::move( jobs_.front() );
					jobs_.pop_front();
				}
				else
				{
					request = std::exchange( pending_, std::nullopt );
					active_ = request;
				}
			}
			// Not under the lock, which lookups wait for: it ends the model that runs.
			if ( engine )
			{
				chat_.set( *engine );
			}
			if ( unload && ( !models_.empty() || chat_.loaded() ) )
			{
				log::debug( "translation: models unloaded" );
				models_.clear();
				chat_.unload();
#ifdef __GLIBC__
				// glibc keeps what was freed in a pool for each thread: most of a gigabyte, for days.
				::malloc_trim( 0 );
#endif
			}
			if ( job )
			{
				job();
				continue;
			}
			if ( !request )
			{
				continue;
			}
			last_used_ = std::chrono::steady_clock::now();
			// The ticket it answers to may have changed while it was translated (asked for again).
			const auto answer = [&]( Result<std::string> translated, std::chrono::microseconds took ) {
				std::uint64_t ticket = 0;
				{
					const std::scoped_lock lock( mutex_ );
					ticket = active_->ticket;
					active_.reset();
				}
				done_( ticket, std::move( translated ), took );
			};
			// Made a moment ago, while this request waited behind the very same text.
			if ( auto known = cached( *request->language, request->text ) )
			{
				answer( std::move( *known ), std::chrono::microseconds::zero() );
				continue;
			}
			// A newer text waiting means nobody is looking at this one any more (the wheel turned on, the pointer moved).
			bool       dropped    = false;
			const auto started    = std::chrono::steady_clock::now();
			auto       translated = translate( *request->language, request->text, [&] {
				const std::scoped_lock lock( mutex_ );
				return dropped = dropped || stopping_ || pending_.has_value();
			} );
			const auto took       = std::chrono::duration_cast<std::chrono::microseconds>( std::chrono::steady_clock::now() - started );
			if ( dropped && !translated )
			{
				log::debug( "translation: given up after {} ms for a newer text", took.count() / 1000 );
				const std::scoped_lock lock( mutex_ );
				// Asked for again just now, in place of that newer text: translated after all.
				if ( !pending_ && !stopping_ )
				{
					pending_ = std::move( active_ );
				}
				active_.reset();
				continue;
			}
			log::debug( "translation: {} characters in {} ms", utf8::length( request->text ), took.count() / 1000 );
			if ( !translated )
			{
				log::warn( "translation failed: {}", translated.error().message );
			}
			answer( std::move( translated ), took );
		}
	}

	void TranslationService::diagnose( std::span<const lang::Language* const> languages, bool enabled, std::vector<health::Check>& out )
	{
		health::Check check{ .id = "translation", .title = "Translating sentences" };
		if ( !enabled )
		{
			check.detail = "Translation is turned off (Translation page).";
			out.push_back( std::move( check ) );
			return;
		}
		std::vector<const lang::Language*> with_model;
		std::ranges::copy_if( languages, std::back_inserter( with_model ), []( const lang::Language* language ) { return !language->translationModel().empty(); } );
		if ( with_model.empty() )
		{
			check.detail = "None of the languages in use has a translation model.";
			out.push_back( std::move( check ) );
			return;
		}

		// On the translation thread, with its models: loading them twice would take twice the memory. Shared, since this
		// may stop waiting before the thread is done.
		struct Outcome
		{
			bool        downloaded = false;
			bool        works      = false;
			std::string text;
			// Asked of the language model.
			bool covered = false;
		};
		auto promise = std::make_shared<std::promise<std::vector<Outcome>>>();
		auto answer  = promise->get_future();
		{
			const std::scoped_lock lock( mutex_ );
			jobs_.emplace_back( [this, with_model, promise, engine = engine_] {
				std::vector<Outcome> outcomes;
				const auto           given_up = [this] { return stopping_.load(); };
				for ( const lang::Language* language : with_model )
				{
					const bool covered = ChatModel::covers( engine, *language );
					if ( !covered && !unavailable( *language ).empty() )
					{
						outcomes.push_back( {} );
						continue;
					}
					const auto started    = std::chrono::steady_clock::now();
					const auto translated = [&]() -> Result<std::string> {
						if ( covered )
						{
							return chat_.translate( *language, language->exampleSentence(), given_up );
						}
						auto loaded = model( *language );
						return loaded ? ( *loaded )->translate( language->exampleSentence(), given_up ) : Result<std::string>( std::unexpected( loaded.error() ) );
					}();
					const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - started ).count();
					if ( translated && !translated->empty() )
					{
						outcomes.push_back( { .downloaded = true, .works = true, .text = std::format( "{} «{}» in {} ms", language->name(), *translated, elapsed ), .covered = covered } );
					}
					else
					{
						const std::string reason = translated ? std::string( "its test sentence came out empty" ) : translated.error().message;
						outcomes.push_back( { .downloaded = true, .works = false, .text = covered ? reason : std::format( "{} ({})", language->name(), reason ), .covered = covered } );
					}
				}
				last_used_ = std::chrono::steady_clock::now();
				promise->set_value( std::move( outcomes ) );
			} );
		}
		wake_.notify_all();
		if ( answer.wait_for( std::chrono::seconds( 90 ) ) != std::future_status::ready )
		{
			check.status = health::Severity::Warning;
			check.detail = "The translation models didn't respond within 90 seconds.";
			out.push_back( std::move( check ) );
			return;
		}
		const auto outcomes = answer.get();

		std::vector<std::string> good;
		std::vector<std::string> bad;
		std::vector<std::string> missing;
		// Why the language model does not translate; the same for every language as a rule.
		std::string engine_problem;
		// Those the language model leaves to their own models.
		std::vector<const lang::Language*> own;
		for ( std::size_t i = 0; i < with_model.size() && i < outcomes.size(); ++i )
		{
			if ( !outcomes[i].covered )
			{
				own.push_back( with_model[i] );
			}
			if ( outcomes[i].covered && !outcomes[i].works )
			{
				engine_problem = outcomes[i].text;
			}
			else if ( !outcomes[i].downloaded )
			{
				missing.emplace_back( with_model[i]->name() );
			}
			else
			{
				( outcomes[i].works ? good : bad ).push_back( outcomes[i].text );
			}
		}
		if ( !bad.empty() )
		{
			// Windows without Microsoft's runtime, which ONNX Runtime needs: installing that is the fix, not the model.
			const auto because  = [&]( std::string_view cause ) { return std::ranges::any_of( bad, [&]( const std::string& reason ) { return reason.contains( cause ); } ); };
			const bool runtime  = because( ocr::vc_runtime_absent );
			const bool approval = because( ocr::runtime_not_approved );
			check.status        = health::Severity::Error;
			check.detail        = runtime || approval ? std::format( "Translation doesn't work: {}.", join( bad, "; " ) )
			                                          : std::format( "Translation doesn't work for {}. Download the model again.", join( bad, "; " ) );
			check.fix           = runtime ? "install-vcredist" : approval ? "run-as-administrator"
			                                                              : "download-translation";
		}
		else if ( !engine_problem.empty() )
		{
			check.status = health::Severity::Warning;
			check.detail = std::format( "The language model chosen on the Translation page doesn't translate: {}. Each language's own model does instead, where it is downloaded.", engine_problem );
		}
		else if ( !missing.empty() )
		{
			check.status = health::Severity::Warning;
			check.detail = missing.size() == 1 ? std::format( "No translation model is downloaded for {}, so its sentences are not translated.", missing.front() )
			                                   : std::format( "No translation models are downloaded for {}, so their sentences are not translated.", join( missing, ", " ) );
			if ( !good.empty() )
			{
				check.detail += std::format( " Translated test sentences: {}.", join( good, "; " ) );
			}
			check.fix = "download-translation";
		}
		else
		{
			check.detail = std::format( "Translated test sentences: {}.", join( good, "; " ) );
		}
		out.push_back( std::move( check ) );

		if ( const auto older = olderModels( own ); !older.empty() )
		{
			out.push_back( { .id = "translation-model", .title = "Newer translation models", .status = health::Severity::Info, .detail = std::format( "Still translated by an older, less accurate model: {}. A better one can be downloaded.", join( older, ", " ) ), .fix = "update-translation" } );
		}
	}

} // namespace lexiglance::daemon
