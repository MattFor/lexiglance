#include "Test.h"

#include "Translation.h"

#include <lexiglance/language/Language.h>
#include <lexiglance/translate/Local.h>

#include <array>
#include <chrono>
#include <future>
#include <map>
#include <string>
#include <vector>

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
		test::expect( daemon::TranslationService::unavailable( xx ).contains( "needs its model" ) );

		std::promise<std::string>  reported;
		auto                       answer = reported.get_future();
		daemon::TranslationService service( [&]( std::uint64_t ticket, lg::Result<std::string> translated, std::chrono::microseconds ) {
			reported.set_value( std::to_string( ticket ) + ( translated ? " " + *translated : " error: " + translated.error().message ) );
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
		test::expect( none.has_value() && daemon::TranslationService::unavailable( **none ).contains( "has no translation model" ) );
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
		test::expect( service.problem( xx ).contains( "needs its model" ) );

		// A server needs nothing downloaded. Nothing listens at this one.
		settings.engine     = "server";
		settings.server.url = "http://127.0.0.1:1/v1";
		service.setEngine( settings );
		test::expect( service.problem( xx ).empty() );
		auto translated = service.translateNow( xx, "книга", std::chrono::seconds( 20 ) );
		test::expect( !translated.has_value() && translated.error().message.contains( "no answer from http://127.0.0.1:1/v1" ) );
		// The health report says so, and that it is no fault of a missing download.
		std::vector<lg::health::Check>                 checks;
		const std::array<const lg::lang::Language*, 1> languages{ &xx };
		service.diagnose( languages, true, checks );
		test::expect( checks.size() == 1 && checks[0].status == lg::health::Severity::Warning && checks[0].detail.contains( "no answer from" ) && checks[0].fix.empty() );

		// Nor is a sentence sent to an address that is refused.
		settings.server.url = "http://example.com/v1";
		service.setEngine( settings );
		translated = service.translateNow( xx, "книга", std::chrono::seconds( 20 ) );
		test::expect( !translated.has_value() && translated.error().message.contains( "needs https" ) );

		// A model file that is not there, and a downloaded one for other languages.
		settings.engine = "file";
		settings.file   = "nothing.gguf";
		service.setEngine( settings );
		test::expect( service.problem( xx ).contains( "model file" ) );
		test::expect( !service.translateNow( xx, "книга", std::chrono::seconds( 20 ) ).has_value() );
		settings.file = lg::translate::localModels().front().file;
		test::expect( !daemon::ChatModel::covers( settings, xx ) );
	} );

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
