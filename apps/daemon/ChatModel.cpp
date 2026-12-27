#include "ChatModel.h"

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Log.h>
#include <lexiglance/core/Process.h>
#include <lexiglance/core/Report.h>
#include <lexiglance/core/Utf8.h>
#include <lexiglance/language/Language.h>
#include <lexiglance/net/Http.h>
#include <lexiglance/translate/Chat.h>
#include <lexiglance/translate/Local.h>

#include <algorithm>
#include <array>
#include <format>
#include <random>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace lexiglance::daemon
{

	namespace
	{

		// A model file's slowest start: gigabytes read from a hard disk.
		constexpr auto start_time  = std::chrono::seconds( 90 );
		constexpr auto answer_time = std::chrono::seconds( 60 );
		constexpr auto retry_after = std::chrono::seconds( 30 );
		constexpr auto wake_time   = std::chrono::minutes( 5 );
		// Ollama drops a model five minutes after its last answer.
		constexpr auto asleep_after = std::chrono::minutes( 4 );

		bool there( const std::filesystem::path& path )
		{
			std::error_code ec;
			return !path.empty() && std::filesystem::is_regular_file( path, ec );
		}

		bool abandoned( const ChatModel::GivenUp& given_up )
		{
			return given_up && given_up();
		}

		// On this computer or in its network: chatAddress() lets no other address be http.
		bool nearby( std::string_view address )
		{
			return address.starts_with( "http://" );
		}

	} // namespace

	std::filesystem::path ChatModel::file( const config::TranslationSettings& settings )
	{
		const auto path = translate::localModelPath( settings.file );
		return there( path ) ? path : std::filesystem::path();
	}

	std::filesystem::path ChatModel::runner()
	{
		const auto program = translate::runnerProgram();
		return there( program ) ? program : std::filesystem::path();
	}

	bool ChatModel::covers( const config::TranslationSettings& settings, const lang::Language& language )
	{
		if ( settings.engine == "server" )
		{
			return true;
		}
		const auto* known = translate::localModel( settings.file );
		return settings.engine == "file" && ( known == nullptr || known->translates( language.code() ) );
	}

	void ChatModel::set( const config::TranslationSettings& settings )
	{
		if ( settings.engine != settings_.engine || settings.file != settings_.file )
		{
			unload();
		}
		settings_ = settings;
		plain_    = false;
		waker_    = {};
		retry_.reset();
		answered_.reset();
	}

	bool ChatModel::loaded() noexcept
	{
		return child_.running();
	}

	void ChatModel::unload()
	{
		child_ = {};
		ready_ = false;
	}

	Result<> ChatModel::start()
	{
		const auto model   = file( settings_ );
		const auto program = runner();
		// Other programs can change it (process::guard()).
		if ( process::guarded() )
		{
			return fail( "a model on this computer can't run while Lexiglance runs as administrator" );
		}
		if ( model.empty() )
		{
			return settings_.file.empty() ? fail( "no model file is chosen (Translation page)" ) : fail( "the model file {} is not there (Translation page)", settings_.file );
		}
		if ( program.empty() )
		{
			return fail( "llama.cpp, which runs the model file, is not downloaded (Translation page)" );
		}
		// A key of its own each time, so that no other program or web page on this computer uses the model or reads along.
		std::random_device random;
		const auto         secret = [&] { return std::format( "{:08x}{:08x}{:08x}{:08x}", random(), random(), random(), random() ); };
		key_                      = secret();
		name_                     = secret();
		port_                     = 49152 + static_cast<int>( random() % 16000U );
		// Its memory for texts: a screenful and its translation fit many times.
		const std::vector<std::string> arguments{ "--model", model.string(), "--host", "127.0.0.1", "--port", std::to_string( port_ ), "--ctx-size", "4096", "--parallel", "1", "--threads", std::to_string( std::clamp( std::thread::hardware_concurrency() / 2U, 1U, 4U ) ), "--cache-ram", "0", "--reasoning", "off", "--offline", "--no-ui", "--no-slots", "--log-disable" };
		const std::vector<std::string> environment{ "LLAMA_API_KEY=" + key_, "LLAMA_ARG_ALIAS=" + name_ };
		child_ = process::Child( program, arguments, environment );
		ready_ = false;
		if ( !child_.running() )
		{
			return fail( "{} cannot be started", program.string() );
		}
		log::info( "translation: {} is loading", model.filename().string() );
		return {};
	}

	Result<std::string> ChatModel::address( const GivenUp& given_up )
	{
		if ( settings_.engine == "server" )
		{
			return translate::chatAddress( settings_.server.url );
		}
		const auto until = std::chrono::steady_clock::now() + start_time;
		// It ends at once when something else has its port: another one then.
		int starts = 0;
		while ( !ready_ || !child_.running() )
		{
			if ( !child_.running() )
			{
				if ( ready_ )
				{
					log::warn( "translation: the model's program ended by itself; started again" );
				}
				if ( ++starts > 3 )
				{
					return fail( "llama.cpp ended while it loaded {}: the file may be damaged, of a kind it does not know, or too large for the free memory", settings_.file );
				}
				if ( auto started = start(); !started )
				{
					return std::unexpected( started.error() );
				}
			}
			// Only the program itself knows its name: another account's, waiting at the port, is sent no text.
			const auto models = net::fetch( { .url = std::format( "http://127.0.0.1:{}/v1/models", port_ ), .timeout = std::chrono::seconds( 2 ), .bearer = key_, .direct = true } );
			ready_            = models && models->status == 200 && models->body.contains( name_ ) && child_.running();
			if ( ready_ )
			{
				break;
			}
			if ( abandoned( given_up ) )
			{
				return fail( "stopped while the model was loading" );
			}
			if ( std::chrono::steady_clock::now() > until )
			{
				unload();
				return fail( "{} did not load within {} seconds", settings_.file, start_time.count() );
			}
			std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) );
		}
		return std::format( "http://127.0.0.1:{}/v1/chat/completions", port_ );
	}

	void ChatModel::wake( const std::string& address )
	{
		// https is a service on the internet, which has nothing to load and may charge for the question.
		if ( waking_ || !nearby( address ) || ( answered_ && std::chrono::steady_clock::now() - *answered_ < asleep_after ) )
		{
			return;
		}
		waking_ = true;
		woken_  = std::chrono::steady_clock::now();
		waker_  = std::jthread( [this, address, body = translate::chatRequest( settings_.server.model, { .system = {}, .user = "Hi" }, {}, {} ), key = settings_.server.key]( const std::stop_token& stop ) {
			if ( const auto answer = net::fetch( { .url = address, .body = body, .timeout = wake_time, .bearer = key, .given_up = [&stop] { return stop.stop_requested(); }, .direct = true } ); !answer )
			{
				log::debug( "translation: the server did not load its model: {}", answer.error().message );
			}
			waking_ = false;
		} );
	}

	void ChatModel::warm()
	{
		if ( settings_.engine == "server" )
		{
			if ( const auto to = address( {} ) )
			{
				wake( *to );
			}
			return;
		}
		if ( settings_.engine == "file" && !child_.running() )
		{
			if ( auto started = start(); !started )
			{
				log::debug( "translation: {}", started.error().message );
			}
		}
	}

	Result<std::string> ChatModel::translate( const lang::Language& language, std::string_view text, const GivenUp& given_up )
	{
		if ( retry_ && std::chrono::steady_clock::now() < *retry_ )
		{
			return fail( "{}", problem_ );
		}
		retry_.reset();
		const auto refused = [&]( text::Both problem ) {
			problem_ = std::move( problem );
			retry_   = std::chrono::steady_clock::now() + retry_after;
			return fail( "{}", problem_ );
		};
		const bool server = settings_.engine == "server";
		const auto to     = address( given_up );
		if ( !to )
		{
			return abandoned( given_up ) ? std::unexpected( to.error() ) : refused( to.error().message );
		}
		if ( server )
		{
			wake( *to );
			// Counted from when it was woken: a server that never answers holds up one text, not each one after it.
			for ( const auto until = woken_ + answer_time; waking_; std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ) )
			{
				if ( abandoned( given_up ) || std::chrono::steady_clock::now() > until )
				{
					return fail( "{} is still loading its model", report::withoutSecrets( settings_.server.url ) );
				}
			}
		}
		const auto* known  = server ? nullptr : translate::localModel( settings_.file );
		const auto  prompt = known != nullptr && settings_.prompt.empty() ? translate::Prompt{ .system = std::string( known->system ), .user = std::string( known->user ) } : translate::promptFrom( settings_.prompt );
		// Its first spelling is the text with half width kana (ﾏｼﾞ) as ordinary ones, which models know better.
		std::vector<lang::TextVariant> spellings;
		language.variants( utf8::toUtf32( text ), spellings );
		std::string       source = spellings.empty() ? std::string( text ) : std::move( spellings.front().text );
		const std::string name( known != nullptr && settings_.prompt.empty() ? known->calls( language.code(), language.name() ) : language.name() );
		if ( known != nullptr )
		{
			source = known->input( source );
		}
		while ( true )
		{
			const auto response = net::fetch( { .url = *to, .body = translate::chatRequest( server ? settings_.server.model : std::string(), prompt, name, source, plain_ ), .timeout = answer_time, .bearer = server ? settings_.server.key : key_, .given_up = given_up, .direct = nearby( *to ) } );
			if ( !response )
			{
				if ( abandoned( given_up ) )
				{
					return std::unexpected( response.error() );
				}
				return refused( server ? text::both( "no answer from {}: {}", report::withoutSecrets( settings_.server.url ), response.error().message ) : response.error().message );
			}
			if ( response->status == 400 && !plain_ )
			{
				plain_ = true;
				continue;
			}
			auto answer = translate::chatAnswer( response->body, text );
			if ( response->status < 200 || response->status > 299 )
			{
				plain_ = false;
				return fail( "the server refused (status {}): {}", response->status, answer ? text::both( "no reason given" ) : answer.error().message );
			}
			if ( answer && answer->empty() )
			{
				return fail( "the model gave an empty answer" );
			}
			answered_ = std::chrono::steady_clock::now();
			return answer;
		}
	}

	Result<std::vector<std::string>> serverModels( const config::TranslationServer& server )
	{
		auto address = translate::chatAddress( server.url );
		if ( !address )
		{
			return std::unexpected( address.error() );
		}
		constexpr std::string_view chat = "/chat/completions";
		if ( !address->ends_with( chat ) )
		{
			return fail( "this address does not say which models it has" );
		}
		const auto response = net::fetch( { .url = address->substr( 0, address->size() - chat.size() ) + "/models", .bearer = server.key, .direct = nearby( *address ) } );
		if ( !response )
		{
			return fail( "no answer from {}: {}", report::withoutSecrets( server.url ), response.error().message );
		}
		const auto document = json::Document::parse( response->body );
		if ( response->status != 200 || !document )
		{
			return fail( "the server does not say which models it has (status {})", response->status );
		}
		std::vector<std::string> names;
		for ( const json::Value& model : document->root()["data"].items() )
		{
			if ( const auto name = model["id"].asString(); !name.empty() && names.size() < 500 )
			{
				names.emplace_back( name );
			}
		}
		std::ranges::sort( names );
		return names;
	}

} // namespace lexiglance::daemon
