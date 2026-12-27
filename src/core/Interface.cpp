#include <lexiglance/core/Interface.h>

#include "InterfaceFiles.h"

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Log.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Text.h>
#include <lexiglance/core/Zip.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <system_error>

#ifdef _WIN32
	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#include <windows.h>
#elifdef __APPLE__
	#include <CoreFoundation/CoreFoundation.h>
#endif

namespace lexiglance::text
{

	namespace
	{

		// The largest built-in file has a few hundred KB.
		constexpr std::uintmax_t max_file_size = 4U << 20U;
		constexpr std::size_t    max_name_size = 64;

		std::string lower( std::string_view text )
		{
			std::string out( text );
			std::ranges::transform( out, out.begin(), []( char c ) { return c >= 'A' && c <= 'Z' ? static_cast<char>( c - 'A' + 'a' ) : c; } );
			return out;
		}

		bool isCode( std::string_view code )
		{
			return code.size() >= 2 && code.size() <= 20 && std::ranges::all_of( lower( code ), []( char c ) { return ( c >= 'a' && c <= 'z' ) || ( c >= '0' && c <= '9' ) || c == '-'; } );
		}

		std::filesystem::path ownFolder()
		{
			return paths::configDir() / "interface";
		}

		// A file of the user's; nothing when it is missing or not such a file.
		std::optional<json::Document> ownFile( const std::filesystem::path& file )
		{
			std::error_code ec;
			if ( const auto size = std::filesystem::file_size( file, ec ); ec || size > max_file_size )
			{
				return std::nullopt;
			}
			std::ifstream in( file, std::ios::binary );
			auto          document = json::Document::parse( std::string( std::istreambuf_iterator<char>( in ), {} ) );
			if ( !document || !document->root()["texts"].isObject() )
			{
				log::warn( "{} is not a translation of the interface{}", file.string(), document ? "" : ": " + document.error().message.english );
				return std::nullopt;
			}
			return std::move( *document );
		}

		std::string nameIn( const json::Document& document, std::string_view key, std::string_view otherwise )
		{
			const auto name = document.root()[key].asString();
			return std::string( name.empty() || name.size() > max_name_size ? otherwise : name );
		}

		// Takes the translations that can stand for their English text. They are by their text, or an array in the order of
		// `english`.
		void take( Texts& texts, const json::Value& translations, std::string_view code, std::span<const json::Value> english = {} )
		{
			std::size_t refused = 0;
			const auto  one     = [&]( std::string_view text, std::string_view translation ) {
				if ( fits( text, translation ) )
				{
					texts.insert_or_assign( std::string( text ), std::string( translation ) );
				}
				else
				{
					++refused;
				}
			};
			for ( const json::Member& text : translations.members() )
			{
				one( text.key, text.value.asString() );
			}
			for ( std::size_t i = 0; i < std::min( english.size(), translations.items().size() ); ++i )
			{
				one( english[i].asString(), translations[i].asString() );
			}
			if ( refused > 0 )
			{
				log::warn( "interface language {}: {} translations left out, whose placeholders or tags are not the English text's", code, refused );
			}
		}

		// The languages the user wants programs in, most wanted first.
		std::vector<std::string> systemLanguages()
		{
			std::vector<std::string> wanted;
#ifdef _WIN32
			ULONG count = 0;
			ULONG size  = 0;
			if ( GetUserPreferredUILanguages( MUI_LANGUAGE_NAME, &count, nullptr, &size ) != 0 && size > 0 )
			{
				std::wstring names( size, L'\0' );
				if ( GetUserPreferredUILanguages( MUI_LANGUAGE_NAME, &count, names.data(), &size ) != 0 )
				{
					// Each ends with a NUL, the list with one more; the names are ASCII.
					for ( std::size_t from = 0; from < names.size() && names[from] != L'\0'; from = names.find( L'\0', from ) + 1 )
					{
						auto& name = wanted.emplace_back();
						std::ranges::transform( names.substr( from, names.find( L'\0', from ) - from ), std::back_inserter( name ), []( wchar_t c ) { return static_cast<char>( c ); } );
					}
				}
			}
#elifdef __APPLE__
			if ( CFArrayRef names = CFLocaleCopyPreferredLanguages(); names != nullptr )
			{
				for ( CFIndex i = 0; i < CFArrayGetCount( names ); ++i )
				{
					char name[64]{};
					if ( CFStringGetCString( static_cast<CFStringRef>( CFArrayGetValueAtIndex( names, i ) ), name, sizeof( name ), kCFStringEncodingUTF8 ) != 0 )
					{
						wanted.emplace_back( name );
					}
				}
				CFRelease( names );
			}
#else
			const auto variable = []( const char* name ) {
				const char* value = std::getenv( name );
				return std::string( value != nullptr ? value : "" );
			};
			std::string locale;
			for ( const char* name : { "LC_ALL", "LC_MESSAGES", "LANG" } )
			{
				if ( locale = variable( name ); !locale.empty() )
				{
					break;
				}
			}
			// A service manager may start the daemon without the session's variables.
			for ( const char* file : { "/etc/locale.conf", "/etc/default/locale" } )
			{
				std::ifstream in( file );
				for ( std::string line; locale.empty() && std::getline( in, line ); )
				{
					if ( line.starts_with( "LANG=" ) )
					{
						locale = line.substr( 5 );
						std::erase( locale, '"' );
					}
				}
			}
			// As for gettext, LANGUAGE counts only where a language is set at all.
			if ( !locale.empty() && locale != "POSIX" && locale != "C" && !locale.starts_with( "C." ) )
			{
				const std::string list = variable( "LANGUAGE" );
				for ( std::size_t from = 0; from < list.size(); )
				{
					const auto end = std::min( list.find( ':', from ), list.size() );
					wanted.push_back( list.substr( from, end - from ) );
					from = end + 1;
				}
				wanted.push_back( std::move( locale ) );
			}
#endif
			return wanted;
		}

		// "pt_BR.UTF-8" -> "pt-br", with the codes of the files for languages that have several.
		std::string normalized( std::string_view locale )
		{
			std::string tag = lower( locale.substr( 0, locale.find_first_of( ".@" ) ) );
			std::ranges::replace( tag, '_', '-' );
			const std::string primary = tag.substr( 0, tag.find( '-' ) );
			const std::string rest    = tag.substr( primary.size() );
			if ( primary == "zh" )
			{
				const bool traditional = rest.contains( "hant" ) || ( !rest.contains( "hans" ) && ( rest.ends_with( "-tw" ) || rest.ends_with( "-hk" ) || rest.ends_with( "-mo" ) ) );
				return traditional ? "zh-hant" : "zh-hans";
			}
			if ( primary == "nb" || primary == "nn" )
			{
				return "no";
			}
			if ( primary == "tl" )
			{
				return "fil";
			}
			if ( primary == "iw" )
			{
				return "he";
			}
			return primary == "in" ? "id" : tag;
		}

	} // namespace

	std::vector<Language> languages()
	{
		std::vector<Language> all;
		all.reserve( builtin_languages.size() + 1 );
		for ( const BuiltinLanguage& language : builtin_languages )
		{
			all.push_back( { .code = std::string( language.code ), .name = std::string( language.name ), .english = std::string( language.english ) } );
		}
		std::error_code ec;
		for ( std::filesystem::directory_iterator it( ownFolder(), ec ), end; !ec && it != end; it.increment( ec ) )
		{
			const std::string code = it->path().stem().string();
			if ( it->path().extension() != ".json" || !isCode( code ) || code == "en" || std::ranges::contains( all, code, &Language::code ) )
			{
				continue;
			}
			if ( const auto document = ownFile( it->path() ) )
			{
				all.push_back( { .code = code, .name = nameIn( *document, "name", code ), .english = nameIn( *document, "english", code ) } );
			}
		}
		std::ranges::sort( all, {}, &Language::code );
		all.insert( all.begin(), { .code = "en", .name = "English", .english = "English" } );
		return all;
	}

	std::string match( std::span<const std::string> wanted, std::span<const Language> available )
	{
		for ( const std::string& locale : wanted )
		{
			for ( std::string tag = normalized( locale ); !tag.empty(); tag.resize( tag.contains( '-' ) ? tag.rfind( '-' ) : 0 ) )
			{
				if ( const auto it = std::ranges::find_if( available, [&]( const Language& language ) { return lower( language.code ) == tag; } ); it != available.end() )
				{
					return it->code;
				}
			}
		}
		return "en";
	}

	std::string resolve( std::string_view setting )
	{
		const auto available = languages();
		if ( !setting.empty() )
		{
			return std::ranges::contains( available, setting, &Language::code ) ? std::string( setting ) : "en";
		}
		return match( systemLanguages(), available );
	}

	std::string use( std::string_view setting )
	{
		const std::string code = resolve( setting );
		Texts             texts;
		if ( code != "en" )
		{
			const auto files = ZipArchive::of( builtin_files, "the interface's languages" );
			const auto read  = [&]( const std::string& name ) -> std::optional<json::Document> {
				const auto* entry = files ? files->find( name ) : nullptr;
				const auto  text  = entry != nullptr ? files->read( *entry ) : std::string();
				auto        file  = json::Document::parse( text ? *text : std::string() );
				return file ? std::optional( std::move( *file ) ) : std::nullopt;
			};
			const auto english = read( "en.json" );
			// What pt-BR lacks, pt may have.
			for ( const std::string& part : { code.substr( 0, code.find( '-' ) ), code } )
			{
				if ( const auto builtin = read( part + ".json" ) )
				{
					take( texts, builtin->root()["texts"], part, english ? english->root()["texts"].items() : std::span<const json::Value>() );
				}
				if ( const auto own = ownFile( ownFolder() / ( part + ".json" ) ) )
				{
					take( texts, own->root()["texts"], part );
				}
				if ( part == code )
				{
					break;
				}
			}
		}
		setTexts( std::move( texts ) );
		return code;
	}

} // namespace lexiglance::text
