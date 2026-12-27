#include "Test.h"

#include <lexiglance/config/Config.h>
#include <lexiglance/core/Json.h>
#include <lexiglance/core/Report.h>
#include <lexiglance/translate/Chat.h>
#include <lexiglance/translate/Local.h>

#include <algorithm>
#include <string>

namespace
{

	namespace lg   = lexiglance;
	namespace test = lexiglance::test;
	namespace tr   = lexiglance::translate;

	const test::Registrar chat_request( "chat: a request carries the prompt and the text", [] {
		const auto body     = tr::chatRequest( "gemma3", tr::defaultPrompt(), "Japanese", "「{language}」\n\"そうや\"" );
		const auto document = lg::json::Document::parse( body );
		if ( !test::expect( document.has_value() ) )
		{
			return;
		}
		const auto& root = document->root();
		test::expectEqual( root["model"].asString(), std::string_view( "gemma3" ) );
		test::expect( root["messages"][0]["content"].asString().contains( "the Japanese text" ) );
		// Braces in the text are the text's.
		test::expectEqual( root["messages"][1]["content"].asString(), std::string_view( "「{language}」\n\"そうや\"" ) );
		test::expect( root["max_tokens"].isNumber() );
		test::expectEqual( root["reasoning_effort"].asString(), std::string_view( "none" ) );
		// What a service that refuses such options is sent instead.
		test::expect( !tr::chatRequest( "", tr::defaultPrompt(), "Japanese", "草", true ).contains( "max_tokens" ) );

		// A prompt of the user's own: the whole message, or instructions in front of the text.
		test::expect( tr::promptFrom( " \n" ) == tr::defaultPrompt() );
		test::expect( tr::promptFrom( "Translate {language}: {text}" ) == tr::Prompt{ .system = "", .user = "Translate {language}: {text}" } );
		test::expect( tr::promptFrom( "Be literal." ) == tr::Prompt{ .system = "Be literal.", .user = "{text}" } );
	} );

	const test::Registrar chat_answer( "chat: the translation is taken out of an answer", [] {
		const auto answer = []( std::string_view content, std::string_view text = "そうや" ) {
			lg::json::Writer out;
			out.beginObject().key( "choices" ).beginArray().beginObject().key( "message" ).beginObject().field( "content", content ).endObject().endObject().endArray().endObject();
			const auto translated = tr::chatAnswer( out.str(), text );
			return translated ? *translated : "error: " + translated.error().message.english;
		};
		test::expectEqual( answer( " That's right.\n" ), std::string( "That's right." ) );
		test::expectEqual( answer( "<think>\nsou ya...\n</think>\n\nThat's right." ), std::string( "That's right." ) );
		test::expect( answer( "<think>\nsou ya..." ).starts_with( "error: " ) );
		// Quotes the model put around it go, those of the text stay.
		test::expectEqual( answer( "\"That's right.\"" ), std::string( "That's right." ) );
		test::expectEqual( answer( "\"That's right.\"", "「そうや」" ), std::string( "\"That's right.\"" ) );
		test::expectEqual( answer( "\"Yes,\" he said, \"no.\"" ), std::string( "\"Yes,\" he said, \"no.\"" ) );

		test::expectEqual( answer( std::string( 100000, 'a' ) ).size(), std::size_t{ 4012 } );

		test::expect( tr::chatAnswer( R"({"error":{"message":"model not found"}})", "" ).error().message.english == "«model not found»" );
		test::expect( tr::chatAnswer( R"({"error":"no such model"})", "" ).error().message.english == "«no such model»" );
		test::expect( !tr::chatAnswer( "<html>", "" ).has_value() );
		test::expect( !tr::chatAnswer( "{}", "" ).has_value() );
	} );

	const test::Registrar chat_address( "chat: a server's address is completed, and unencrypted only near by", [] {
		const auto address = []( std::string_view typed ) {
			const auto full = tr::chatAddress( typed );
			return full ? *full : "error";
		};
		test::expectEqual( address( "localhost:11434" ), std::string( "http://localhost:11434/v1/chat/completions" ) );
		test::expectEqual( address( " http://127.0.0.1:1234/v1/ " ), std::string( "http://127.0.0.1:1234/v1/chat/completions" ) );
		test::expectEqual( address( "https://api.example.com/openai/v1" ), std::string( "https://api.example.com/openai/v1/chat/completions" ) );
		test::expectEqual( address( "https://api.example.com/v1/chat/completions" ), std::string( "https://api.example.com/v1/chat/completions" ) );
		test::expectEqual( address( "api.example.com" ), std::string( "https://api.example.com/v1/chat/completions" ) );
		test::expectEqual( address( "http://[::1]:8080" ), std::string( "http://[::1]:8080/v1/chat/completions" ) );
		test::expectEqual( address( "desktop:11434" ), std::string( "http://desktop:11434/v1/chat/completions" ) );
		test::expectEqual( address( "192.168.1.5:11434" ), std::string( "http://192.168.1.5:11434/v1/chat/completions" ) );
		// Not over the internet, nor by a name or number that only looks near.
		for ( const std::string_view refused : { "http://api.example.com/v1", "http://8.8.8.8", "http://127.0.0.1.example.com", "http://1270.0.0.1", "http://192.168.1.5.", "http://localhost@example.com", "file:///etc/passwd", "ftp://localhost", "", "http://" } )
		{
			test::expectEqual( address( refused ), std::string( "error" ) );
		}
		test::expect( tr::onThisComputer( "http://127.0.0.1:1/v1/chat/completions" ) && tr::onThisComputer( "http://localhost" ) && !tr::onThisComputer( "http://192.168.1.5:1/" ) );
	} );

	const test::Registrar engine_settings( "the translation engine's settings are kept, and its key out of reports", [] {
		auto config = lg::config::Config::parse( R"({"translation":{"engine":"server","server":{"url":"https://u:p@example.com/v1?key=abc","model":"m","key":"sk-secret"},"prompt":"p"}})" );
		if ( !test::expect( config.has_value() ) )
		{
			return;
		}
		const auto again = lg::config::Config::parse( config->toJson( false ) );
		test::expect( again.has_value() && again->translation.engine == "server" && again->translation.server == config->translation.server && again->translation.prompt == "p" );
		const std::string shared = lg::report::redactedConfig( *config );
		test::expect( !shared.contains( "sk-secret" ) && !shared.contains( "u:p" ) && !shared.contains( "abc" ) );
		// Anything unknown is the models of its own.
		const auto unknown = lg::config::Config::parse( R"({"translation":{"engine":"cloud"}})" );
		test::expect( unknown.has_value() && unknown->translation.engine == "models" );
	} );

	const test::Registrar local_models( "every language model on offer is pinned", [] {
		for ( const auto& model : tr::localModels() )
		{
			test::expectEqual( model.sha256.size(), std::size_t{ 64 } );
			test::expect( model.url.starts_with( "https://" ) && model.url.ends_with( model.file ) && !model.url.contains( "/main/" ) && model.bytes > 0 );
			test::expect( std::string( model.user ).contains( "{text}" ) && model.translates( "ja" ) && !model.translates( "j" ) );
			test::expect( tr::localModel( model.file ) == &model );
			// A name for each language, or for none.
			test::expect( model.names.empty() || std::ranges::count( model.names, ' ' ) == std::ranges::count( model.languages, ' ' ) );
		}
		const auto* small = tr::localModel( "Rikai-Japanese-English-Translation-0.8B-Q4_K_M.gguf" );
		const auto* large = tr::localModel( "Hy-MT3-1.8B-Q4_K_M.gguf" );
		if ( test::expect( small != nullptr && large != nullptr ) )
		{
			test::expectEqual( small->input( "そうや" ), std::string( "そうや。" ) );
			test::expectEqual( small->input( "マジで？" ), std::string( "マジで？" ) );
			test::expectEqual( large->input( "そうや" ), std::string( "そうや" ) );
			test::expect( small->calls( "ja", "Japanese" ) == "Japanese" && large->calls( "ja", "Japanese" ) == "日语" && large->calls( "de", "German" ) == "德语" && large->calls( "pl", "Polish" ) == "Polish" );
		}
		test::expect( tr::localModelPath( "../../secrets.gguf" ).empty() && tr::localModelPath( "" ).empty() );
		test::expect( tr::localModelPath( "a.gguf" ).filename() == "a.gguf" );
		test::expect( tr::runner().archive.empty() || ( tr::runner().sha256.size() == 64 && tr::runner().archive.contains( tr::runner_release ) ) );
	} );

} // namespace
