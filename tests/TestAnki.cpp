#include "Test.h"

#include "Anki.h"
#include "Audio.h"

#include <lexiglance/core/Md5.h>
#include <lexiglance/core/Process.h>

#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <string>

namespace
{

	namespace test   = lexiglance::test;
	namespace daemon = lexiglance::daemon;

	const test::Registrar anki_templates( "anki field templates", [] {
		const daemon::Markers markers{ { "expression", "食べる" }, { "reading", "たべる" }, { "cloze-body", "食べた" } };
		test::expectEqual( daemon::fillTemplate( "{expression}[{reading}]", markers ), std::string( "食べる[たべる]" ) );
		test::expectEqual( daemon::fillTemplate( "<b>{cloze-body}</b>", markers ), std::string( "<b>食べた</b>" ) );
		// Unknown markers and unclosed braces stay as they are.
		test::expectEqual( daemon::fillTemplate( "{nope} {expression", markers ), std::string( "{nope} {expression" ) );
		// Anki's cloze braces around a marker.
		test::expectEqual( daemon::fillTemplate( "{{c1::{cloze-body}}}", markers ), std::string( "{{c1::食べた}}" ) );
	} );

	const test::Registrar anki_escaped( "anki markers take screen text as text, not HTML", [] {
		lexiglance::lookup::LookupResult result;
		result.dictionaries = std::make_shared<const lexiglance::lookup::DictionarySet>();
		result.text         = "配列";
		result.terms.push_back( { .expression = "配列", .reading = "はいれつ", .matched_length = 2 } );
		const std::string         sentence = "前の<i>配列</i>を使う";
		const daemon::NoteContext context{ .sentence = sentence, .sentence_offset = sentence.find( "配列" ), .audio = nullptr };
		const daemon::Markers     markers = daemon::noteMarkers( result, result.terms.front(), context );
		test::expectEqual( markers.at( "sentence" ), std::string( "前の&lt;i&gt;配列&lt;/i&gt;を使う" ) );
		test::expectEqual( daemon::fillTemplate( "{cloze-prefix}{{c1::{cloze-body}}}{cloze-suffix}", markers ), std::string( "前の&lt;i&gt;{{c1::配列}}&lt;/i&gt;を使う" ) );
		// Markers that are HTML already stay HTML.
		test::expect( markers.at( "furigana" ).starts_with( "<ruby>" ) );
	} );

	const test::Registrar anki_sentence( "sentence around a lookup", [] {
		const std::string text    = "前の文。昨日は何も食べなかった！次の文";
		const auto        offset  = text.find( "食べ" );
		const auto [sentence, at] = daemon::sentenceAround( text, offset );
		test::expectEqual( sentence, std::string( "昨日は何も食べなかった！" ) );
		test::expectEqual( sentence.substr( at, 6 ), std::string( "食べ" ) );

		// Line breaks end sentences without being part of them.
		const auto [line, line_at] = daemon::sentenceAround( "一行目\n二行目の文", 10 );
		test::expectEqual( line, std::string( "二行目の文" ) );
		test::expectEqual( line_at, std::size_t{ 0 } );

		// Sentences of words written with spaces end at . ! ? before a space; closing quotes stay with their sentence.
		const std::string russian      = "Мы пришли в 3.5 часа. «Где книга?» Она здесь.";
		const auto [second, second_at] = daemon::sentenceAround( russian, russian.find( "Где" ) );
		test::expectEqual( second, std::string( "«Где книга?»" ) );
		const auto [first, first_at] = daemon::sentenceAround( russian, russian.find( "часа" ) );
		test::expectEqual( first, std::string( "Мы пришли в 3.5 часа." ) );
		test::expectEqual( daemon::sentenceAround( "「行くよ。」と言った。次", 3 ).first, std::string( "「行くよ。」" ) );

		// A plain space between kana or kanji separates two things (a word beside its reading, the columns of a menu),
		// so each is its own sentence; the ideographic space Japanese sentences use is not a break.
		const std::string beside = "食べる たべる";
		test::expectEqual( daemon::sentenceAround( beside, 0 ).first, std::string( "食べる" ) );
		const auto [reading, reading_at] = daemon::sentenceAround( beside, beside.find( "たべる" ) );
		test::expectEqual( reading, std::string( "たべる" ) );
		test::expectEqual( reading_at, std::size_t{ 0 } );
		test::expectEqual( daemon::sentenceAround( "それは　どういう意味ですか？", 12 ).first, std::string( "それは　どういう意味ですか？" ) );
		// A space beside anything else (a number, a Latin word) is no break at all.
		test::expectEqual( daemon::sentenceAround( "図書館 3 時に行く。", 0 ).first, std::string( "図書館 3 時に行く。" ) );
	} );

	const test::Registrar audio_sources( "pronunciation sources by language", [] {
		const auto* russian  = lexiglance::lang::findLanguage( "ru" );
		const auto* japanese = lexiglance::lang::findLanguage( "ja" );
		// JapanesePod101 has Japanese words only; Wikimedia Commons names recordings by language, with an MP3 of each.
		test::expect( daemon::audioUrl( "jpod101", "книга", "", russian ).empty() );
		test::expect( daemon::audioUrl( "jpod101", "食べる", "たべる", japanese ).contains( "kana=" ) );
		const auto hash = lexiglance::md5Hex( "Ru-книга.ogg" );
		test::expectEqual(
				daemon::audioUrl( "commons", "книга", "кни́га", russian ),
				std::format( "https://upload.wikimedia.org/wikipedia/commons/transcoded/{}/{}/Ru-%D0%BA%D0%BD%D0%B8%D0%B3%D0%B0.ogg/Ru-%D0%BA%D0%BD%D0%B8%D0%B3%D0%B0.ogg.mp3", hash.substr( 0, 1 ), hash.substr( 0, 2 ) )
		);
		test::expectEqual( daemon::audioUrl( "http://localhost/{language}/{term}", "стол", "", russian ), std::string( "http://localhost/ru/%D1%81%D1%82%D0%BE%D0%BB" ) );
	} );

	const test::Registrar audio_bytes( "only what starts like a sound file is played", [] {
		using namespace std::string_view_literals;
		const auto audio = []( std::string_view start ) { return daemon::isAudio( std::string( start ).append( 300, '\0' ) ); };
		// The second is how JapanesePod101's clips start, the third and fourth raw AAC.
		for ( const std::string_view start : { "\xFF\xFB\x90"sv, "\xFF\xF3\x84"sv, "\xFF\xF1\x50"sv, "\xFF\xF9\x50"sv, "ID3\x04"sv, "OggS\0\x02"sv, "fLaC\0"sv, "RIFF\x24\x08\0\0WAVEfmt "sv, "\0\0\0\040ftypM4A "sv, "\x1A\x45\xDF\xA3\x9F"sv } )
		{
			test::expect( audio( start ) );
		}
		// Playlists, a web page, UTF-16 text, an AVI and a picture.
		for ( const std::string_view start : { "#EXTM3U\n"sv, "[playlist]\n"sv, "<!DOCTYPE html>"sv, "\xFF\xFE#\0E\0"sv, "RIFF\x24\x08\0\0AVI LIST"sv, "\xFF\xD8\xFF\xE0"sv, ""sv } )
		{
			test::expect( !audio( start ) );
		}
		test::expect( !daemon::isAudio( "" ) && !daemon::isAudio( "RIFF" ) );
	} );

	const test::Registrar audio_guarded( "guarded: no player from PATH", [] {
		namespace fs          = std::filesystem;
		const fs::path folder = test::scratch( "audio-path" );
#ifdef _WIN32
		const fs::path player = folder / "ffplay.exe";
#else
		const fs::path player = folder / "ffplay";
#endif
		std::ofstream( player ) << "x";
		fs::permissions( player, fs::perms::owner_all );
		const std::string before = std::getenv( "PATH" ) != nullptr ? std::getenv( "PATH" ) : "";
		const auto        set    = []( const std::string& value ) {
#ifdef _WIN32
			( void )_putenv_s( "PATH", value.c_str() );
#else
			( void )::setenv( "PATH", value.c_str(), 1 );
#endif
		};
		set( folder.string() );
		test::expectEqual( daemon::audioPlayer(), std::string( "ffplay" ) );
		lexiglance::process::guard();
		test::expectEqual( daemon::audioPlayer(), std::string() );
		lexiglance::process::guard( false );
		set( before );
	} );

} // namespace
