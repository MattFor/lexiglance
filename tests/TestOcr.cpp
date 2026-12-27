#include "../src/platform/linux/X11Pixel.h"
#include "../src/platform/ocr/MessageTime.h"
#include "Test.h"

#include <lexiglance/core/Utf8.h>
#include <lexiglance/language/Language.h>
#include <lexiglance/ocr/Onnx.h>
#include <lexiglance/ocr/Paddle.h>

#include <algorithm>
#include <array>
#include <format>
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

	// A box of text on screen: where (beside the one before it if x is 0), its letters' size, and the text. What is after
	// a tab stands off from what is before it, in smaller letters.
	struct Row
	{
		int              x    = 0;
		int              y    = 0;
		int              size = 16;
		std::string_view text;
		// Whether it is another message than the row before it.
		bool another = false;
		// Beside the text, which goes on in the row after it.
		bool panel = false;
	};

	void expectMessages( std::string_view what, const std::vector<Row>& rows )
	{
		std::vector<lg::ocr::Box>      boxes;
		std::vector<lg::ocr::TextLine> lines;
		for ( const Row& row : rows )
		{
			auto& line = lines.emplace_back();
			auto  at   = static_cast<float>( row.x > 0 ? row.x : boxes.back().inner_x + boxes.back().inner_width + 10 );
			auto  size = static_cast<float>( row.size );
			for ( const char32_t c : lg::utf8::toUtf32( row.text ) )
			{
				// As in the chats: 10 pixels before the time, and a space with the edges of the letters beside it.
				const float width = c == U'\t' ? 10.0F : size * ( c == U' ' ? 0.35F : c < 0x2E80 ? 0.55F
				                                                                                 : 1.0F );
				line.characters.push_back( { .text = c == U'\t' ? " " : lg::utf8::fromUtf32( std::u32string( 1, c ) ), .confidence = 0.9F, .from = at, .to = at + width } );
				at += width;
				size = c == U'\t' ? size * 0.75F : size;
			}
			const int from = static_cast<int>( line.characters.front().from );
			boxes.push_back( { .inner_x = from, .inner_y = row.y, .inner_width = static_cast<int>( at ) - from, .inner_height = row.size * 5 / 8 } );
		}
		const auto  read  = [&]( std::size_t index ) -> const lg::ocr::TextLine& { return lines[index]; };
		std::size_t above = 0;
		for ( std::size_t i = 1; i < rows.size(); ++i )
		{
			if ( rows[i].panel )
			{
				continue;
			}
			if ( lg::platform::messageBetween( boxes, above, i, read ) != rows[i].another )
			{
				test::report( std::string( what ).append( rows[i].another ? ": runs on to \"" : ": breaks before \"" ).append( rows[i].text ).append( "\"" ), std::source_location::current() );
			}
			above = i;
		}
	}

	const test::Registrar ocr_message_headers( "ocr a message ends at the name and time over the next", [] {
		for ( const auto& [name, time] : std::initializer_list<std::pair<std::string, std::string>>{ { "Kotik", "Yesterday at 12:39 AM" }, { "Some Long Name", "12:39 PM" }, { "yuki_03", "12/23/2026 12:39 AM" }, { "ゆうき", "昨日 9:05" }, { "さくら", "12:39" }, { "名前", "2026/12/23 0:39" }, { "Max Mustermann", "Gestern um 12:39 Uhr" }, { "Anna", "23.12.2026, 00:39" } } )
		{
			const std::string header = std::format( "{}\t{}", name, time );
			expectMessages( header, { { 72, 34, 16, header }, { 72, 56, 16, "それな", true }, { 72, 95, 16, header, true }, { 72, 117, 16, "明日の放課後、屋上に来て", true }, { 72, 139, 16, "くれないか" }, { 72, 178, 16, header, true } } );
			// The time in a box of its own.
			expectMessages( time, { { 72, 56, 16, "Na klar" }, { 72, 95, 16, name, true }, { 0, 96, 12, time, true }, { 72, 117, 16, "Kommst du heute noch vorbei", true }, { 72, 139, 16, "oder lieber morgen" } } );
		}
	} );

	const test::Registrar ocr_message_bubbles( "ocr a bubble's text goes on to the line with its time", [] {
		// Telegram: 21 pixels from line to line, 36 to the next bubble. WhatsApp: 19 and 35.
		for ( const auto& [line, bubble] : { std::pair{ 21, 36 }, std::pair{ 19, 35 } } )
		{
			const int two   = 40 + bubble;
			const int three = two + line + bubble;
			const int last  = three + ( 2 * line ) + bubble;
			expectMessages( "the time in the line's box", { { 32, 40, 16, "Na klar\t12:33" }, { 32, two, 16, "Wir haben gestern den ganzen", true }, { 32, two + line + 2, 16, "Abend auf dich gewartet\t12:34" }, { 32, three, 16, "明日の放課後、みんなで一緒に駅前の", true }, { 32, three + line, 16, "新しい店に行くことにしたから、時間" }, { 32, three + ( 2 * line ) + 2, 16, "があれば来てくれないか\t12:35" }, { 32, last, 16, "それな\t9:36 PM", true } } );
			expectMessages( "the time in a box of its own", { { 32, 40, 16, "Na klar" }, { 0, 45, 12, "12:33", true }, { 32, two, 16, "Wir haben gestern den ganzen", true }, { 32, two + line, 16, "Abend auf dich gewartet" }, { 0, two + line + 5, 12, "12:34", true }, { 32, three, 16, "明日の放課後、みんなで一緒に駅前の", true }, { 32, three + line, 16, "新しい店に行くことにしたから、時間" }, { 32, three + ( 2 * line ), 16, "があれば来てくれないか" }, { 0, three + ( 2 * line ) + 5, 12, "12:35", true }, { 32, last, 16, "それな", true } } );
			// One alone on the screen.
			expectMessages( "a bubble of two lines", { { 32, 40, 16, "Мы вчера весь вечер тебя" }, { 32, 40 + line, 16, "ждали возле кинотеатра\t12:34" } } );
			// Its edge hides the gap before the time from the reading.
			expectMessages( "a time read as the text's", { { 32, 40, 16, "Ну да 12:33" }, { 32, two, 16, "Мы вчера весь вечер тебя", true }, { 32, two + line, 16, "ждали возле кинотеатра 12:34" }, { 32, three, 16, "Ну да", true } } );
		}
	} );

	const test::Registrar ocr_times_in_text( "ocr a sentence goes on after a time it names", [] {
		expectMessages( "two lines", { { 40, 40, 16, "Wir treffen uns morgen um 18:30" }, { 40, 64, 16, "vor dem Bahnhof." } } );
		expectMessages( "a paragraph", { { 40, 40, 16, "Der Zug nach Berlin fährt um 9:45 Uhr" }, { 40, 64, 16, "von Gleis drei ab und kommt dort um 13:20" }, { 40, 88, 16, "an, wenn alles gut geht" }, { 40, 136, 16, "Abfahrt 18:30", true }, { 40, 160, 16, "ab Gleis drei" } } );
		expectMessages( "japanese", { { 40, 40, 16, "明日の集合時間は午前９時、出発は10:30" }, { 40, 64, 16, "ですから、遅れないように来てください。" } } );
		expectMessages( "japanese with a space", { { 40, 40, 16, "会議は明日の 14:00" }, { 40, 64, 16, "から始まるので準備してください。" } } );
		// A clock in a panel beside the text is not its time.
		expectMessages( "a clock beside it", { { 72, 56, 16, "明日の放課後、みんなで一緒に駅前の新しい店に行く" }, { 640, 56, 14, "14:00", false, true }, { 72, 78, 16, "ことにしたから、必ず来てくれないかと思っているん" }, { 640, 78, 14, "14:01", false, true }, { 72, 100, 16, "だけどどうかな" } } );
	} );

	const test::Registrar ocr_time_as_one_character( "ocr a time that a model reads as one character", [] {
		const lg::ocr::TextLine line{ .characters = { { .text = "12:39", .confidence = 0.9F, .from = 0.0F, .to = 40.0F } } };
		test::expect( lg::platform::timeDigit( line ) == 0.0F );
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
			test::expect( !lg::ocr::loadFailureActionable( absent.error().message.english ) );
		}

		// Models without a runtime to run them: as far as the models go this is set up, so the runtime is what answers.
		const auto models = test::scratch( "ocr-no-runtime" );
		std::ofstream( models / "det.onnx", std::ios::binary ) << "not a model";
		const auto runtimeless = lg::ocr::PaddleOcr::load( models, nothing, 1 );
		test::expect( !runtimeless.has_value() );
		if ( !runtimeless.has_value() && !systemRuntimeInstalled() )
		{
			test::expect( !lg::ocr::loadFailureActionable( runtimeless.error().message.english ) );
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
