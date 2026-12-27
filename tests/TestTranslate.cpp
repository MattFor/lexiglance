#include "Test.h"

#include <lexiglance/language/Language.h>
#include <lexiglance/translate/Model.h>
#include <lexiglance/translate/Tokenizer.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{

	namespace lg   = lexiglance;
	namespace test = lexiglance::test;

	// A vocabulary as OPUS-MT's converted tokenizer.json has it, unk_id pointing at the wrong piece included.
	constexpr std::string_view tokenizer_json = R"({
		"added_tokens": [
			{"id": 0, "content": "</s>", "special": true},
			{"id": 1, "content": "<unk>", "special": true},
			{"id": 11, "content": "<pad>", "special": true}
		],
		"model": {"type": "Unigram", "unk_id": 2, "vocab": [
			["</s>", 0.0], ["<unk>", 0.0], [",", -3.0], ["▁книг", -4.0], ["у", -2.0], ["▁к", -5.0], ["ниг", -6.0],
			["▁", -1.0], ["▁hello", -2.0], ["▁world", -2.0], ["▁.", -2.5], ["<pad>", 0.0]
		]}
	})";

	const test::Registrar tokenizer_pieces( "translation tokenizer", [] {
		auto tokenizer = lg::translate::Tokenizer::parse( std::string( tokenizer_json ) );
		if ( !test::expect( tokenizer.has_value() ) )
		{
			return;
		}
		using Ids = std::vector<std::int64_t>;
		// The cut with the best total score (▁книг у, not ▁к ниг у), then the end of the sequence.
		test::expect( tokenizer->encode( "книгу" ) == Ids{ 3, 4, 0 } );
		// Words are split at whitespace, each with ▁ in front.
		test::expect( tokenizer->encode( "  книгу\tкнигу " ) == Ids{ 3, 4, 3, 4, 0 } );
		// Characters no piece covers are one unknown piece in a row, the real <unk> (not what unk_id says).
		test::expect( tokenizer->encode( "книгуXY" ) == Ids{ 3, 4, 1, 0 } );
		// Special tokens written out are only letters.
		test::expect( tokenizer->encode( "</s>" ).front() != 0 );
		test::expect( tokenizer->encode( "" ) == Ids{ 0 } );

		// Decoding leaves the special ones out and spaces English as it is written.
		const Ids written{ 8, 9, 10, 0, 11 };
		test::expectEqual( tokenizer->decode( written ), std::string( "hello world." ) );
		test::expectEqual( tokenizer->decode( Ids{ 11, 0 } ), std::string() );

		test::expect( !lg::translate::Tokenizer::parse( R"({"model": {"type": "BPE", "vocab": {}}})" ).has_value() );
		test::expect( !lg::translate::Tokenizer::parse( "not json" ).has_value() );
	} );

	// A protobuf field holding bytes (a string, a message within), as SentencePiece's model file is written.
	std::string field( int number, std::string_view bytes )
	{
		std::string out{ static_cast<char>( ( number << 3 ) | 2 ) };
		for ( std::size_t left = bytes.size();; left >>= 7U )
		{
			out.push_back( static_cast<char>( ( left & 0x7FU ) | ( left > 0x7F ? 0x80U : 0U ) ) );
			if ( left <= 0x7F )
			{
				break;
			}
		}
		return out.append( bytes );
	}

	// One piece of the model: its text and its score.
	std::string piece( std::string_view text, float score, char kind = 1 )
	{
		const auto  bits = std::bit_cast<std::uint32_t>( score );
		std::string scored{ static_cast<char>( ( 2 << 3 ) | 5 ) };
		for ( unsigned shift = 0; shift < 32; shift += 8 )
		{
			scored.push_back( static_cast<char>( bits >> shift ) );
		}
		return field( 1, field( 1, text ) + scored + std::string{ static_cast<char>( 3 << 3 ), kind } );
	}

	// SentencePiece's trainer compiled these from four rules: ？ is ?, … is ..., the wide space is a space and ｶﾞ is ガ.
	// The trie's unused units after the last rule are left out.
	std::string rules()
	{
		constexpr std::array<std::uint32_t, 19> trie{ 0x00038000, 0x00028C80, 0x00020CE2, 0x000214E3, 0x000005A6, 0x80000002, 0x00020480, 0x00003D80, 0x80000000, 0x0000159F, 0x000270BC, 0x0002C0BD, 0x80000006, 0x0003B0B6, 0x000280EF, 0x0002E4EF, 0x00027CBE, 0x00000D9E, 0x80000008 };
		std::string                             out;
		const auto                              word = [&]( std::uint32_t value ) {
			for ( unsigned shift = 0; shift < 32; shift += 8 )
			{
				out.push_back( static_cast<char>( value >> shift ) );
			}
		};
		word( static_cast<std::uint32_t>( trie.size() * 4 ) );
		std::ranges::for_each( trie, word );
		using namespace std::string_view_literals;
		return out.append( " \0...\0?\0ガ\0"sv );
	}

	const test::Registrar tokenizer_source( "translation tokenizer with the source language's own model", [] {
		using Ids = std::vector<std::int64_t>;
		// The vocabulary of both languages, as tokenizer.json has it: ▁he and llo are English pieces with good scores.
		constexpr std::string_view json = R"({
			"added_tokens": [{"id": 0, "content": "</s>", "special": true}, {"id": 1, "content": "<unk>", "special": true}],
			"model": {"type": "Unigram", "unk_id": 1, "vocab": [
				["</s>", 0.0], ["<unk>", 0.0], ["▁книг", -4.0], ["у", -2.0], ["▁", -1.0], ["▁he", -1.0], ["llo", -1.0],
				["h", -8.0], ["e", -8.0], ["l", -8.0], ["o", -8.0], ["?", -3.0], ["▁...", -3.0], ["ガ", -3.0], ["😂", -9.0]
			]}
		})";
		const auto                 both = lg::translate::Tokenizer::parse( std::string( json ) );
		// The source model has the Russian pieces and single Latin letters, and does not know ▁he, llo or the emoji.
		std::string model = piece( "<unk>", 0.0F, 2 ) + piece( "</s>", 0.0F, 3 );
		for ( const std::string_view text : { "▁книг", "у", "▁", "h", "e", "l", "o", "?", "▁...", "ガ", "▁только" } )
		{
			model += piece( text, text.size() > 3 ? -4.0F : -6.0F );
		}
		const auto source = lg::translate::Tokenizer::parse( std::string( json ), model + field( 3, field( 1, "nmt_nfkc" ) + field( 2, rules() ) ) );
		if ( !test::expect( both.has_value() && source.has_value() ) )
		{
			return;
		}
		// A Latin word is cut with the pieces the model read in training, not with English ones.
		test::expect( both->encode( "hello" ) == Ids{ 5, 6, 0 } );
		test::expect( source->encode( "hello" ) == Ids{ 4, 7, 8, 9, 9, 10, 0 } );
		// The model's rules: the longest one that matches, here two characters into one.
		test::expect( source->encode( "книгу？　…ｶﾞ" ) == Ids{ 2, 3, 11, 12, 13, 0 } );
		// What the source model does not know is looked up whole in the vocabulary; its own piece missing there is unknown.
		test::expect( source->encode( "у😂 только" ) == Ids{ 4, 3, 14, 1, 0 } );
		test::expect( source->encode( "у😂😂" ) == Ids{ 4, 3, 1, 0 } );
		// Without the model, full-width forms and … are still what the pieces were made from.
		test::expect( both->encode( "книгу？ …" ) == Ids{ 2, 3, 11, 12, 0 } );
		test::expect( both->encode( "ｈｅｌｌｏ" ) == Ids{ 5, 6, 0 } );

		// A damaged model is refused, whatever its bytes: a length past the end, rules that are not whole units.
		test::expect( !lg::translate::Tokenizer::parse( std::string( json ), "\x0A\x7Fxx" ).has_value() );
		test::expect( !lg::translate::Tokenizer::parse( std::string( json ), "not a model" ).has_value() );
		test::expect( !lg::translate::Tokenizer::parse( std::string( json ), model + field( 3, field( 2, std::string( "\x05\0\0\0abcde", 9 ) ) ) ).has_value() );
		// Rules that point outside themselves change nothing.
		const auto wild = lg::translate::Tokenizer::parse( std::string( json ), model + field( 3, field( 2, std::string( "\x04\0\0\0\xFF\xFF\xFF\x7F", 8 ) ) ) );
		test::expect( wild.has_value() && wild->encode( "книгу" ) == Ids{ 2, 3, 0 } );
	} );

	const test::Registrar translation_loops( "a translation stops a loop, not a phrase it repeats", [] {
		using Ids         = std::vector<std::int64_t>;
		const auto banned = []( const Ids& written ) {
			Ids out;
			lg::translate::repeating( written, out );
			return out;
		};
		// "it's not my book, it's not": the second "not" is the meaning.
		test::expect( banned( Ids{ 10, 11, 12, 13, 14, 15, 16, 10, 11, 12 } ).empty() );
		test::expect( banned( Ids{ 7, 8, 7, 8 } ).empty() );
		// A fourth copy in a row is a loop, a piece or a run of them.
		test::expect( banned( Ids{ 1, 5, 5, 5 } ) == Ids{ 5 } );
		test::expect( banned( Ids{ 1, 7, 8, 7, 8, 7, 8 } ) == Ids{ 7 } );
		test::expect( banned( Ids{ 2, 3, 4, 2, 3, 4, 2, 3, 4 } ) == Ids{ 2 } );
	} );

	const test::Registrar translation_languages( "the language a sentence is translated from", [] {
		const auto* russian   = lg::lang::findLanguage( "ru" );
		const auto* ukrainian = lg::lang::findLanguage( "uk" );
		const auto* japanese  = lg::lang::findLanguage( "ja" );
		test::expect( lg::lang::translationLanguage( "Я читаю книгу." ) == russian );
		// Letters only Ukrainian has tell it from Russian, whichever is preferred.
		test::expect( lg::lang::translationLanguage( "Україна — це держава в Європі.", russian ) == ukrainian );
		test::expect( lg::lang::translationLanguage( "Съешь же ещё этих булок.", ukrainian ) == russian );
		// Neither's letters: the preferred one.
		test::expect( lg::lang::translationLanguage( "Он там", ukrainian ) == ukrainian );
		// Without such a letter, words only one of them has, in either case and beside punctuation.
		test::expect( lg::lang::translationLanguage( "Що ти робиш?", russian ) == ukrainian );
		test::expect( lg::lang::translationLanguage( "дайте дроп будь ласка", russian ) == ukrainian );
		test::expect( lg::lang::translationLanguage( "Что ты делаешь?", ukrainian ) == russian );
		// A word that only begins like one of them tells nothing.
		test::expect( lg::lang::translationLanguage( "щоденник там", russian ) == russian );
		test::expect( lg::lang::translationLanguage( "今日は図書館で本を読みました。" ) == japanese );
		// Not in any language that can be translated.
		test::expect( lg::lang::translationLanguage( "hello world" ) == nullptr );
		test::expect( lg::lang::translationLanguage( "12345 !!!" ) == nullptr );
		// Mostly English with a Russian word is still English; half and half is chat in Russian (gg wp).
		test::expect( lg::lang::translationLanguage( "the word книга means book" ) == nullptr );
		test::expect( lg::lang::translationLanguage( "gg wp всем", russian ) == russian );
	} );

	const test::Registrar speaker_labels( "the name a line of chat begins with", [] {
		using lg::lang::speakerLabel;
		test::expectEqual( speakerLabel( "nick: го на б" ), std::string_view( "nick: " ).size() );
		test::expectEqual( speakerLabel( "[ALL] Вася_Пупкин: жди меня" ), std::string_view( "[ALL] Вася_Пупкин: " ).size() );
		test::expectEqual( speakerLabel( "*DEAD* Mr. Кот @ Mid:  он лоу хп" ), std::string_view( "*DEAD* Mr. Кот @ Mid:  " ).size() );
		// Japanese and Korean are read without the space after the colon.
		test::expectEqual( speakerLabel( "たろう:まじで" ), std::string_view( "たろう:" ).size() );
		test::expectEqual( speakerLabel( "[T]Striker @Mid:잠깐만,나 죽었어" ), std::string_view( "[T]Striker @Mid:" ).size() );
		test::expectEqual( speakerLabel( "【全体】たろう：今行く" ), std::string_view( "【全体】たろう：" ).size() );
		// A name as long as a game allows, with a place.
		const std::string_view long_name = "[T] TheLegendaryDragonSlayerOfDoom32 @ Outside Tunnels: ";
		test::expectEqual( speakerLabel( std::string( long_name ) + "го б" ), long_name.size() );
		// A team's line without its mark ([T] stands apart, behind a player's colour): its place makes it a label.
		test::expectEqual( speakerLabel( "Vasya @ Side Hall: го б", true ), std::string_view( "Vasya @ Side Hall: " ).size() );
		test::expectEqual( speakerLabel( "Kotik@T Start: Bcem" ), std::string_view( "Kotik@T Start: " ).size() );
		test::expectEqual( speakerLabel( "Big Boss @ Mid：まじで" ), std::string_view( "Big Boss @ Mid：" ).size() );
		test::expectEqual( speakerLabel( "Big Boss Mid: го б" ), std::size_t{ 0 } );
		// The colon of a clock within the channel's mark is not the label's.
		test::expectEqual( speakerLabel( "[12:30] nick: привет" ), std::string_view( "[12:30] nick: " ).size() );
		// One word in the line's own letters is a label where lines are joined, and a word of the sentence where it is
		// translated: a field's name, a heading, a name the model can read.
		for ( const std::string_view own : { "Статус: отравлен", "注意：この先は危険です", "状態：毒", "たろう:まじで" } )
		{
			test::expect( speakerLabel( own ) > 0 );
			test::expectEqual( speakerLabel( own, true ), std::size_t{ 0 } );
		}
		test::expectEqual( speakerLabel( "Mr.Кот: один остался", true ), std::string_view( "Mr.Кот: " ).size() );
		test::expectEqual( speakerLabel( "【全体】たろう：今行く", true ), std::string_view( "【全体】たろう：" ).size() );
		// A clause before a colon is part of its sentence, with spaces or too long for a name without them.
		test::expectEqual( speakerLabel( "Он понял: это конец" ), std::size_t{ 0 } );
		test::expectEqual( speakerLabel( "彼は長い沈黙のあとでようやく静かに口を開いて言った：もう帰ろう" ), std::size_t{ 0 } );
		// A clock, a smiley, an address, a colon with nothing behind it, and no colon.
		test::expectEqual( speakerLabel( "12:30" ), std::size_t{ 0 } );
		test::expectEqual( speakerLabel( ":D ну да" ), std::size_t{ 0 } );
		test::expectEqual( speakerLabel( "https://example.com/путь" ), std::size_t{ 0 } );
		test::expectEqual( speakerLabel( "nick:" ), std::size_t{ 0 } );
		test::expectEqual( speakerLabel( "жди меня" ), std::size_t{ 0 } );
		test::expectEqual( speakerLabel( "" ), std::size_t{ 0 } );
		// Too far from the start to be a name.
		test::expectEqual( speakerLabel( "[" + std::string( 80, 'a' ) + "] nick: text" ), std::size_t{ 0 } );
	} );

	const test::Registrar channel_marks( "a chat channel's mark boxed on its own", [] {
		using lg::lang::channelMark;
		for ( const std::string_view mark : { "[ALL]", "[T]", "[т]", "[СТ]", "[CT] ●", "[ALL] 1", "*DEAD*", "(TEAM)" } )
		{
			test::expect( channelMark( mark ) );
		}
		for ( const std::string_view text : { "", "ALL", "[ALL] Vasya: го б", "Kotik @ Mid: го", "[ALL", "*", "привет [ALL]" } )
		{
			test::expect( !channelMark( text ) );
		}
	} );

	const test::Registrar model_precisions( "translation models in either precision, the wanted one first", [] {
		namespace translate  = lg::translate;
		const auto directory = test::scratch( "translation-precisions" );
		const auto place     = [&]( translate::Precision precision ) {
			for ( const std::string_view file : translate::modelFiles( precision ) )
			{
				std::ofstream( directory / file ) << "x";
			}
		};
		test::expect( !translate::downloaded( directory, translate::Precision::Full ).has_value() );
		place( translate::Precision::Compact );
		// Only the compact one: it translates, whichever is wanted.
		test::expect( translate::downloaded( directory, translate::Precision::Full ) == translate::Precision::Compact );
		test::expect( translate::downloaded( directory, translate::Precision::Compact ) == translate::Precision::Compact );
		place( translate::Precision::Full );
		test::expect( translate::downloaded( directory, translate::Precision::Full ) == translate::Precision::Full );
		test::expect( translate::precisionNamed( "full" ) == translate::Precision::Full && translate::precisionNamed( "" ) == translate::Precision::Compact );
		test::expectEqual( translate::precisionName( translate::Precision::Full ), std::string_view( "full" ) );
		test::expect( translate::otherPrecision( translate::Precision::Full ) == translate::Precision::Compact && translate::otherPrecision( translate::Precision::Compact ) == translate::Precision::Full );
		// One precision's weights alone: config.json and tokenizer.json belong to both, so they are not among them.
		for ( const std::string_view file : translate::weightFiles( translate::Precision::Full ) )
		{
			test::expect( file.ends_with( ".onnx" ) && !std::ranges::contains( translate::weightFiles( translate::Precision::Compact ), file ) );
			std::error_code ec;
			std::filesystem::remove( directory / file, ec );
		}
		// With them gone the compact ones are what is left to translate with.
		test::expect( translate::downloaded( directory, translate::Precision::Full ) == translate::Precision::Compact );
		// The files a load wants and does not find are reported as the model not being there.
		const auto missing = translate::Model::load( test::scratch( "translation-none" ), translate::Precision::Full, directory, 1 );
		test::expect( !missing && missing.error().message.english == translate::model_absent );
	} );

	const test::Registrar model_layers( "a translation model cannot ask for any number of layers", [] {
		namespace translate  = lg::translate;
		const auto directory = test::scratch( "translation-layers" );
		for ( const std::string_view file : translate::modelFiles( translate::Precision::Compact ) )
		{
			std::ofstream( directory / file ) << "x";
		}
		const auto problem = [&]( std::string_view layers ) {
			std::ofstream( directory / "config.json" ) << R"({"model_type":"marian","decoder_attention_heads":8,"d_model":512,"decoder_layers":)" << layers << "}";
			const auto loaded = translate::Model::load( directory, translate::Precision::Compact, directory, 1 );
			return loaded ? std::string() : loaded.error().message.english;
		};
		test::expect( problem( "6" ).contains( "tokenizer.json" ) );
		test::expect( problem( "2000000000" ).contains( "decoder" ) );
	} );

	const test::Registrar replaced_models( "a translation model that replaces older ones", [] {
		namespace translate = lg::translate;
		const auto language = []( std::string_view json ) -> std::unique_ptr<lg::lang::Language> {
			auto parsed = lg::lang::parseLanguage( json );
			return parsed ? std::move( *parsed ) : nullptr;
		};
		// Russian and Ukrainian share a new model, compact only, with source.spm from another repository.
		const auto ru = language( R"({"code": "xr", "script": ["0400-04FF"], "translation": {"model": "Someone/zle-en", "revision": "1", "size": 10,
			"vocabulary": {"model": "Original/zle-en", "revision": "2"},
			"replaces": [{"model": "Old/ru-en", "revision": "3", "size": 5, "full_size": 20}, {"model": "Bad/.", "revision": "4"}, {"model": "Bad/x", "revision": "a/b"},
			             {"model": "../ru-en"}, {"model": "Again/zle-en"}]}})" );
		const auto uk = language( R"({"code": "xu", "script": ["0400-04FF"], "translation": {"model": "Someone/zle-en", "revision": "1", "replaces": [{"model": "Old/uk-en"}]}})" );
		// Translates with a model of the name Ukrainian's old one has: that folder is in use.
		const auto other = language( R"({"code": "xo", "script": ["0400-04FF"], "translation": {"model": "Elsewhere/uk-en", "revision": "5", "size": 1, "full_size": 2}})" );
		// Its own model is not here, so it translates with the old Russian one.
		const auto late = language( R"({"code": "xl", "script": ["0400-04FF"], "translation": {"model": "Later/late-en", "revision": "6", "replaces": [{"model": "Old/ru-en"}]}})" );
		if ( !test::expect( ru && uk && other && late ) )
		{
			return;
		}
		const auto& model = ru->translationModel();
		test::expect( model.compactOnly() && !other->translationModel().compactOnly() );
		test::expectEqual( model.vocabulary_repository, std::string( "Original/zle-en" ) );
		test::expectEqual( model.vocabulary_revision, std::string( "2" ) );
		test::expect( model.credit.contains( "OPUS-MT" ) && model.homepage.contains( "Helsinki-NLP" ) );
		// Nothing that leaves the models' directory, nor the model itself.
		if ( test::expectEqual( model.replaces.size(), std::size_t{ 1 } ) )
		{
			test::expectEqual( model.replaces.front().directory(), std::string( "ru-en" ) );
			test::expect( model.replaces.front().full_bytes == 20 && model.replaces.front().bytes == 5 );
		}
		for ( const std::string_view unsafe : { R"("Owner/.")", R"("..")", R"("Owner/a:b")", R"("")", R"("/Owner/a")", R"("https://example.invalid/a")", R"("Owner\\a/b")", R"("Owner/a?b")", R"("Owner/a", "revision": "..")", R"("Owner/a", "revision": "")", R"("Owner/a", "revision": "1#2")", R"("Owner/a.")", R"("Owner/llm")", R"("LLM")", R"("Owner/Llama.cpp")" } )
		{
			const auto broken = language( std::string( R"({"code": "xb", "script": ["0400-04FF"], "translation": {"model": )" ).append( unsafe ).append( "}}" ) );
			test::expect( broken && broken->translationModel().empty() );
		}
		// An unsafe place for the vocabulary leaves the model without one.
		const auto unplaced = language( R"({"code": "xb", "script": ["0400-04FF"], "translation": {"model": "Owner/a", "vocabulary": {"model": "https://example.invalid/a"}}})" );
		test::expect( unplaced && !unplaced->translationModel().empty() && unplaced->translationModel().vocabulary_repository.empty() );

		const auto root  = test::scratch( "translation-replaced" );
		const auto place = [&]( std::string_view directory ) {
			std::filesystem::create_directories( root / directory );
			for ( const std::string_view file : translate::modelFiles( translate::Precision::Compact ) )
			{
				std::ofstream( root / directory / file ) << "x";
			}
		};
		const std::array<const lg::lang::Language*, 4> all{ ru.get(), uk.get(), other.get(), late.get() };
		const auto                                     used = [&]( const lg::lang::Language& of ) { return translate::inUse( of, root ).directory(); };
		// Nothing here: the new model is the one to get.
		test::expectEqual( used( *ru ), std::string( "zle-en" ) );
		place( "ru-en" );
		place( "uk-en" );
		// Only the old models: they translate, and nothing is replaced yet.
		test::expectEqual( used( *ru ), std::string( "ru-en" ) );
		test::expectEqual( used( *uk ), std::string( "uk-en" ) );
		test::expect( translate::replaced( all, root ).empty() );
		// The new model downloaded: both languages use it. Russian's old folder is still in use by a language whose own
		// model is missing, Ukrainian's by one that names it as its model.
		place( "zle-en" );
		test::expectEqual( used( *ru ), std::string( "zle-en" ) );
		test::expectEqual( used( *uk ), std::string( "zle-en" ) );
		test::expect( translate::replaced( all, root ).empty() );
		// Without those two, both old folders go, each once.
		const std::array<const lg::lang::Language*, 2> pair{ ru.get(), uk.get() };
		const auto                                     gone = translate::replaced( pair, root );
		test::expect( gone.size() == 2 && std::ranges::contains( gone, root / "ru-en" ) && std::ranges::contains( gone, root / "uk-en" ) );
		// Without the language that falls back to it, Russian's old folder goes; Ukrainian's stays for the one named so.
		const std::array<const lg::lang::Language*, 3> three{ ru.get(), uk.get(), other.get() };
		test::expect( translate::replaced( three, root ) == std::vector{ root / "ru-en" } );
	} );

	const test::Registrar pinned_files( "every file of the languages' own models has a checksum", [] {
		for ( const lg::lang::Language* language : lg::lang::languages() )
		{
			const auto& model = language->translationModel();
			const auto  has   = [&]( std::string_view file ) {
				const auto found = model.sha256.find( file );
				test::expect( found != model.sha256.end() && found->second.size() == 64 );
			};
			if ( model.empty() )
			{
				continue;
			}
			test::expectEqual( model.revision.size(), std::size_t( 40 ) );
			std::ranges::for_each( lg::translate::compact_files, has );
			has( lg::translate::source_vocabulary );
			if ( !model.compactOnly() )
			{
				std::ranges::for_each( lg::translate::full_files, has );
			}
		}
	} );

} // namespace
