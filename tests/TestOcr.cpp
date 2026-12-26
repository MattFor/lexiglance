#include "../src/platform/linux/X11Pixel.h"
#include "Test.h"

#include <lexiglance/core/Utf8.h>
#include <lexiglance/language/Language.h>
#include <lexiglance/ocr/Onnx.h>
#include <lexiglance/ocr/Paddle.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef _WIN32
	#include <dlfcn.h>
#endif

namespace
{

	namespace lg   = lexiglance;
	namespace test = lexiglance::test;

	const test::Registrar ocr_text_boxes( "ocr detection boxes", [] {
		// A 40x10 map with one confident 20x4 region and one faint blob.
		constexpr int      width  = 40;
		constexpr int      height = 10;
		std::vector<float> map( static_cast<std::size_t>( width ) * height, 0.0F );
		for ( int y = 3; y < 7; ++y )
		{
			for ( int x = 5; x < 25; ++x )
			{
				map[( y * width ) + x] = 0.9F;
			}
		}
		for ( int y = 2; y < 6; ++y )
		{
			for ( int x = 30; x < 34; ++x )
			{
				map[( y * width ) + x] = 0.5F;
			}
		}
		const auto boxes = lg::ocr::textBoxes( map, width, height );
		test::expectEqual( boxes.size(), std::size_t{ 1 } );
		if ( boxes.empty() )
		{
			return;
		}
		// The inner box is the region itself (grown by the 2x2 dilation); the outer one adds the recognition margin.
		test::expectEqual( boxes.front().inner_x, 5 );
		test::expectEqual( boxes.front().inner_y, 3 );
		test::expect( boxes.front().width > boxes.front().inner_width );
		test::expect( boxes.front().score > 0.5F );

		// The looser pass (sparse glyphs) finds the faint blob too.
		const auto loose = lg::ocr::textBoxes( map, width, height, 0.15F, 0.3F );
		test::expectEqual( loose.size(), std::size_t{ 2 } );
	} );

	const test::Registrar ocr_marks( "ocr box over the marks after its text", [] {
		// A row of three letters 16 px high, a comma's worth of ink every 16 px after them, and a word further on.
		const auto draw = []( bool vertical ) {
			lg::ocr::Image image{ .width = vertical ? 40 : 240, .height = vertical ? 240 : 40, .rgb = {} };
			image.rgb.assign( static_cast<std::size_t>( image.width ) * static_cast<std::size_t>( image.height ) * 3, 50 );
			const auto fill = [&]( int along, int across, int length, int height ) {
				for ( int a = along; a < along + length; ++a )
				{
					for ( int c = across; c < across + height; ++c )
					{
						const auto at = ( ( static_cast<std::size_t>( vertical ? a : c ) * static_cast<std::size_t>( image.width ) ) + static_cast<std::size_t>( vertical ? c : a ) ) * 3;
						std::fill_n( image.rgb.begin() + static_cast<std::ptrdiff_t>( at ), 3, static_cast<std::uint8_t>( 220 ) );
					}
				}
			};
			fill( 10, 12, 14, 16 );
			fill( 26, 12, 14, 16 );
			fill( 42, 12, 14, 16 );
			fill( 59, 24, 3, 4 );
			fill( 75, 24, 3, 4 );
			fill( 91, 24, 3, 4 );
			fill( 107, 12, 60, 16 );
			return image;
		};
		// What the detector gives: the middle of the letters, and the first comma.
		const lg::ocr::Box across{ .x = 5, .y = 9, .width = 62, .height = 22, .score = 0.9F, .inner_x = 11, .inner_y = 15, .inner_width = 50, .inner_height = 10 };
		const lg::ocr::Box down{ .x = 9, .y = 5, .width = 22, .height = 62, .score = 0.9F, .inner_x = 15, .inner_y = 11, .inner_width = 10, .inner_height = 50 };
		const auto         grown = lg::ocr::withMarks( draw( false ), across );
		test::expectEqual( grown.inner_x + grown.inner_width, 94 );
		test::expectEqual( grown.width - across.width, grown.inner_width - across.inner_width );
		const auto column = lg::ocr::withMarks( draw( true ), down );
		test::expectEqual( column.inner_y + column.inner_height, 94 );
		// Nothing after the text: the box stays as it was, at the edge of the picture too.
		const lg::ocr::Image blank{ .width = 240, .height = 40, .rgb = std::vector<std::uint8_t>( static_cast<std::size_t>( 240 ) * 40 * 3, 50 ) };
		test::expectEqual( lg::ocr::withMarks( blank, across ).width, across.width );
		test::expectEqual( lg::ocr::withMarks( blank, { .x = 180, .y = 9, .width = 60, .height = 22, .inner_x = 190, .inner_y = 15, .inner_width = 49, .inner_height = 10 } ).width, 60 );
	} );

	const test::Registrar ocr_ctc( "ocr ctc decoding", [] {
		// Classes: blank, 猫, で, space. Steps: 猫 猫 blank 猫 で で blank.
		const std::vector<std::string> dictionary{ "猫", "で" };
		const std::vector<int>         path{ 1, 1, 0, 1, 2, 2, 0 };
		std::vector<float>             probabilities;
		for ( const int best : path )
		{
			for ( int c = 0; c < 4; ++c )
			{
				probabilities.push_back( c == best ? 0.8F : 0.2F / 3.0F );
			}
		}
		const auto decoded = lg::ocr::decodeCtc( probabilities, static_cast<int>( path.size() ), 4, dictionary );
		test::expectEqual( decoded.size(), std::size_t{ 3 } );
		if ( decoded.size() != 3 )
		{
			return;
		}
		// A repeat merges; a blank between two equal classes separates them.
		test::expectEqual( decoded[0].text, std::string( "猫" ) );
		test::expectEqual( decoded[0].first, 0 );
		test::expectEqual( decoded[0].last, 1 );
		test::expectEqual( decoded[1].text, std::string( "猫" ) );
		test::expectEqual( decoded[2].text, std::string( "で" ) );
		test::expectEqual( decoded[2].last, 5 );
		test::expect( decoded[2].confidence > 0.79F && decoded[2].confidence < 0.81F );

		// A model whose output is smaller than its shape says, or has no classes.
		test::expect( lg::ocr::decodeCtc( probabilities, 8, 4, dictionary ).empty() );
		test::expect( lg::ocr::decodeCtc( probabilities, 7, 0, dictionary ).empty() && lg::ocr::decodeCtc( {}, 1, 4, dictionary ).empty() );
	} );

	const test::Registrar ocr_character_list( "ocr character list beside a model", [] {
		const std::vector<std::string> expected{ "!", " ", "猫", "" };
		test::expect( lg::ocr::characterList( "!\n \n猫\n\n" ) == expected );
		test::expect( lg::ocr::characterList( "\xEF\xBB\xBF!\r\n \r\n猫\r\n" ) == std::vector<std::string>{ "!", " ", "猫" } );
		test::expect( lg::ocr::characterList( "a\nb" ) == std::vector<std::string>{ "a", "b" } );
		test::expect( lg::ocr::characterList( "" ).empty() );
	} );

	const test::Registrar ocr_reading_worth( "ocr reading of the recogniser that knows the script", [] {
		const auto line = []( std::initializer_list<const char*> letters, float confidence ) {
			lg::ocr::TextLine out;
			for ( const char* letter : letters )
			{
				out.characters.push_back( { .text = letter, .confidence = confidence } );
			}
			return out;
		};
		const std::array russian{ lg::lang::findLanguage( "ru" ) };
		const std::array japanese{ lg::lang::findLanguage( "ja" ) };
		if ( !test::expect( russian.front() != nullptr && japanese.front() != nullptr ) )
		{
			return;
		}
		// A Russian word as its recogniser reads it, as another one spells it in Latin look-alikes, and as a third one
		// leaves it out: the surer the wrong ones are, the more a mean would have liked them.
		const auto read     = lg::ocr::readingWorth( line( { "к", "н", "и", "г", "а", "." }, 0.80F ), russian );
		const auto spelled  = lg::ocr::readingWorth( line( { "K", "H", "u", "r", "a", "." }, 0.95F ), japanese );
		const auto left_out = lg::ocr::readingWorth( line( { " ", " ", "." }, 0.99F ), japanese );
		test::expect( read > spelled && read > left_out );
		// With no letter of anyone's script (digits), the reading with more to it.
		test::expect( lg::ocr::readingWorth( line( { "1", "2", "3" }, 0.9F ), russian ) > lg::ocr::readingWorth( line( { "1" }, 0.99F ), japanese ) );

		// A Korean line with an English word, while German is read too: not the reading with the English word alone. A
		// look-alike among the letters of a German word does not make it Russian, nor one Greek letter a line Greek.
		const std::array german{ lg::lang::findLanguage( "de" ) };
		const std::array korean{ lg::lang::findLanguage( "ko" ) };
		const auto       mixed = line( { "S", "t", "e", "a", "m", " ", "또", "안" }, 0.9F );
		const auto       alone = line( { "S", "t", "e", "a", "m" }, 0.99F );
		test::expect( lg::ocr::readingWorth( mixed, korean, german ) > lg::ocr::readingWorth( alone, german, german ) );
		test::expect( lg::ocr::readingWorth( line( { "왜", "?" }, 0.95F ), korean, german ) > lg::ocr::readingWorth( line( { "Ω", "H", "?" }, 0.9F ), std::array{ lg::lang::findLanguage( "el" ) }, german ) );
		test::expect( lg::ocr::readingWorth( line( { "k", "а", "p", "u", "t", "t" }, 0.99F ), russian, german ) < lg::ocr::readingWorth( line( { "k", "a", "p", "u", "t", "t" }, 0.9F ), german, german ) );

		// Sure and in its own script: no other recogniser need read it. Not a look-alike spelling, an unsure reading, a
		// line of another script's letters, or a lone letter however sure.
		test::expect( lg::ocr::readSurely( line( { "図", "書", "館", "で", " ", "本" }, 0.97F ), japanese ) );
		test::expect( !lg::ocr::readSurely( line( { "K", "H", "u", "r", "a" }, 0.99F ), japanese ) );
		test::expect( !lg::ocr::readSurely( line( { "図", "書", "館", "で" }, 0.7F ), japanese ) );
		test::expect( !lg::ocr::readSurely( line( { "к", "н", "и", "г", "а" }, 0.99F ), japanese ) );
		test::expect( !lg::ocr::readSurely( line( { "異" }, 0.99F ), japanese ) );
	} );

	const test::Registrar ocr_chat_message( "ocr chat message read again", [] {
		const auto line = []( std::string_view text ) {
			lg::ocr::TextLine out;
			for ( const char32_t c : lg::utf8::toUtf32( text ) )
			{
				out.characters.push_back( { .text = lg::utf8::fromUtf32( std::u32string( 1, c ) ), .confidence = 0.9F } );
			}
			return out;
		};
		const std::array slavic{ lg::lang::findLanguage( "ru" ), lg::lang::findLanguage( "uk" ) };
		const std::array japanese{ lg::lang::findLanguage( "ja" ) };
		if ( !test::expect( slavic[0] != nullptr && slavic[1] != nullptr && japanese[0] != nullptr ) )
		{
			return;
		}
		// The message begins after a label of Latin letters, digits or a mark; a name in the line's own letters is read
		// with it.
		test::expectEqual( lg::ocr::messageStart( line( "[ALL] h3adshot: ro 6" ) ), std::size_t{ 16 } );
		test::expectEqual( lg::ocr::messageStart( line( "*DEAD* Оксана: x3 де вони" ) ), std::size_t{ 15 } );
		test::expectEqual( lg::ocr::messageStart( line( "Kotik @ Long A: Bcem" ) ), std::size_t{ 16 } );
		test::expectEqual( lg::ocr::messageStart( line( "Оксана: привіт" ) ), std::size_t{ 0 } );
		test::expectEqual( lg::ocr::messageStart( line( "gg wp" ) ), std::size_t{ 0 } );

		const auto taken = [&]( std::string_view first, std::string_view again, std::span<const lg::lang::Language* const> languages ) {
			auto read = line( first );
			lg::ocr::takeWords( read, lg::ocr::messageStart( read ), line( again ), languages );
			std::string text;
			for ( const auto& c : read.characters )
			{
				text += c.text;
			}
			return text;
		};
		// A word that shows its script comes in, the colon read again with it left out. Latin words stay, and so do words
		// only of look-alikes (аwр, есо) and a word the line read in more of the script's letters.
		test::expectEqual( taken( "[T] xX_DarkLord_Xx @ Mid: gg wp Bcem", ": gg wp всеm", slavic ), std::string( "[T] xX_DarkLord_Xx @ Mid: gg wp всеm" ) );
		test::expectEqual( taken( "[ALL] h3adshot: ro 6", "го б", slavic ), std::string( "[ALL] h3adshot: го б" ) );
		test::expectEqual( taken( "[T] nick: B κoro awp?", "в кого аwр?", slavic ), std::string( "[T] nick: в кого awp?" ) );
		test::expectEqual( taken( "[T] nick: gg wp вcim", "gg wp bciv", slavic ), std::string( "[T] nick: gg wp вcim" ) );
		test::expectEqual( taken( "[ALL] bob: OK eco", "ОК есо", slavic ), std::string( "[ALL] bob: OK eco" ) );
		// Nothing from a reading with other words or a word with a mark less, or from one without the script's letters.
		test::expectEqual( taken( "[ALL] h3adshot: дaёшь)))", "даёшь))", slavic ), std::string( "[ALL] h3adshot: дaёшь)))" ) );
		test::expectEqual( taken( "[ALL] h3adshot: ro 6", "го на б", slavic ), std::string( "[ALL] h3adshot: ro 6" ) );
		test::expectEqual( taken( "[ALL] h3adshot: ro 6", "ro 6", japanese ), std::string( "[ALL] h3adshot: ro 6" ) );
	} );

	// Whether the system has an ONNX Runtime of its own, which then answers about a model instead of saying it has none.
	bool systemRuntimeInstalled()
	{
#ifdef _WIN32
		return false;
#else
		return std::ranges::any_of( std::array{ "libonnxruntime.so", "libonnxruntime.so.1", "libonnxruntime.dylib", "/opt/homebrew/lib/libonnxruntime.dylib", "/opt/local/lib/libonnxruntime.dylib" }, []( const char* name ) {
			void* const library = dlopen( name, RTLD_LAZY | RTLD_LOCAL );
			return library != nullptr && dlclose( library ) == 0;
		} );
#endif
	}

	const test::Registrar ocr_not_set_up( "ocr not set up is not a fault", [] {
		// Neither state is worth reporting over a fallback engine's own trouble, so both come from the real load: a
		// literal here would pass while the message the daemon shows drifted away from it.
		const auto nothing = test::scratch( "ocr-nothing" );
		const auto absent  = lg::ocr::PaddleOcr::load( nothing, nothing, 1 );
		test::expect( !absent.has_value() );
		if ( !absent.has_value() )
		{
			test::expect( !lg::ocr::loadFailureActionable( absent.error().message ) );
		}

		// Models without a runtime to run them: as far as the models go this is set up, so the runtime is what answers.
		const auto models = test::scratch( "ocr-no-runtime" );
		std::ofstream( models / "det.onnx", std::ios::binary ) << "not a model";
		const auto runtimeless = lg::ocr::PaddleOcr::load( models, nothing, 1 );
		test::expect( !runtimeless.has_value() );
		if ( !runtimeless.has_value() && !systemRuntimeInstalled() )
		{
			test::expect( !lg::ocr::loadFailureActionable( runtimeless.error().message ) );
		}

		// Anything else is a reason the user can do something about, so it is the one reported.
		test::expect( lg::ocr::loadFailureActionable( "ONNX Runtime needs the Microsoft Visual C++ Redistributable" ) );
		test::expect( lg::ocr::loadFailureActionable( "cannot load onnxruntime.dll (Windows error 126)" ) );
	} );

	const test::Registrar ocr_missing_libraries( "ocr missing library report", [] {
		constexpr std::array names{ "one.dll", "two.dll", "three.dll" };
		// Answers that only the named libraries can be found.
		const auto found = []( std::vector<std::string> have ) {
			return [have = std::move( have )]( const char* name ) { return std::ranges::contains( have, std::string( name ) ); };
		};

		test::expectEqual( lg::ocr::missingLibraries( names, found( { "one.dll", "two.dll", "three.dll" } ) ), std::string() );
		test::expectEqual( lg::ocr::missingLibraries( names, found( { "two.dll" } ) ), std::string( "one.dll, three.dll" ) );
		test::expectEqual( lg::ocr::missingLibraries( names, found( {} ) ), std::string( "one.dll, two.dll, three.dll" ) );

#ifndef _WIN32
		// Nothing outside Windows imports it, so OCR is never held up there waiting for a runtime that does not apply.
		test::expectEqual( lg::ocr::missingVcRuntime(), std::string() );
#endif
	} );

	const test::Registrar ocr_x11_channels( "ocr x11 pixel channels", [] {
		// Depth 24 as is; depth 30 keeps its top 8 bits; depth 16 (565) scales up to full range.
		test::expectEqual( lg::platform::channel8( 0x80FF10, 0xFF0000 ), 128 );
		test::expectEqual( lg::platform::channel8( 0x80FF10, 0xFF00 ), 255 );
		test::expectEqual( lg::platform::channel8( 0x80FF10, 0xFF ), 16 );
		test::expectEqual( lg::platform::channel8( 0x200UL << 20U, 0x3FF00000 ), 128 );
		test::expectEqual( lg::platform::channel8( 0x3FF, 0x3FF ), 255 );
		test::expectEqual( lg::platform::channel8( 0xFFFF, 0x7E0 ), 255 );
		test::expectEqual( lg::platform::channel8( 0x8000, 0xF800 ), 131 );
		test::expectEqual( lg::platform::channel8( 0xFFFFFF, 0 ), 0 );
	} );

} // namespace
