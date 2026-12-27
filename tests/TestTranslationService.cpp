#include "Test.h"

#include "Translation.h"

#include <lexiglance/language/Language.h>
#include <lexiglance/net/Http.h>
#include <lexiglance/translate/Local.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <format>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifndef _WIN32
	#include <arpa/inet.h>
	#include <netinet/in.h>
	#include <poll.h>
	#include <sys/socket.h>
	#include <unistd.h>
#endif

namespace
{

	namespace lg     = lexiglance;
	namespace test   = lexiglance::test;
	namespace daemon = lexiglance::daemon;

	const test::Registrar translation_service( "translation service without a model", [] {
		// A language whose model is not downloaded (and never will be: no such repository).
		auto language = lg::lang::parseLanguage( R"({"code": "xx", "script": ["0400-04FF"], "translation": {"model": "Nobody/opus-mt-xx-en", "revision": "0"}})" );
		if ( !test::expect( language.has_value() ) )
		{
			return;
		}
		const auto& xx = **language;
		test::expect( daemon::TranslationService::unavailable( xx ).english.contains( "needs its model" ) );

		std::promise<std::string>  reported;
		auto                       answer = reported.get_future();
		daemon::TranslationService service( [&]( std::uint64_t ticket, lg::Result<std::string> translated, std::chrono::microseconds ) {
			reported.set_value( std::to_string( ticket ) + ( translated ? " " + *translated : " error: " + translated.error().message.english ) );
		} );
		// The request is answered on the translation thread, with why there is no translation.
		service.request( 7, xx, "книга" );
		if ( test::expect( answer.wait_for( std::chrono::seconds( 10 ) ) == std::future_status::ready ) )
		{
			const std::string result = answer.get();
			test::expect( result.starts_with( "7 error: " ) && result.contains( "needs its model" ) );
		}
		test::expect( !service.cached( xx, "книга" ).has_value() );
		const auto now = service.translateNow( xx, "книга", std::chrono::seconds( 10 ) );
		test::expect( !now.has_value() );

		// No model named at all.
		auto none = lg::lang::parseLanguage( R"({"code": "yy", "script": ["0400-04FF"]})" );
		test::expect( none.has_value() && daemon::TranslationService::unavailable( **none ).english.contains( "has no translation model" ) );
	} );

	const test::Registrar translation_engine( "a language model translates in place of a language's own", [] {
		auto parsed = lg::lang::parseLanguage( R"({"code": "xx", "script": ["0400-04FF"], "translation": {"model": "Nobody/opus-mt-xx-en", "revision": "0"}})" );
		if ( !test::expect( parsed.has_value() ) )
		{
			return;
		}
		const auto&                     xx = **parsed;
		daemon::TranslationService      service( []( std::uint64_t, lg::Result<std::string>, std::chrono::microseconds ) {} );
		lg::config::TranslationSettings settings;
		test::expect( service.problem( xx ).english.contains( "needs its model" ) );

		// A server needs nothing downloaded. Nothing listens at this one.
		settings.engine     = "server";
		settings.server.url = "http://127.0.0.1:1/v1";
		service.setEngine( settings );
		test::expect( service.problem( xx ).empty() );
		auto translated = service.translateNow( xx, "книга", std::chrono::seconds( 20 ) );
		test::expect( !translated.has_value() && translated.error().message.english.contains( "no answer from http://127.0.0.1:1/v1" ) );
		// The health report says so, and that it is no fault of a missing download.
		std::vector<lg::health::Check>                 checks;
		const std::array<const lg::lang::Language*, 1> languages{ &xx };
		service.diagnose( languages, true, checks );
		test::expect( checks.size() == 1 && checks[0].status == lg::health::Severity::Warning && checks[0].detail.english.contains( "no answer from" ) && checks[0].fix.empty() );

		// Nor is a sentence sent to an address that is refused.
		settings.server.url = "http://example.com/v1";
		service.setEngine( settings );
		translated = service.translateNow( xx, "книга", std::chrono::seconds( 20 ) );
		test::expect( !translated.has_value() && translated.error().message.english.contains( "needs https" ) );

		// A model file that is not there, and a downloaded one for other languages.
		settings.engine = "file";
		settings.file   = "nothing.gguf";
		service.setEngine( settings );
		test::expect( service.problem( xx ).english.contains( "model file" ) );
		test::expect( !service.translateNow( xx, "книга", std::chrono::seconds( 20 ) ).has_value() );
		settings.file = lg::translate::localModels().front().file;
		test::expect( !daemon::ChatModel::covers( settings, xx ) );
	} );

#ifndef _WIN32
	// A server on this computer that translates everything as "book", and answers a request that holds `slow` only once
	// it is let go of.
	class Server
	{
	public:
		explicit Server( std::string slow ) :
			slow_( std::move( slow ) ),
			socket_( ::socket( AF_INET, SOCK_STREAM, 0 ) )
		{
			// As the daemon does: whoever asked may have given up when the answer goes out.
			( void )std::signal( SIGPIPE, SIG_IGN );
			sockaddr_in address{};
			address.sin_family      = AF_INET;
			address.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
			socklen_t size          = sizeof( address );
			test::expect( socket_ >= 0 && ::bind( socket_, reinterpret_cast<sockaddr*>( &address ), size ) == 0 && ::listen( socket_, 8 ) == 0 && ::getsockname( socket_, reinterpret_cast<sockaddr*>( &address ), &size ) == 0 );
			settings.engine     = "server";
			settings.server.url = std::format( "http://127.0.0.1:{}/v1", ntohs( address.sin_port ) );
			thread_             = std::jthread( [this]( const std::stop_token& stop ) { serve( stop ); } );
		}

		~Server()
		{
			thread_ = {};
			::close( socket_ );
		}

		Server( const Server& )            = delete;
		Server& operator=( const Server& ) = delete;
		Server( Server&& )                 = delete;
		Server& operator=( Server&& )      = delete;

		// Not in a build without libcurl.
		[[nodiscard]] bool reachable() const
		{
			return lg::net::fetch( { .url = settings.server.url, .direct = true } ).has_value();
		}

		// Waits until the slow request has come.
		void wait() const
		{
			for ( int i = 0; i < 2000 && !holding_; ++i )
			{
				std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
			}
			test::expect( holding_ );
		}

		void letGo()
		{
			let_go_ = true;
		}

		lg::config::TranslationSettings settings;

	private:
		void serve( const std::stop_token& stop )
		{
			while ( !stop.stop_requested() )
			{
				pollfd waiting{ .fd = socket_, .events = POLLIN, .revents = 0 };
				if ( ::poll( &waiting, 1, 20 ) <= 0 )
				{
					continue;
				}
				const int client = ::accept( socket_, nullptr, nullptr );
				if ( client < 0 )
				{
					continue;
				}
				std::string request;
				// The body is JSON on one line.
				for ( std::array<char, 4096> part{}; !request.contains( "\r\n\r\n" ) || !( request.starts_with( "GET" ) || request.ends_with( '}' ) ); )
				{
					const auto got = ::recv( client, part.data(), part.size(), 0 );
					if ( got <= 0 )
					{
						break;
					}
					request.append( part.data(), static_cast<std::size_t>( got ) );
				}
				if ( request.contains( slow_ ) )
				{
					holding_ = true;
					while ( !let_go_ && !stop.stop_requested() )
					{
						std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
					}
				}
				constexpr std::string_view body   = R"({"choices":[{"message":{"content":"book"}}]})";
				const std::string          answer = std::format( "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}", body.size(), body );
				( void )::send( client, answer.data(), answer.size(), 0 );
				::close( client );
			}
		}

		std::string       slow_;
		int               socket_  = -1;
		std::atomic<bool> holding_ = false;
		std::atomic<bool> let_go_  = false;
		std::jthread      thread_;
	};

	std::unique_ptr<lg::lang::Language> withoutModel()
	{
		auto parsed = lg::lang::parseLanguage( R"({"code": "xx", "script": ["0400-04FF"], "translation": {"model": "Nobody/opus-mt-xx-en", "revision": "0"}})" );
		test::expect( parsed.has_value() );
		return parsed ? std::move( *parsed ) : nullptr;
	}

	const test::Registrar translation_outdated( "a translation the settings overtook is not kept", [] {
		const auto xx = withoutModel();
		Server     server( "книга" );
		if ( !server.reachable() )
		{
			return;
		}
		daemon::TranslationService service( []( std::uint64_t, lg::Result<std::string>, std::chrono::microseconds ) {} );
		service.setEngine( server.settings );
		auto answer = std::async( std::launch::async, [&] { return service.translateNow( *xx, "книга", std::chrono::seconds( 20 ) ); } );
		server.wait();
		service.reload();
		server.letGo();
		const auto translated = answer.get();
		test::expectEqual( translated ? *translated : translated.error().message.english, std::string( "book" ) );
		test::expect( !service.cached( *xx, "книга" ).has_value() );
		// Asked for again, it is.
		test::expectEqual( service.translateNow( *xx, "книга", std::chrono::seconds( 20 ) ).value_or( "" ), std::string( "book" ) );
		test::expectEqual( service.cached( *xx, "книга" ).value_or( "" ), std::string( "book" ) );
	} );

	const test::Registrar translation_quits( "quitting does not wait for a translation", [] {
		const auto xx = withoutModel();
		for ( const bool waited_for : { false, true } )
		{
			const Server server( "книга" );
			if ( !server.reachable() )
			{
				return;
			}
			auto service = std::make_unique<daemon::TranslationService>( []( std::uint64_t, lg::Result<std::string>, std::chrono::microseconds ) {} );
			service->setEngine( server.settings );
			std::future<lg::Result<std::string>> answer;
			if ( waited_for )
			{
				answer = std::async( std::launch::async, [&] { return service->translateNow( *xx, "книга", std::chrono::seconds( 50 ) ); } );
			}
			else
			{
				service->request( 1, *xx, "книга" );
			}
			server.wait();
			const auto started = std::chrono::steady_clock::now();
			service->stop();
			if ( waited_for )
			{
				test::expect( !answer.get().has_value() );
			}
			service.reset();
			test::expect( std::chrono::steady_clock::now() - started < std::chrono::seconds( 20 ) );
		}
	} );

	const test::Registrar translation_applies( "lookups do not wait for the model that new settings end", [] {
		const auto xx    = withoutModel();
		bool       quick = false;
		// More than once, as a busy computer can hold up this thread too.
		for ( int attempt = 0; attempt < 3 && !quick; ++attempt )
		{
			// Its model never loads.
			const Server server( "Hi" );
			if ( !server.reachable() )
			{
				return;
			}
			daemon::TranslationService service( []( std::uint64_t, lg::Result<std::string>, std::chrono::microseconds ) {} );
			service.setEngine( server.settings );
			service.warm( *xx );
			server.wait();
			service.setEngine( {} );
			auto longest = std::chrono::steady_clock::duration::zero();
			for ( const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds( 1500 ); std::chrono::steady_clock::now() < until; std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) ) )
			{
				const auto asked = std::chrono::steady_clock::now();
				( void )service.cached( *xx, "книга" );
				longest = std::max( longest, std::chrono::steady_clock::now() - asked );
			}
			quick = longest < std::chrono::milliseconds( 300 );
		}
		test::expect( quick );
	} );
#endif

	const test::Registrar translated_span( "what of the text read is translated", [] {
		const auto part = []( std::string_view sentence, std::size_t offset ) {
			const auto [begin, end] = daemon::sentenceSpan( sentence, offset );
			return std::string( sentence.substr( begin, end - begin ) );
		};
		// The sentence under the pointer, not its neighbours.
		const std::string_view two = "Он ушёл. Она осталась дома.";
		test::expectEqual( part( two, two.find( "дома" ) ), std::string( "Она осталась дома." ) );
		// A line of chat: what was said, without who said it.
		const std::string_view chat = "[ALL] Вася_Пупкин: не пикай, жди меня";
		test::expectEqual( part( chat, chat.find( "жди" ) ), std::string( "не пикай, жди меня" ) );
		// Pointing at the name keeps the line whole: the span holds what the pointer is on.
		test::expectEqual( part( chat, chat.find( "Вася" ) ), std::string( chat ) );
		test::expect( daemon::sentenceSpan( chat, chat.find( "жди" ) ).first <= chat.find( "жди" ) );
		// A field's name is a word of its sentence.
		const std::string_view field = "Статус: отравлен.";
		test::expectEqual( part( field, field.find( "отравлен" ) ), std::string( field ) );
		test::expectEqual( daemon::oneLine( "明日の放課後、\n屋上に来て  くれないか。" ), std::string( "明日の放課後、 屋上に来て くれないか。" ) );
	} );

	const test::Registrar sentence_key( "the sentence key toggles on every press", [] {
		daemon::SentenceKey key;
		// Pressed three times at one spot (the hand moves a little), faster than anything reaches the screen.
		test::expect( key.press( 100, 100, false ) );
		test::expect( !key.press( 103, 98, false ) );
		test::expect( key.press( 100, 100, false ) );
		// Further along the sentence its translation is shown for: still that translation, turned off.
		test::expect( !key.press( 400, 100, true ) );
		test::expect( key.press( 400, 100, false ) );
		// Somewhere else a press translates, whatever the one before it did.
		test::expect( key.press( 100, 300, false ) );
		// A translation on show that no press here asked for (the pointer came back to it) is turned off as well.
		key.on = false;
		test::expect( !key.press( 100, 300, true ) );
		// The hand moves the pointer a little; further off is another spot.
		test::expect( key.near( 110, 310 ) && !key.near( 100, 330 ) );
	} );

	const test::Registrar translation_service_precisions( "each language is loaded from the weights it was given", [] {
		auto japanese = lg::lang::parseLanguage( R"({"code": "ja", "script": ["3040-309F"], "translation": {"model": "Nobody/opus-mt-ja-en", "revision": "0"}})" );
		auto russian  = lg::lang::parseLanguage( R"({"code": "ru", "script": ["0400-04FF"], "translation": {"model": "Nobody/opus-mt-ru-en", "revision": "0"}})" );
		if ( !test::expect( japanese.has_value() && russian.has_value() ) )
		{
			return;
		}
		daemon::TranslationService service( []( std::uint64_t, lg::Result<std::string>, std::chrono::microseconds ) {} );
		// Nothing chosen yet: every language is translated with the weights the others use.
		service.setPrecisions( {}, lg::translate::Precision::Full );
		test::expect( service.precisionFor( **japanese ) == lg::translate::Precision::Full );
		service.setPrecisions( { { "ja", lg::translate::Precision::Compact } }, lg::translate::Precision::Full );
		test::expect( service.precisionFor( **japanese ) == lg::translate::Precision::Compact );
		test::expect( service.precisionFor( **russian ) == lg::translate::Precision::Full );
	} );

} // namespace
