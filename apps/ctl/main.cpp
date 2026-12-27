#include <lexiglance/config/Config.h>
#include <lexiglance/core/Health.h>
#include <lexiglance/core/Json.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Process.h>
#include <lexiglance/core/Report.h>
#include <lexiglance/core/Uninstall.h>
#include <lexiglance/core/Version.h>
#include <lexiglance/dictionary/DictionaryStore.h>
#include <lexiglance/dictionary/StructuredContent.h>
#include <lexiglance/ipc/Socket.h>
#include <lexiglance/language/Addon.h>
#include <lexiglance/language/Language.h>
#include <lexiglance/lookup/Translator.h>
#include <lexiglance/ocr/Paddle.h>
#include <lexiglance/translate/Model.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#ifdef _WIN32
	#include <io.h>
#else
	#include <unistd.h>
#endif

namespace
{

	// Whether errors go to a terminal (and may be coloured).
	bool terminal()
	{
#ifdef _WIN32
		return ::_isatty( ::_fileno( stderr ) ) != 0;
#else
		return ::isatty( STDERR_FILENO ) != 0;
#endif
	}

	namespace lg = lexiglance;
	using Args   = std::vector<std::string_view>;

	void usage()
	{
		std::println( "lexiglancectl {} - scripting client for the Lexiglance dictionary", lg::version );
		std::println( "" );
		std::println( "usage: lexiglancectl <command> [arguments]" );
		std::println( "" );
		std::println( "  import <dictionary.zip|directory>... [--replace]   compile Yomitan dictionaries" );
		std::println( "  list                                              list installed dictionaries" );
		std::println( "  remove <title>                                    uninstall a dictionary" );
		std::println( "  language list                                     list languages, and what is wrong with a file" );
		std::println( "  language install <addon.zip|file.json> [--yes]    install a language, after showing what it is" );
		std::println( "  language remove <code>                            remove an own language and its models" );
		std::println( "  language export <code> <file.zip> [--models]      write an own language to share; --models: with those" );
		std::println( "                                                    it can download, too" );
		std::println( "  lookup <text>                                     look up the start of <text>" );
		std::println( "  bench <text> [iterations]                         measure lookup latency" );
		std::println( "  ocr <image.ppm>                                   read the text in an image with PaddleOCR" );
		std::println( "  translate <text> [--language <code>]              translate <text> into English" );
		std::println( "" );
		std::println( "  status | pause | resume | reload | hide | quit    control the running daemon" );
		std::println( "  show [text]                                       show a popup at the pointer (no text: a sample word)" );
		std::println( "  health                                            check that everything works (exit 1 on problems)" );
		std::println( "  stats [reset]                                     what has been looked up so far, or forget it" );
		std::println( "  report [file.zip] [--what <text>]                 save a problem report (no secrets) and print the" );
		std::println( "                                                    link of a GitHub issue filled in with its summary" );
		std::println( "" );
		std::println( "  trace and debug ... need developer mode (docs/debugging.md)" );
		std::println( "  trace                                             the pipeline trace as lookups happen" );
		std::println( "  debug capture <x> <y> [--image <file.png>]        what the screen reads at a point, boxes and OCR picture" );
		std::println( "  debug scan <x> <y> [--sentence]                   a lookup there, as holding the trigger would make" );
		std::println( "  debug lookup <text> <x> <y>                       <text> looked up and its popup shown at x,y" );
		std::println( "  debug wheel <+1|-1> | debug release               turn the wheel over the popup, let go of the trigger" );
		std::println( "  debug simulate [info|warning|error|ocr|permissions]...   made-up problems (none: back to real)" );
		std::println( "  debug log [lines]                                 the end of the daemon's log, then lines as they come" );
		std::println( "  debug call <method> [json]                        any request; prints its answer as it is" );
		std::println( "" );
		std::println( "  uninstall [--keep-data] [--yes]                   remove Lexiglance, and its settings, dictionaries" );
		std::println( "                                                    and downloaded models unless --keep-data" );
	}

	// A detail of several lines, with the later ones under the first instead of against the margin.
	std::string indented( std::string_view detail )
	{
		std::string out;
		for ( const char c : detail )
		{
			out.push_back( c );
			if ( c == '\n' )
			{
				out.append( 9, ' ' );
			}
		}
		return out;
	}

	// Dictionary text with its control characters as '?', so that none reaches the terminal as an escape sequence. C1
	// controls (U+0080-U+009F) start sequences in some terminals too. `lines` keeps line breaks and tabs.
	constexpr std::string printable( std::string_view text, bool lines = false )
	{
		std::string out;
		out.reserve( text.size() );
		for ( std::size_t i = 0; i < text.size(); ++i )
		{
			const auto c = static_cast<unsigned char>( text[i] );
			if ( c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>( text[i + 1] ) >= 0x80 && static_cast<unsigned char>( text[i + 1] ) <= 0x9F )
			{
				out.push_back( '?' );
				++i;
			}
			else if ( ( c < 0x20 && ( !lines || ( c != '\n' && c != '\t' ) ) ) || c == 0x7F )
			{
				out.push_back( '?' );
			}
			else
			{
				out.push_back( text[i] );
			}
		}
		return out;
	}

	static_assert( printable( "Evil\x1b]52;c;cm0=\a\x7f" ) == "Evil?]52;c;cm0=??" );
	static_assert( printable( "a\u009b2J 日本語\n\tb" ) == "a?2J 日本語??b" );
	static_assert( printable( "a\n\tb\r", true ) == "a\n\tb?" );

	// Prints the daemon's self-checks, one per line; exits with 1 when any failed.
	int healthCommand()
	{
		auto client = lg::ipc::Client::connect( lg::paths::ipcEndpoint(), std::chrono::seconds( 30 ) );
		if ( !client )
		{
			std::println( stderr, "error: the daemon is not running ({})", client.error().message );
			return 1;
		}
		const auto reply = client->call( "health" );
		if ( !reply )
		{
			std::println( stderr, "error: {}", reply.error().message );
			return 1;
		}
#ifdef _WIN32
		const bool colour = false;
#else
		const bool colour = ::isatty( STDOUT_FILENO ) != 0;
#endif
		int errors = 0;
		for ( const auto& check : lg::health::read( reply->root()["result"] ) )
		{
			std::string_view mark  = "ok";
			std::string_view paint = "\x1b[32m";
			switch ( check.status )
			{
				case lg::health::Severity::Info:
					mark  = "info";
					paint = "\x1b[36m";
					break;
				case lg::health::Severity::Warning:
					mark  = "warning";
					paint = "\x1b[33m";
					break;
				case lg::health::Severity::Error:
					mark  = "error";
					paint = "\x1b[31m";
					++errors;
					break;
				case lg::health::Severity::Ok:
					break;
			}
			// Details carry screen text and window names.
			std::println( "{}{:<8}{} {}: {}", colour ? paint : "", mark, colour ? "\x1b[0m" : "", printable( check.title.english ), indented( printable( check.detail.english, true ) ) );
			if ( !check.fix.empty() )
			{
				std::println( "         fix: {}", printable( check.fix ) );
			}
		}
		return errors > 0 ? 1 : 0;
	}

	// Sends one request to the running daemon and prints the result's fields. `timeout` bounds the connection and the
	// answer (zero: no bound).
	int call( std::string_view method, const std::string& params = "{}", std::chrono::milliseconds timeout = std::chrono::milliseconds( 0 ) )
	{
		auto client = lg::ipc::Client::connect( lg::paths::ipcEndpoint(), timeout );
		if ( !client )
		{
			std::println( stderr, "error: the daemon is not running ({})", client.error().message );
			return 1;
		}
		const auto reply = client->call( method, params );
		if ( !reply )
		{
			std::println( stderr, "error: {}", reply.error().message );
			return 1;
		}
		for ( const auto& [key, value] : reply->root()["result"].members() )
		{
			std::println( "{}: {}", key, printable( value.isString() ? std::string( value.asString() ) : lg::json::serialize( value ) ) );
		}
		return 0;
	}

	std::string decodedBase64( std::string_view text )
	{
		std::string   out;
		std::uint32_t bits  = 0;
		int           count = 0;
		for ( const char c : text )
		{
			const auto at = std::string_view( "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/" ).find( c );
			if ( at == std::string_view::npos )
			{
				continue;
			}
			bits = ( bits << 6U ) | static_cast<std::uint32_t>( at );
			count += 6;
			if ( count >= 8 )
			{
				count -= 8;
				out.push_back( static_cast<char>( ( bits >> static_cast<unsigned>( count ) ) & 0xFFU ) );
			}
		}
		return out;
	}

	// One trace event on a line: which lookup, where, what was read and how long each stage took.
	void printTrace( const lg::json::Value& event )
	{
		std::string line = std::format( "#{} {}", event["id"].asInt(), event["time"].asString() );
		if ( const auto kind = event["kind"].asString(); !kind.empty() )
		{
			// The wheel reads nothing anew: it has no point, window or source of its own.
			line += std::format( " {}", kind );
			if ( kind != "wheel" )
			{
				line += std::format( " at {},{}", event["x"].asInt(), event["y"].asInt() );
			}
			if ( const auto window = event["window"].asString(); !window.empty() )
			{
				line += std::format( " in {}", printable( window ) );
			}
			if ( const auto source = event["source"].asString(); !source.empty() )
			{
				line += std::format( " via {}", source );
			}
			line += std::format( ": «{}» ({}%), {} found", printable( event["text"].asString() ), std::lround( event["confidence"].asDouble() ), event["found"].asInt() );
		}
		for ( const auto& [stage, times] : event["stages"].members() )
		{
			line += std::format( " | {} {:.2f} ms (p50 {:.2f}, p95 {:.2f})", stage, times["ms"].asDouble(), times["p50"].asDouble(), times["p95"].asDouble() );
		}
		std::println( "{}", line );
	}

	// Subscribes to `topic` and prints each of its events until the daemon goes (or Ctrl+C).
	int follow( lg::ipc::Client& client, std::string_view topic )
	{
		if ( const auto subscribed = client.call( "events.subscribe", std::format( R"({{"events":["{}"]}})", topic ) ); !subscribed )
		{
			std::println( stderr, "error: {}", subscribed.error().message );
			return 1;
		}
		if ( topic == "trace" )
		{
			std::println( stderr, "Tracing every lookup (Ctrl+C stops)..." );
		}
		const auto ended = client.listen( [&]( std::string_view name, const lg::json::Value& params ) {
			if ( name == "trace" )
			{
				printTrace( params );
			}
			else if ( name == "log.line" )
			{
				std::println( "{}", printable( params["line"].asString() ) );
			}
			( void )std::fflush( stdout );
		} );
		std::println( stderr, "{}", ended ? std::string( "the daemon went away" ) : ended.error().message );
		return 1;
	}

	int traceCommand()
	{
		auto client = lg::ipc::Client::connect( lg::paths::ipcEndpoint() );
		if ( !client )
		{
			std::println( stderr, "error: the daemon is not running ({})", client.error().message );
			return 1;
		}
		return follow( *client, "trace" );
	}

	int toInt( std::string_view text )
	{
		int value = 0;
		if ( text.starts_with( '+' ) )
		{
			text.remove_prefix( 1 );
		}
		std::from_chars( text.data(), text.data() + text.size(), value );
		return value;
	}

	// lexiglancectl debug capture <x> <y> [--image <file.png>]
	int debugCapture( const Args& args )
	{
		const bool       image = args.size() == 5;
		lg::json::Writer params;
		params.beginObject().field( "x", toInt( args[1] ) ).field( "y", toInt( args[2] ) ).field( "image", image ).endObject();
		auto client = lg::ipc::Client::connect( lg::paths::ipcEndpoint(), std::chrono::seconds( 20 ) );
		auto reply  = client ? client->call( "debug.capture", params.str() ) : lg::Result<lg::json::Document>( std::unexpected( client.error() ) );
		if ( !reply )
		{
			std::println( stderr, "error: {}", reply.error().message );
			return 1;
		}
		const auto& result = reply->root()["result"];
		for ( const auto& [key, value] : result.members() )
		{
			if ( key != "image" )
			{
				std::println( "{}: {}", key, printable( value.isString() ? std::string( value.asString() ) : lg::json::serialize( value ) ) );
			}
		}
		if ( !image )
		{
			return 0;
		}
		if ( !result["image"].isObject() )
		{
			std::println( stderr, "error: no picture: the text was not read by OCR" );
			return 1;
		}
		std::ofstream( std::string( args[4] ), std::ios::binary ) << decodedBase64( result["image"]["png"].asString() );
		std::println( "image: {}", args[4] );
		return 0;
	}

	// lexiglancectl debug log [lines]: the end of the log, then its lines as they come.
	int debugLog( const Args& args )
	{
		auto client = lg::ipc::Client::connect( lg::paths::ipcEndpoint() );
		if ( !client )
		{
			std::println( stderr, "error: the daemon is not running ({})", client.error().message );
			return 1;
		}
		lg::json::Writer params;
		params.beginObject().field( "lines", args.size() == 2 ? toInt( args[1] ) : 50 ).endObject();
		if ( const auto reply = client->call( "debug.log", params.str() ) )
		{
			for ( const auto& line : reply->root()["result"]["lines"].items() )
			{
				std::println( "{}", printable( line.asString() ) );
			}
		}
		return follow( *client, "log" );
	}

	// lexiglancectl debug call <method> [json]: the answer as it is.
	int debugCall( const Args& args )
	{
		auto client = lg::ipc::Client::connect( lg::paths::ipcEndpoint(), std::chrono::seconds( 60 ) );
		auto reply  = client ? client->call( args[1], args.size() == 3 ? args[2] : std::string_view( "{}" ) ) : lg::Result<lg::json::Document>( std::unexpected( client.error() ) );
		if ( !reply )
		{
			std::println( stderr, "error: {}", reply.error().message );
			return 1;
		}
		std::println( "{}", printable( lg::json::serialize( reply->root()["result"] ) ) );
		return 0;
	}

	// lexiglancectl debug ...: developer mode's tools, all through the daemon's own pipeline.
	int debugCommand( const Args& args )
	{
		const std::string_view what = args.empty() ? std::string_view() : args.front();
		lg::json::Writer       params;
		if ( what == "capture" && ( args.size() == 3 || ( args.size() == 5 && args[3] == "--image" ) ) )
		{
			return debugCapture( args );
		}
		if ( what == "scan" && ( args.size() == 3 || ( args.size() == 4 && args[3] == "--sentence" ) ) )
		{
			params.beginObject().field( "x", toInt( args[1] ) ).field( "y", toInt( args[2] ) ).field( "sentence", args.size() == 4 ).endObject();
			return call( "debug.scan", params.take() );
		}
		if ( what == "lookup" && args.size() == 4 )
		{
			params.beginObject().field( "text", args[1] ).field( "x", toInt( args[2] ) ).field( "y", toInt( args[3] ) ).endObject();
			return call( "debug.lookup", params.take() );
		}
		if ( what == "wheel" && args.size() == 2 )
		{
			params.beginObject().field( "delta", toInt( args[1] ) ).endObject();
			return call( "debug.wheel", params.take() );
		}
		if ( what == "release" && args.size() == 1 )
		{
			return call( "debug.release" );
		}
		if ( what == "simulate" )
		{
			params.beginObject().key( "problems" ).beginArray();
			for ( const auto name : args | std::views::drop( 1 ) )
			{
				if ( name != "none" )
				{
					params.value( name );
				}
			}
			params.endArray().endObject();
			return call( "debug.simulate", params.take() );
		}
		if ( what == "log" && args.size() <= 2 )
		{
			return debugLog( args );
		}
		if ( what == "call" && ( args.size() == 2 || args.size() == 3 ) )
		{
			return debugCall( args );
		}
		usage();
		return 2;
	}

	// lexiglancectl report: the problem report of the settings application, without it: saved here, nothing sent.
	int reportCommand( const Args& args )
	{
		std::string           what;
		std::filesystem::path file;
		for ( std::size_t i = 0; i < args.size(); ++i )
		{
			if ( args[i] == "--what" && i + 1 < args.size() )
			{
				what = args[++i];
			}
			else if ( !args[i].starts_with( "--" ) && file.empty() )
			{
				file = std::string( args[i] );
			}
			else
			{
				usage();
				return 2;
			}
		}
		if ( file.empty() )
		{
			file = lg::report::fileName( std::chrono::system_clock::now() );
		}
		std::optional<lg::json::Document> status;
		std::optional<lg::json::Document> health;
		std::optional<lg::json::Document> dictionaries;
		if ( auto client = lg::ipc::Client::connect( lg::paths::ipcEndpoint(), std::chrono::seconds( 40 ) ) )
		{
			std::println( stderr, "Asking the daemon for its status and health report..." );
			const auto ask = [&]( std::string_view method, std::optional<lg::json::Document>& into ) {
				if ( auto reply = client->call( method ) )
				{
					into = std::move( *reply );
				}
			};
			ask( "status", status );
			ask( "health", health );
			ask( "dictionaries.list", dictionaries );
		}
		const lg::report::Input input{
			.what         = what,
			.program      = std::format( "lexiglancectl {} ({} build)", lg::version, lg::channel ),
			.status       = status ? &status->root()["result"] : nullptr,
			.health       = health ? &health->root()["result"] : nullptr,
			.dictionaries = dictionaries ? &dictionaries->root()["result"] : nullptr,
		};
		const auto parts = lg::report::parts( input );
		if ( auto saved = lg::report::save( file, parts ); !saved )
		{
			std::println( stderr, "error: {}", saved.error().message );
			return 1;
		}
		std::println( "Saved {} with:", file.string() );
		for ( const auto& part : parts )
		{
			std::println( "  {:<18} {}", part.name, part.title );
		}
		std::println( "\nNothing was sent anywhere. To report the problem, open this link, describe what happened and drag the zip into the issue:\n\n{}", lg::report::issueUrl( what, lg::report::summary( input ) ) );
		return 0;
	}

	// Lets a running daemon pick up dictionaries changed behind its back.
	void notifyReload( std::string_view method = "dictionaries.reload" )
	{
		if ( auto client = lg::ipc::Client::connect( lg::paths::ipcEndpoint() ) )
		{
			( void )client->call( method );
		}
	}

	bool confirmed( std::string_view question )
	{
		std::print( "{} [y/N] ", question );
		( void )std::fflush( stdout );
		std::string answer;
		return std::getline( std::cin, answer ) && ( answer == "y" || answer == "Y" || answer == "yes" );
	}

	std::shared_ptr<const lg::lookup::DictionarySet> loadSet()
	{
		const lg::dict::DictionaryStore store( lg::paths::dictionariesDir() );
		std::vector<lg::Error>          errors;
		auto                            dictionaries = store.loadAll( &errors );
		for ( const auto& error : errors )
		{
			std::println( stderr, "warning: {}", error.message );
		}

		std::vector<lg::lookup::LoadedDictionary> loaded;
		loaded.reserve( dictionaries.size() );
		for ( auto& dictionary : dictionaries )
		{
			auto styles = std::make_shared<const lg::dict::StyleSheet>( lg::dict::StyleSheet::parse( dictionary->styles() ) );
			auto name   = dictionary->info().title;
			dictionary->prefetchIndexes();
			loaded.push_back( { .dictionary = std::move( dictionary ), .styles = std::move( styles ), .name = std::move( name ) } );
		}
		return std::make_shared<const lg::lookup::DictionarySet>( std::move( loaded ) );
	}

	int importCommand( const Args& args )
	{
		const bool replace = std::ranges::find( args, std::string_view( "--replace" ) ) != args.end();
		if ( std::ranges::all_of( args, []( std::string_view arg ) { return arg.starts_with( "--" ); } ) || std::ranges::any_of( args, []( std::string_view arg ) { return arg.starts_with( "--" ) && arg != "--replace"; } ) )
		{
			usage();
			return 2;
		}
		const lg::dict::DictionaryStore store( lg::paths::dictionariesDir() );
		int                             failures = 0;

		for ( const std::string_view path : args )
		{
			if ( path.starts_with( "--" ) )
			{
				continue;
			}

			lg::dict::ImportOptions options;
			// Progress is redrawn in place, which only makes sense on a terminal.
			if ( terminal() )
			{
				options.on_progress = []( const lg::dict::ImportProgress& progress ) {
					if ( progress.total > 0 )
					{
						std::print( stderr, "\r  {} {}/{}   ", progress.stage, progress.done, progress.total );
					}
				};
			}

			const auto summary = store.install( std::filesystem::path( path ), options, replace );
			if ( terminal() )
			{
				std::print( stderr, "\r\033[K" );
			}
			if ( !summary )
			{
				std::println( stderr, "error: {}: {}", path, printable( summary.error().message.english ) );
				++failures;
				continue;
			}
			std::println(
					"{}: {} terms, {} meta, {} kanji, {} tags, {:.1f} MiB in {:.2f}s",
					printable( summary->title ),
					summary->terms,
					summary->meta,
					summary->kanji,
					summary->tags,
					static_cast<double>( summary->bytes ) / ( 1024.0 * 1024.0 ),
					summary->seconds
			);
		}
		notifyReload();
		return failures == 0 ? 0 : 1;
	}

	int listCommand()
	{
		const lg::dict::DictionaryStore store( lg::paths::dictionariesDir() );
		for ( const auto& dictionary : store.loadAll() )
		{
			const auto& info = dictionary->info();
			std::println(
					"{:<32} {:>8} terms {:>8} meta {:>6} kanji  {}",
					printable( info.title ),
					dictionary->terms().size(),
					dictionary->meta().size(),
					dictionary->kanji().size(),
					printable( info.revision )
			);
		}
		return 0;
	}

	int listLanguages()
	{
		const auto own = lg::lang::ownLanguages();
		for ( const lg::lang::Language* language : lg::lang::languages() )
		{
			const auto  mine   = std::ranges::find_if( own, [&]( const auto& file ) { return file.problem.empty() && file.code == language->code(); } );
			const char* origin = "built in";
			if ( mine != own.end() )
			{
				origin = lg::lang::builtIn( language->code() ) ? "added, in place of the built-in one" : "added";
			}
			std::println( "{:<16} {:<24} {}", language->code(), printable( language->name() ), origin );
		}
		for ( const auto& file : own )
		{
			if ( !file.problem.empty() )
			{
				std::println( "not used: {}: {}", printable( file.file.string() ), printable( file.problem.english ) );
			}
		}
		return 0;
	}

	int installLanguage( const std::filesystem::path& file, bool yes )
	{
		auto opened = lg::lang::addon::Addon::open( file );
		if ( !opened )
		{
			std::println( stderr, "error: {}: {}", file.string(), printable( opened.error().message.english ) );
			return 1;
		}
		const auto& contents = opened->contents();
		for ( const auto& [heading, text] : lg::lang::addon::describe( contents ) )
		{
			std::println( "{}:", heading );
			for ( const auto line : text.english | std::views::split( '\n' ) )
			{
				std::println( "  {}", printable( std::string_view( line ) ) );
			}
		}
		if ( contents.hasModels() )
		{
			std::println( "{}", lg::lang::addon::trust_models );
		}
		if ( !yes && !confirmed( "Install it?" ) )
		{
			std::println( "Nothing was installed." );
			return 1;
		}
		const auto dictionaries = opened->install();
		if ( !dictionaries )
		{
			std::println( stderr, "error: {}", printable( dictionaries.error().message.english ) );
			return 1;
		}
		int failures = 0;
		if ( !dictionaries->empty() )
		{
			const lg::dict::DictionaryStore store( lg::paths::dictionariesDir() );
			for ( const auto& dictionary : *dictionaries )
			{
				const auto summary = store.install( dictionary, {}, true );
				if ( !summary )
				{
					std::println( stderr, "error: {}", printable( summary.error().message.english ) );
					++failures;
				}
				std::error_code ec;
				std::filesystem::remove( dictionary, ec );
			}
		}
		notifyReload( "languages.reload" );
		std::println( "Installed {}.", printable( contents.name ) );
		if ( const auto config = lg::config::Config::load( lg::paths::configFile() ); config && std::ranges::contains( config->disabled_languages, contents.code ) )
		{
			std::println( "It is turned off in the settings (Scanning, Languages)." );
		}
		return failures == 0 ? 0 : 1;
	}

	int languageCommand( const Args& args )
	{
		Args       words;
		const auto given = [&]( std::string_view option ) { return std::ranges::contains( args, option ); };
		std::ranges::copy_if( args, std::back_inserter( words ), []( std::string_view arg ) { return !arg.starts_with( "--" ); } );
		const auto options = args.size() - words.size();
		const auto what    = words.empty() ? std::string_view() : words.front();
		if ( what == "list" && args.size() == 1 )
		{
			return listLanguages();
		}
		if ( what == "install" && words.size() == 2 && options == ( given( "--yes" ) ? 1U : 0U ) )
		{
			return installLanguage( std::string( words[1] ), given( "--yes" ) );
		}
		const bool removes = what == "remove" && words.size() == 2 && options == 0;
		const bool shares  = what == "export" && words.size() == 3 && options == ( given( "--models" ) ? 1U : 0U );
		if ( !removes && !shares )
		{
			usage();
			return 2;
		}
		// A file with a mistake may have no code to go by: its name does too.
		const auto all = lg::lang::ownLanguages();
		auto       own = std::ranges::find_if( all, [&]( const auto& file ) { return file.problem.empty() && file.code == words[1]; } );
		if ( own == all.end() )
		{
			own = std::ranges::find_if( all, [&]( const auto& file ) { return file.code == words[1] || file.file.stem() == words[1]; } );
		}
		if ( own == all.end() )
		{
			std::println( stderr, "error: {}", lg::lang::builtIn( words[1] ) ? "that language is built in: it can be turned off in the settings (Scanning, Languages)" : "there is no such language" );
			return 1;
		}
		if ( removes )
		{
			if ( const auto removed = lg::lang::addon::remove( *own ); !removed )
			{
				std::println( stderr, "error: {}", printable( removed.error().message.english ) );
				return 1;
			}
			notifyReload( "languages.reload" );
			return 0;
		}
		// Models that can be downloaded are left to be; those that came with it have to be in it.
		const lg::lang::Language* language    = lg::lang::findLanguage( own->code );
		const bool                recogniser  = given( "--models" ) || ( language != nullptr && language->ocrModels().bundled() );
		const bool                translation = given( "--models" ) || ( language != nullptr && language->translationModel().bundled() );
		if ( const auto shared = lg::lang::addon::share( *own, std::string( words[2] ), recogniser, translation ); !shared )
		{
			std::println( stderr, "error: {}", printable( shared.error().message.english ) );
			return 1;
		}
		std::println( "{}: dictionaries are not in it, only where to download them.", words[2] );
		return 0;
	}

	int removeCommand( const Args& args )
	{
		if ( args.empty() )
		{
			usage();
			return 2;
		}
		const lg::dict::DictionaryStore store( lg::paths::dictionariesDir() );
		if ( const auto removed = store.remove( args.front() ); !removed )
		{
			std::println( stderr, "error: {}", removed.error().message );
			return 1;
		}
		notifyReload();
		return 0;
	}

	void printResult( const lg::lookup::LookupResult& result )
	{
		const lg::dict::MarkupOptions markup{ .format = lg::dict::Markup::Plain };
		const auto&                   set = *result.dictionaries;

		for ( const auto& entry : result.terms )
		{
			std::print( "{} [{}]  matched \"{}\"", printable( entry.expression ), printable( entry.reading ), result.matchedText( entry.matched_length ) );
			if ( const auto inflection = result.inflectionText( entry ); !inflection.empty() )
			{
				std::print( "  ({})", printable( inflection ) );
			}
			std::println( "" );

			for ( const auto& frequency : entry.frequencies )
			{
				std::println( "    freq {}: {}", printable( set[frequency.dictionary].name ), frequency.display.empty() ? std::to_string( frequency.value ) : printable( frequency.display ) );
			}
			for ( const auto& definition : entry.definitions )
			{
				const auto& dictionary = *set[definition.dictionary].dictionary;
				const auto& term       = dictionary.terms()[definition.term];
				std::println( "    {} [{}]", printable( set[definition.dictionary].name ), printable( dictionary.string( term.definition_tags ) ) );
				for ( const auto& gloss : dictionary.glossary( term ) )
				{
					std::string text;
					lg::dict::renderGlossary( text, gloss.kind, dictionary.string( gloss.data ), markup );
					std::println( "      - {}", printable( text, true ) );
				}
			}
		}
		for ( const auto& kanji : result.kanji )
		{
			const auto& dictionary = *set[kanji.dictionary].dictionary;
			std::println(
					"kanji {}  on: {}  kun: {}",
					printable( dictionary.string( kanji.record->character ) ),
					printable( dictionary.string( kanji.record->onyomi ) ),
					printable( dictionary.string( kanji.record->kunyomi ) )
			);
		}
		std::println( "{} terms in {} us", result.terms.size(), std::chrono::duration_cast<std::chrono::microseconds>( result.elapsed ).count() );
	}

	int lookupCommand( const Args& args, bool bench )
	{
		if ( args.empty() )
		{
			usage();
			return 2;
		}

		const auto             set = loadSet();
		lg::lookup::Translator translator;

		if ( !bench )
		{
			printResult( translator.lookup( set, args.front() ) );
			return 0;
		}

		int iterations = 10000;
		if ( args.size() > 1 )
		{
			const std::string_view count = args[1];
			const auto [end, error]      = std::from_chars( count.data(), count.data() + count.size(), iterations );
			if ( error != std::errc{} || end != count.data() + count.size() || iterations <= 0 )
			{
				std::println( stderr, "lexiglancectl: {} is not a number of lookups", count );
				return 2;
			}
		}
		( void )translator.lookup( set, args.front() );

		const auto  started = std::chrono::steady_clock::now();
		std::size_t results = 0;
		for ( int i = 0; i < iterations; ++i )
		{
			results += translator.lookup( set, args.front() ).terms.size();
		}
		const auto elapsed = std::chrono::duration<double, std::micro>( std::chrono::steady_clock::now() - started ).count();
		std::println( "{} lookups, {:.2f} us per lookup ({} results each)", iterations, elapsed / iterations, results / static_cast<std::size_t>( iterations ) );
		return 0;
	}

	// Binary netpbm (P6, 8 or 16 bits); anything converts to it with `magick input.png output.ppm`.
	std::optional<lg::ocr::Image> readPpm( const std::string& path )
	{
		std::ifstream in( path, std::ios::binary );
		std::string   magic;
		int           width   = 0;
		int           height  = 0;
		int           maximum = 0;
		in >> magic >> width >> height >> maximum;
		in.get();
		if ( !in || magic != "P6" || maximum <= 0 || maximum > 65535 || width <= 0 || height <= 0 )
		{
			return std::nullopt;
		}
		const std::size_t         samples = static_cast<std::size_t>( width ) * static_cast<std::size_t>( height ) * 3;
		const std::size_t         bytes   = maximum > 255 ? 2 : 1;
		std::vector<std::uint8_t> raw( samples * bytes );
		in.read( reinterpret_cast<char*>( raw.data() ), static_cast<std::streamsize>( raw.size() ) );
		if ( !in )
		{
			return std::nullopt;
		}
		lg::ocr::Image image{ .width = width, .height = height, .rgb = std::vector<std::uint8_t>( samples ) };
		const auto     top = static_cast<unsigned>( maximum );
		for ( std::size_t i = 0; i < samples; ++i )
		{
			const unsigned value = bytes == 2 ? ( static_cast<unsigned>( raw[2 * i] ) << 8U ) | raw[( 2 * i ) + 1] : raw[i];
			image.rgb[i]         = static_cast<std::uint8_t>( ( ( std::min( value, top ) * 255U ) + ( top / 2 ) ) / top );
		}
		return image;
	}

	int translateCommand( const Args& args )
	{
		std::string      text;
		std::string_view code;
		for ( std::size_t i = 0; i < args.size(); ++i )
		{
			if ( args[i] == "--language" )
			{
				if ( i + 1 == args.size() )
				{
					usage();
					return 2;
				}
				code = args[++i];
				continue;
			}
			text.append( text.empty() ? "" : " " ).append( args[i] );
		}
		if ( text.empty() )
		{
			usage();
			return 2;
		}
		const lg::lang::Language* language = code.empty() ? lg::lang::translationLanguage( text ) : lg::lang::findLanguage( code );
		if ( language == nullptr || language->translationModel().empty() )
		{
			std::println( stderr, "error: no translation model for {}", code.empty() ? std::string( "the language of this text" ) : std::string( code ) );
			return 1;
		}
		const auto settings = lg::config::Config::load( lg::paths::configFile() );
		// A language model is the daemon's to run.
		if ( settings && settings->translation.engine != "models" )
		{
			lg::json::Writer params;
			params.beginObject().field( "text", text ).field( "language", language->code() ).endObject();
			auto       client = lg::ipc::Client::connect( lg::paths::ipcEndpoint(), std::chrono::seconds( 70 ) );
			const auto reply  = client ? client->call( "translate", params.str() ) : lg::Result<lg::json::Document>( std::unexpected( client.error() ) );
			if ( !reply )
			{
				std::println( stderr, "error: {}", reply.error().message );
				return 1;
			}
			std::println( "{}", printable( reply->root()["result"]["translation"].asString() ) );
			return 0;
		}
		// The precision the settings ask for of this language, or the other one when only that is downloaded.
		const auto wanted    = lg::translate::precisionNamed( settings ? settings->translation.modelFor( language->code() ) : std::string_view() );
		const auto directory = lg::paths::translationDir() / lg::translate::inUse( *language, lg::paths::translationDir() ).directory();
		auto       model     = lg::translate::Model::load( directory, lg::translate::downloaded( directory, wanted ).value_or( wanted ), lg::paths::onnxRuntimeDir(), 4 );
		if ( !model )
		{
			std::println( stderr, "error: {} (download it in the settings application: Translation page)", model.error().message );
			return 1;
		}
		const auto started    = std::chrono::steady_clock::now();
		auto       translated = ( *model )->translate( text );
		if ( !translated )
		{
			std::println( stderr, "error: {}", translated.error().message );
			return 1;
		}
		std::println( "{}", *translated );
		std::println( stderr, "({}, {} ms)", language->name(), std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - started ).count() );
		return 0;
	}

	bool isRoot()
	{
#ifdef _WIN32
		return false;
#else
		return ::geteuid() == 0;
#endif
	}

	// Takes Lexiglance off this computer: its programs (by the package manager, or the Windows uninstaller), its
	// autostart and menu entries, and unless --keep-data the settings, dictionaries and downloaded models.
	int uninstallCommand( const Args& args )
	{
		namespace un   = lg::uninstall;
		bool keep_data = false;
		bool yes       = false;
		for ( const std::string_view arg : args )
		{
			if ( arg == "--keep-data" )
			{
				keep_data = true;
			}
			else if ( arg == "--yes" || arg == "-y" )
			{
				yes = true;
			}
			else
			{
				usage();
				return 2;
			}
		}
		const auto places = un::Places::current();
		const auto plan   = un::plan( places, keep_data );
		if ( plan.kind == un::Kind::WindowsSetup )
		{
			// Its own uninstaller does all of it, and asks unless --yes.
			std::vector<std::string> options;
			if ( yes )
			{
				options.emplace_back( "/S" );
			}
			if ( keep_data )
			{
				options.emplace_back( "/KEEPDATA" );
			}
			if ( !lg::process::startDetached( plan.where, options ) )
			{
				std::println( stderr, "error: cannot start {}", plan.where.string() );
				return 1;
			}
			std::println( "{} is uninstalling Lexiglance", plan.where.string() );
			return 0;
		}
		if ( plan.kind == un::Kind::WindowsPortable )
		{
			std::println( stderr, "error: a portable copy is uninstalled from the settings application (Overview, Uninstall), which removes its folder once it has ended" );
			return 1;
		}

		std::println( "This removes:" );
		for ( const auto& line : un::describe( plan ) )
		{
			std::println( "  - {}", line );
		}
		if ( !yes && !confirmed( "Uninstall Lexiglance?" ) )
		{
			std::println( "Nothing was removed." );
			return 1;
		}

		// First what takes root, which can be refused with nothing changed yet: the package, or programs in a prefix
		// this user cannot change.
		std::vector<std::string>           root_command = plan.package;
		std::vector<std::filesystem::path> own          = plan.programs;
		if ( root_command.empty() && std::ranges::any_of( own, un::needsRoot ) )
		{
			root_command = { "rm", "-rf", "--" };
			std::ranges::transform( own, std::back_inserter( root_command ), []( const std::filesystem::path& path ) { return path.string(); } );
			own.clear();
		}
		if ( !root_command.empty() )
		{
			if ( !isRoot() )
			{
				root_command.insert( root_command.begin(), "sudo" );
			}
			const auto  program = lg::process::findProgram( root_command.front() );
			std::string shown;
			for ( const std::string& part : root_command )
			{
				shown.append( shown.empty() ? "" : " " ).append( part );
			}
			if ( program.empty() )
			{
				std::println( stderr, "error: {} is not installed; run as root: {}", root_command.front(), shown );
				return 1;
			}
			std::println( "{}", shown );
			const std::span<const std::string> arguments( root_command.begin() + 1, root_command.end() );
			if ( const int code = lg::process::run( program, arguments, false ); code != 0 )
			{
				std::println( stderr, "error: {} failed (exit code {}); nothing else was removed", root_command.front(), code );
				return 1;
			}
		}

		un::stopPrograms( places, std::chrono::seconds( 3 ) );
		std::vector<std::filesystem::path> rest = own;
		rest.insert( rest.end(), plan.integration.begin(), plan.integration.end() );
		rest.insert( rest.end(), plan.data.begin(), plan.data.end() );
		const auto failures = un::remove( rest );
		for ( const std::string& failure : failures )
		{
			std::println( stderr, "error: cannot remove {}", failure );
		}
		if ( plan.kind == un::Kind::BuildTree )
		{
			std::println( "The build in {} stays: delete it yourself if it should go too.", plan.where.string() );
		}
		std::println( "{}", failures.empty() ? "Lexiglance was uninstalled." : "Lexiglance was uninstalled, except for the above." );
		return failures.empty() ? 0 : 1;
	}

	int ocrCommand( const Args& args )
	{
		if ( args.empty() )
		{
			usage();
			return 2;
		}
		const auto image = readPpm( std::string( args.front() ) );
		if ( !image )
		{
			std::println( stderr, "error: expected a binary PPM image (magick input.png output.ppm)" );
			return 1;
		}
		auto ocr = lg::ocr::PaddleOcr::load( lg::paths::ocrDir() / "paddle", lg::paths::onnxRuntimeDir(), 4 );
		if ( !ocr )
		{
			std::println( stderr, "error: {}", ocr.error().message );
			return 1;
		}

		const auto started = std::chrono::steady_clock::now();
		const auto boxes   = ( *ocr )->detect( *image );
		const auto found   = std::chrono::steady_clock::now();
		std::println( "{} text boxes in {} ms", boxes.size(), std::chrono::duration_cast<std::chrono::milliseconds>( found - started ).count() );
		for ( const auto& box : boxes )
		{
			const auto  begin = std::chrono::steady_clock::now();
			const auto  line  = ( *ocr )->recognize( *image, box );
			std::string text;
			std::string positions;
			for ( const auto& c : line.characters )
			{
				text.append( c.text );
				positions.append( std::format( " {}[{:.0f}-{:.0f} {:.2f}]", c.text, c.from, c.to, c.confidence ) );
			}
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - begin ).count();
			std::println( "{},{} {}x{} score {:.2f}{} ({} ms): {}", box.inner_x, box.inner_y, box.inner_width, box.inner_height, box.score, line.vertical ? " vertical" : "", ms, text );
			std::println( "   {}", positions );
		}
		return 0;
	}

	int run( std::span<char*> argv )
	{
		if ( argv.size() < 2 )
		{
			usage();
			return 2;
		}

		const std::string_view command = argv[1];
		const Args             args( argv.begin() + 2, argv.end() );
		if ( command == "--help" || command == "-h" || command == "help" )
		{
			usage();
			return 0;
		}
		// How many arguments each command takes (import, translate and uninstall check theirs themselves).
		constexpr std::array<std::tuple<std::string_view, std::size_t, std::size_t>, 15> counts{ {
				{ "list", 0, 0 },
				{ "trace", 0, 0 },
				{ "status", 0, 0 },
				{ "health", 0, 0 },
				{ "pause", 0, 0 },
				{ "resume", 0, 0 },
				{ "reload", 0, 0 },
				{ "hide", 0, 0 },
				{ "quit", 0, 0 },
				{ "stats", 0, 1 },
				{ "show", 0, 1 },
				{ "remove", 1, 1 },
				{ "lookup", 1, 1 },
				{ "bench", 1, 2 },
				{ "ocr", 1, 1 },
		} };
		for ( const auto& [name, least, most] : counts )
		{
			if ( name == command && ( args.size() < least || args.size() > most ) )
			{
				usage();
				return 2;
			}
		}

		if ( command == "import" )
		{
			return importCommand( args );
		}
		if ( command == "list" )
		{
			return listCommand();
		}
		if ( command == "remove" )
		{
			return removeCommand( args );
		}
		if ( command == "language" )
		{
			return languageCommand( args );
		}
		if ( command == "lookup" || command == "bench" )
		{
			return lookupCommand( args, command == "bench" );
		}
		if ( command == "ocr" )
		{
			return ocrCommand( args );
		}
		if ( command == "translate" )
		{
			return translateCommand( args );
		}
		if ( command == "uninstall" )
		{
			return uninstallCommand( args );
		}
		if ( command == "status" )
		{
			return call( "status" );
		}
		if ( command == "health" )
		{
			return healthCommand();
		}
		if ( command == "trace" )
		{
			return traceCommand();
		}
		if ( command == "debug" )
		{
			return debugCommand( args );
		}
		if ( command == "report" )
		{
			return reportCommand( args );
		}
		if ( command == "stats" )
		{
			if ( args.empty() )
			{
				return call( "stats" );
			}
			if ( args.front() == "reset" )
			{
				return call( "stats.reset" );
			}
			usage();
			return 2;
		}
		if ( command == "pause" || command == "resume" )
		{
			return call( "scan.pause", command == "pause" ? R"({"paused":true})" : R"({"paused":false})" );
		}
		if ( command == "reload" )
		{
			return call( "dictionaries.reload" );
		}
		if ( command == "hide" )
		{
			return call( "popup.hide" );
		}
		// Asked over its pipe, the daemon ends also where it could not be ended from here (on Windows one running as
		// administrator, which the setup stops this way before replacing it). Bounded, so that a daemon that does not
		// answer keeps no setup waiting.
		if ( command == "quit" )
		{
			return call( "shutdown", "{}", std::chrono::seconds( 5 ) );
		}
		if ( command == "show" )
		{
			// Without a text the daemon shows a word the dictionaries have.
			lg::json::Writer params;
			params.beginObject().field( "text", args.empty() ? std::string_view() : args.front() ).endObject();
			return call( "popup.show", params.take() );
		}
		usage();
		return 2;
	}

} // namespace

int main( int argc, char** argv )
{
	lexiglance::process::forgetForeignAppImage();
	try
	{
		return run( std::span<char*>( argv, static_cast<std::size_t>( argc ) ) );
	}
	catch ( const std::exception& e )
	{
		( void )std::fputs( "fatal: ", stderr );
		( void )std::fputs( e.what(), stderr );
		( void )std::fputs( "\n", stderr );
	}
	catch ( ... )
	{
		( void )std::fputs( "fatal: unknown error\n", stderr );
	}
	return 1;
}
