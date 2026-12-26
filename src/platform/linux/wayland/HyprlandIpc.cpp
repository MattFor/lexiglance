#include "HyprlandIpc.h"

#include <lexiglance/core/Json.h>
#include <lexiglance/ipc/Socket.h>

#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace lexiglance::platform::hyprland
{

	namespace
	{

		// $XDG_RUNTIME_DIR/hypr/<instance>, or /tmp/hypr/<instance> before Hyprland 0.40.
		std::string socketPath( std::string_view name )
		{
			const char* instance = std::getenv( "HYPRLAND_INSTANCE_SIGNATURE" );
			if ( instance == nullptr || *instance == '\0' )
			{
				return {};
			}
			const char*           runtime = std::getenv( "XDG_RUNTIME_DIR" );
			std::filesystem::path dir     = std::filesystem::path( runtime != nullptr ? runtime : "/tmp" ) / "hypr" / instance;
			std::error_code       error;
			if ( !std::filesystem::exists( dir, error ) )
			{
				dir = std::filesystem::path( "/tmp/hypr" ) / instance;
			}
			return ( dir / name ).string();
		}

		int connectTo( const std::string& path, int flags )
		{
			sockaddr_un address{};
			address.sun_family = AF_UNIX;
			if ( path.empty() || path.size() >= sizeof( address.sun_path ) )
			{
				return -1;
			}
			std::memcpy( address.sun_path, path.c_str(), path.size() + 1 );
			const int fd = ::socket( AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | flags, 0 );
			if ( fd < 0 )
			{
				return -1;
			}
			// In /tmp/hypr another account can be first.
			if ( ::connect( fd, reinterpret_cast<const sockaddr*>( &address ), sizeof( address ) ) != 0 || !ipc::peerIsThisUser( fd ) )
			{
				::close( fd );
				return -1;
			}
			return fd;
		}

		int toInt( const json::Value& value )
		{
			return static_cast<int>( value.asInt() );
		}

	} // namespace

	std::optional<std::string> request( std::string_view command )
	{
		static const std::string path = socketPath( ".socket.sock" );
		const int                fd   = connectTo( path, 0 );
		if ( fd < 0 )
		{
			return std::nullopt;
		}
		// A hung compositor must not hang the caller.
		const timeval limit{ .tv_sec = 1, .tv_usec = 0 };
		( void )::setsockopt( fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof( limit ) );
		( void )::setsockopt( fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof( limit ) );
		std::optional<std::string> answer;
		if ( ::send( fd, command.data(), command.size(), MSG_NOSIGNAL ) == static_cast<ssize_t>( command.size() ) )
		{
			// Hyprland up to 0.56 reads until a short read: a request of a multiple of 1023 bytes waits for the end.
			( void )::shutdown( fd, SHUT_WR );
			answer.emplace();
			std::array<char, 8192> buffer{};
			ssize_t                got = 0;
			while ( ( got = ::read( fd, buffer.data(), buffer.size() ) ) > 0 )
			{
				answer->append( buffer.data(), static_cast<std::size_t>( got ) );
			}
			if ( got < 0 )
			{
				answer.reset();
			}
		}
		::close( fd );
		return answer;
	}

	int connectEvents()
	{
		return connectTo( socketPath( ".socket2.sock" ), SOCK_NONBLOCK );
	}

	std::optional<Point> cursor()
	{
		const auto answer = request( "cursorpos" );
		if ( !answer )
		{
			return std::nullopt;
		}
		// "x, y"
		Point       point;
		const char* end   = answer->data() + answer->size();
		const auto  first = std::from_chars( answer->data(), end, point.x );
		if ( first.ec != std::errc{} || first.ptr + 2 > end )
		{
			return std::nullopt;
		}
		if ( std::from_chars( first.ptr + 2, end, point.y ).ec != std::errc{} )
		{
			return std::nullopt;
		}
		return point;
	}

	std::vector<Client> clients()
	{
		std::vector<Client> found;
		auto                answer = request( "j/clients" );
		if ( !answer )
		{
			return found;
		}
		const auto document = json::Document::parse( std::move( *answer ) );
		if ( !document )
		{
			return found;
		}
		for ( const json::Value& item : document->root().items() )
		{
			if ( !item["mapped"].asBool() || item["hidden"].asBool() )
			{
				continue;
			}
			Client     client;
			const auto address = item["address"].asString();
			if ( address.starts_with( "0x" ) )
			{
				std::from_chars( address.data() + 2, address.data() + address.size(), client.address, 16 );
			}
			client.pid        = static_cast<std::uint32_t>( item["pid"].asInt() );
			client.klass      = item["class"].asString();
			client.rect       = { .x = toInt( item["at"][0] ), .y = toInt( item["at"][1] ), .width = toInt( item["size"][0] ), .height = toInt( item["size"][1] ) };
			client.workspace  = toInt( item["workspace"]["id"] );
			client.floating   = item["floating"].asBool();
			client.fullscreen = item["fullscreen"].asInt() != 0;
			client.xwayland   = item["xwayland"].asBool();
			client.focus      = toInt( item["focusHistoryID"] );
			found.push_back( std::move( client ) );
		}
		return found;
	}

	std::vector<Monitor> monitors()
	{
		std::vector<Monitor> found;
		auto                 answer = request( "j/monitors" );
		if ( !answer )
		{
			return found;
		}
		const auto document = json::Document::parse( std::move( *answer ) );
		if ( !document )
		{
			return found;
		}
		for ( const json::Value& item : document->root().items() )
		{
			if ( item["disabled"].asBool() )
			{
				continue;
			}
			Monitor monitor;
			monitor.name  = item["name"].asString();
			monitor.scale = std::max( 0.25, item["scale"].asDouble( 1.0 ) );
			// Width and height are the mode's pixels; positions are already logical.
			const bool turned = ( item["transform"].asInt() % 2 ) != 0;
			const auto width  = static_cast<int>( std::lround( item[turned ? "height" : "width"].asDouble() / monitor.scale ) );
			const auto height = static_cast<int>( std::lround( item[turned ? "width" : "height"].asDouble() / monitor.scale ) );
			monitor.rect      = { .x = toInt( item["x"] ), .y = toInt( item["y"] ), .width = width, .height = height };
			monitor.workspace = toInt( item["activeWorkspace"]["id"] );
			monitor.special   = toInt( item["specialWorkspace"]["id"] );
			monitor.focused   = item["focused"].asBool();
			found.push_back( std::move( monitor ) );
		}
		return found;
	}

} // namespace lexiglance::platform::hyprland
