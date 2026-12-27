#include <lexiglance/core/Json.h>
#include <lexiglance/translate/Chat.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// What a translation server answers, and an address, a prompt and a text put into a request to it.
extern "C" int LLVMFuzzerTestOneInput( const std::uint8_t* data, std::size_t size )
{
	namespace translate = lexiglance::translate;
	const std::string_view input( reinterpret_cast<const char*>( data ), size );
	( void )translate::chatAnswer( input, "「はい」" );
	( void )translate::chatAnswer( input, "" );
	if ( const auto address = translate::chatAddress( input ) )
	{
		( void )translate::onThisComputer( *address );
	}
	if ( !lexiglance::json::Document::parse( translate::chatRequest( "model", translate::promptFrom( input ), "Japanese", input ) ) )
	{
		__builtin_trap();
	}
	return 0;
}
