#ifndef LEXIGLANCE_NET_HTTP_H
#define LEXIGLANCE_NET_HTTP_H

#include <lexiglance/core/Error.h>

#include <chrono>
#include <functional>
#include <string>
#include <string_view>

namespace lexiglance::net
{

	struct Request
	{
		std::string url;
		// Sent as a POST when not empty, and then only to this address: redirects are not followed.
		std::string               body;
		std::string               content_type = "application/json";
		std::chrono::milliseconds timeout{ 10000 };
		// Sent as "Authorization: Bearer" when not empty.
		std::string bearer;
		// Asked several times a second; the request ends with an error once it says so.
		std::function<bool()> given_up;
		// Never through the proxy of the environment (http_proxy), which is for addresses on the internet.
		bool direct = false;
	};

	struct Response
	{
		long        status = 0;
		std::string body;
		std::string content_type;
	};

	// Blocking; worker threads only.
	[[nodiscard]] Result<Response> fetch( const Request& request );

	[[nodiscard]] std::string urlEncode( std::string_view text );

} // namespace lexiglance::net

#endif // LEXIGLANCE_NET_HTTP_H
