#include <lexiglance/translate/Chat.h>

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Utf8.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <utility>

namespace lexiglance::translate
{

	namespace
	{

		std::string_view trimmed( std::string_view text )
		{
			constexpr std::string_view space = " \t\r\n";
			const auto                 begin = text.find_first_not_of( space );
			return begin == std::string_view::npos ? std::string_view() : text.substr( begin, text.find_last_not_of( space ) - begin + 1 );
		}

		// In one pass: a {language} in the text itself is the text's.
		std::string filled( std::string_view message, std::string_view language, std::string_view text )
		{
			std::string out;
			while ( !message.empty() )
			{
				const auto brace = message.find( '{' );
				out.append( message.substr( 0, brace ) );
				message.remove_prefix( std::min( brace, message.size() ) );
				if ( message.starts_with( "{language}" ) )
				{
					out.append( language );
					message.remove_prefix( std::string_view( "{language}" ).size() );
				}
				else if ( message.starts_with( "{text}" ) )
				{
					out.append( text );
					message.remove_prefix( std::string_view( "{text}" ).size() );
				}
				else if ( !message.empty() )
				{
					out.push_back( '{' );
					message.remove_prefix( 1 );
				}
			}
			return out;
		}

		struct Address
		{
			std::string_view scheme;
			std::string_view host;
			// From the first / on.
			std::string_view path;
			bool             user = false;
		};

		Address split( std::string_view url )
		{
			Address out;
			if ( const auto scheme = url.find( "://" ); scheme != std::string_view::npos )
			{
				out.scheme = url.substr( 0, scheme );
				url.remove_prefix( scheme + 3 );
			}
			const auto end = url.find_first_of( "/?#" );
			out.host       = url.substr( 0, end );
			out.path       = end == std::string_view::npos ? std::string_view() : url.substr( end );
			out.user       = out.host.contains( '@' );
			if ( out.host.starts_with( '[' ) )
			{
				out.host = out.host.substr( 1, out.host.find( ']' ) - 1 );
			}
			else
			{
				out.host = out.host.substr( 0, out.host.find( ':' ) );
			}
			return out;
		}

		// The four numbers of an IPv4 address written the usual way.
		std::optional<std::array<int, 4>> ipv4( std::string_view host )
		{
			std::array<int, 4> out{};
			const char*        at  = host.data();
			const char* const  end = at + host.size();
			for ( std::size_t i = 0; i < out.size(); ++i )
			{
				if ( i > 0 )
				{
					if ( at == end || *at != '.' )
					{
						return std::nullopt;
					}
					++at;
				}
				const auto [next, error] = std::from_chars( at, end, out.at( i ) );
				if ( error != std::errc() || out.at( i ) < 0 || out.at( i ) > 255 )
				{
					return std::nullopt;
				}
				at = next;
			}
			return at == end ? std::optional( out ) : std::nullopt;
		}

		bool loopback( std::string_view host )
		{
			const auto ip = ipv4( host );
			return host == "localhost" || host == "::1" || ( ip && ( *ip )[0] == 127 );
		}

		// Loopback, a private address (Tailscale's too), or a name only a local network knows.
		bool local( std::string_view host )
		{
			if ( loopback( host ) || host.ends_with( ".local" ) || host.ends_with( ".lan" ) || host.ends_with( ".home.arpa" ) )
			{
				return true;
			}
			if ( const auto ip = ipv4( host ) )
			{
				const auto [a, b, c, d] = *ip;
				return a == 10 || ( a == 192 && b == 168 ) || ( a == 172 && b >= 16 && b <= 31 ) || ( a == 100 && b >= 64 && b <= 127 );
			}
			return !host.contains( '.' ) && !host.contains( ':' );
		}

	} // namespace

	Prompt defaultPrompt()
	{
		return { .system = "Translate the {language} text into natural English. It comes from a chat, a game, a comic or subtitles: it can be casual, in dialect, cut off or slightly misread. "
		                   "Keep its meaning and tone and add nothing. Reply with the translation only.",
		         .user   = "{text}" };
	}

	Prompt promptFrom( std::string_view written )
	{
		written = trimmed( written );
		if ( written.empty() )
		{
			return defaultPrompt();
		}
		return written.contains( "{text}" ) ? Prompt{ .system = {}, .user = std::string( written ) } : Prompt{ .system = std::string( written ), .user = "{text}" };
	}

	std::string chatRequest( std::string_view model, const Prompt& prompt, std::string_view language, std::string_view text, bool plain )
	{
		json::Writer out;
		out.beginObject();
		if ( !model.empty() )
		{
			out.field( "model", model );
		}
		out.key( "messages" ).beginArray();
		if ( !prompt.system.empty() )
		{
			out.beginObject().field( "role", "system" ).field( "content", filled( prompt.system, language, text ) ).endObject();
		}
		out.beginObject().field( "role", "user" ).field( "content", filled( prompt.user, language, text ) ).endObject();
		out.endArray();
		out.field( "stream", false );
		if ( !plain )
		{
			out.field( "temperature", 0 );
			// Room for a model that thinks first; ends one that repeats itself.
			out.field( "max_tokens", 1024 + ( utf8::length( text ) * 4 ) );
			// Asked not to think: as OpenAI and Ollama take it, and as llama.cpp, LM Studio and vLLM do.
			out.field( "reasoning_effort", "none" );
			out.key( "chat_template_kwargs" ).beginObject().field( "enable_thinking", false ).endObject();
		}
		out.endObject();
		return out.take();
	}

	Result<std::string> chatAnswer( std::string_view body, std::string_view text )
	{
		const auto document = json::Document::parse( std::string( body ) );
		if ( !document )
		{
			return fail( "the server's answer is not JSON" );
		}
		const json::Value& root = document->root();
		// OpenAI's {"error": {"message": ...}}, Ollama's {"error": "..."}.
		if ( const json::Value& error = root["error"]; !error.isNull() )
		{
			const auto message = error.isString() ? error.asString() : error["message"].asString();
			// It may repeat the text, which a problem report takes out by these marks.
			return message.empty() ? fail( "the server gave an error" ) : fail( "«{}»", utf8::prefix( message, 300 ) );
		}
		const json::Value& message = root["choices"][0]["message"]["content"];
		if ( !message.isString() )
		{
			return fail( "the server's answer has no message (is this a chat completions address?)" );
		}
		std::string_view answer = trimmed( message.asString() );
		if ( const auto thought = answer.rfind( "</think>" ); thought != std::string_view::npos )
		{
			answer = trimmed( answer.substr( thought + std::string_view( "</think>" ).size() ) );
		}
		else if ( answer.starts_with( "<think>" ) )
		{
			return fail( "the model was still thinking when its answer ended (choose one that answers directly)" );
		}
		for ( const auto& [open, close] : { std::pair<std::string_view, std::string_view>{ "\"", "\"" }, { "“", "”" }, { "「", "」" } } )
		{
			if ( answer.size() > open.size() + close.size() && answer.starts_with( open ) && answer.ends_with( close ) && !trimmed( text ).starts_with( open ) && !trimmed( text ).starts_with( "「" ) )
			{
				const auto inner = answer.substr( open.size(), answer.size() - open.size() - close.size() );
				// "Yes," he said, "no." keeps its quotes.
				if ( !inner.contains( open ) && !inner.contains( close ) )
				{
					answer = trimmed( inner );
				}
			}
		}
		// The popup lays all of it out: no more than a translation can need, whatever the server sends.
		return std::string( utf8::prefix( answer, 4000 + ( 4 * utf8::length( text ) ) ) );
	}

	Result<std::string> chatAddress( std::string_view typed )
	{
		typed = trimmed( typed );
		if ( typed.empty() )
		{
			return fail( "no server address is set (Translation page)" );
		}
		std::string url( typed );
		if ( !typed.contains( "://" ) )
		{
			url.insert( 0, local( split( typed ).host ) ? "http://" : "https://" );
		}
		const Address address = split( url );
		if ( address.host.empty() || ( address.scheme != "http" && address.scheme != "https" ) )
		{
			return fail( "{} is not a web address", typed );
		}
		if ( address.user )
		{
			return fail( "the address must not hold a name or password; use the key" );
		}
		if ( address.scheme == "http" && !local( address.host ) )
		{
			return fail( "{} needs https://: the text and the key would cross the internet unencrypted", address.host );
		}
		if ( address.path.find_first_of( "?#" ) != std::string_view::npos || address.path.ends_with( "/chat/completions" ) )
		{
			return url;
		}
		const bool bare = address.path.empty() || address.path == "/";
		while ( url.ends_with( '/' ) )
		{
			url.pop_back();
		}
		return url + ( bare ? "/v1/chat/completions" : "/chat/completions" );
	}

	bool onThisComputer( std::string_view address )
	{
		return loopback( split( address ).host );
	}

} // namespace lexiglance::translate
