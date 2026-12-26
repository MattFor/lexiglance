#include <lexiglance/net/Http.h>

#include <lexiglance/core/Process.h>
#include <lexiglance/core/Version.h>

#include <format>
#include <iterator>
#include <memory>
#include <string>
#include <filesystem>

#ifdef LEXIGLANCE_HAVE_CURL
	#include <curl/curl.h>
#endif

namespace lexiglance::net
{

#ifdef LEXIGLANCE_HAVE_CURL

	namespace
	{

		struct Global
		{
			Global()
			{
				curl_global_init( CURL_GLOBAL_DEFAULT );
			}
			~Global()
			{
				curl_global_cleanup();
			}

			Global( const Global& )            = delete;
			Global& operator=( const Global& ) = delete;
			Global( Global&& )                 = delete;
			Global& operator=( Global&& )      = delete;
		};

		struct EasyDeleter
		{
			void operator()( CURL* handle ) const noexcept
			{
				curl_easy_cleanup( handle );
			}
		};

		struct ListDeleter
		{
			void operator()( curl_slist* list ) const noexcept
			{
				curl_slist_free_all( list );
			}
		};

		// The only variadic call; every option goes through here.
		template <typename T>
		void set( CURL* handle, CURLoption option, T value )
		{
			curl_easy_setopt( handle, option, value ); // NOLINT(cppcoreguidelines-pro-type-vararg): libcurl's C API
		}

		constexpr std::size_t max_body = 64U << 20U;

		// Older libcurl caps only the announced size, not the decompressed body.
		std::size_t append( char* data, std::size_t size, std::size_t count, void* target )
		{
			auto& body = *static_cast<std::string*>( target );
			if ( size * count > max_body - body.size() )
			{
				return 0;
			}
			body.append( data, size * count );
			return size * count;
		}

		int progress( void* given_up, curl_off_t /*total*/, curl_off_t /*received*/, curl_off_t /*to_send*/, curl_off_t /*sent*/ )
		{
			return ( *static_cast<const std::function<bool()>*>( given_up ) )() ? 1 : 0;
		}

	#ifdef _WIN32
		// OpenSSL's libcurl (the one MinGW ships) looks for a CA bundle under the MSYS2 tree. An installed copy has
		// none of that, and CURLSSLOPT_NATIVE_CA still fails to verify hosts such as JapanesePod101's CDN. The
		// installer puts curl-ca-bundle.crt next to the programs; point libcurl at it.
		const std::string& caBundle()
		{
			static const std::string path = [] {
				const auto      next_to = process::executable().parent_path() / "curl-ca-bundle.crt";
				std::error_code ec;
				return std::filesystem::is_regular_file( next_to, ec ) ? next_to.string() : std::string();
			}();
			return path;
		}
	#elifdef __linux__
		// The AppImage bundles Ubuntu's libcurl, which only knows Debian's CA bundle and fails where there is none.
		const std::string& caBundle()
		{
			static const std::string path = [] {
				std::error_code ec;
				if ( std::filesystem::exists( "/etc/ssl/certs/ca-certificates.crt", ec ) )
				{
					return std::string();
				}
				for ( const char* bundle : { "/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/ca-bundle.pem", "/etc/ssl/cert.pem" } )
				{
					if ( std::filesystem::is_regular_file( bundle, ec ) )
					{
						return std::string( bundle );
					}
				}
				return std::string();
			}();
			return path;
		}
	#endif

	} // namespace

	Result<Response> fetch( const Request& request )
	{
		static const Global global;

		const std::unique_ptr<CURL, EasyDeleter> handle( curl_easy_init() );
		if ( !handle )
		{
			return fail( "cannot initialise libcurl" );
		}
		CURL* const       curl       = handle.get();
		const std::string user_agent = std::format( "Lexiglance/{}", version );
		const auto        timeout    = static_cast<long>( request.timeout.count() );

		Response response;
		set( curl, CURLOPT_URL, request.url.c_str() );
		set( curl, CURLOPT_USERAGENT, user_agent.c_str() );
		// What is posted (words for a card, a sentence to translate) and its key go to the address they are meant for.
		set( curl, CURLOPT_FOLLOWLOCATION, request.body.empty() ? 1L : 0L );
		set( curl, CURLOPT_MAXREDIRS, 5L );
		// Only the web, also after redirects: no file://, scp:// or other schemes from a server or a dictionary.
	#if LIBCURL_VERSION_NUM >= 0x075500
		set( curl, CURLOPT_PROTOCOLS_STR, "http,https" );
		set( curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https" );
	#else
		set( curl, CURLOPT_PROTOCOLS, static_cast<long>( CURLPROTO_HTTP | CURLPROTO_HTTPS ) );
		set( curl, CURLOPT_REDIR_PROTOCOLS, static_cast<long>( CURLPROTO_HTTP | CURLPROTO_HTTPS ) );
	#endif
		set( curl, CURLOPT_NOSIGNAL, 1L );
	#if defined( _WIN32 ) || defined( __linux__ )
		if ( const std::string& ca = caBundle(); !ca.empty() )
		{
			set( curl, CURLOPT_CAINFO, ca.c_str() );
		}
	#endif
		set( curl, CURLOPT_TIMEOUT_MS, timeout );
		set( curl, CURLOPT_CONNECTTIMEOUT_MS, std::min( timeout, 5000L ) );
		set( curl, CURLOPT_ACCEPT_ENCODING, "" );
		set( curl, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>( max_body ) );
		set( curl, CURLOPT_WRITEFUNCTION, &append );
		set( curl, CURLOPT_WRITEDATA, static_cast<void*>( &response.body ) );

		std::unique_ptr<curl_slist, ListDeleter> headers;
		const std::string                        content_type = "Content-Type: " + request.content_type;
		if ( !request.body.empty() )
		{
			headers.reset( curl_slist_append( nullptr, content_type.c_str() ) );
			set( curl, CURLOPT_HTTPHEADER, headers.get() );
			set( curl, CURLOPT_POSTFIELDS, request.body.c_str() );
			set( curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>( request.body.size() ) );
		}

		if ( !request.bearer.empty() )
		{
			set( curl, CURLOPT_HTTPAUTH, CURLAUTH_BEARER );
			set( curl, CURLOPT_XOAUTH2_BEARER, request.bearer.c_str() );
		}
		if ( request.direct )
		{
			set( curl, CURLOPT_PROXY, "" );
		}
		if ( request.given_up )
		{
			set( curl, CURLOPT_XFERINFOFUNCTION, &progress );
			set( curl, CURLOPT_XFERINFODATA, static_cast<void*>( const_cast<std::function<bool()>*>( &request.given_up ) ) );
			set( curl, CURLOPT_NOPROGRESS, 0L );
		}

		if ( const CURLcode code = curl_easy_perform( curl ); code != CURLE_OK )
		{
			return fail( "{}", curl_easy_strerror( code ) );
		}
		( void )curl_easy_getinfo( curl, CURLINFO_RESPONSE_CODE, &response.status ); // NOLINT(cppcoreguidelines-pro-type-vararg)
		char* type = nullptr;
		if ( curl_easy_getinfo( curl, CURLINFO_CONTENT_TYPE, &type ) == CURLE_OK && type != nullptr ) // NOLINT(cppcoreguidelines-pro-type-vararg)
		{
			response.content_type = type;
		}
		return response;
	}

#else

	Result<Response> fetch( const Request& /*request*/ )
	{
		return fail( "Lexiglance was built without libcurl" );
	}

#endif

	std::string urlEncode( std::string_view text )
	{
		std::string out;
		out.reserve( text.size() * 3 );
		for ( const char c : text )
		{
			const auto byte = static_cast<unsigned char>( c );
			if ( ( byte >= 'A' && byte <= 'Z' ) || ( byte >= 'a' && byte <= 'z' ) || ( byte >= '0' && byte <= '9' ) || c == '-' || c == '_' || c == '.' || c == '~' )
			{
				out.push_back( c );
			}
			else
			{
				std::format_to( std::back_inserter( out ), "%{:02X}", byte );
			}
		}
		return out;
	}

} // namespace lexiglance::net
