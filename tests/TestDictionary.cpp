#include "Test.h"

#include <lexiglance/core/MappedFile.h>
#include <lexiglance/core/Zip.h>
#include <lexiglance/dictionary/Dictionary.h>
#include <lexiglance/dictionary/DictionaryStore.h>
#include <lexiglance/dictionary/Importer.h>
#include <lexiglance/dictionary/StructuredContent.h>
#include <lexiglance/dictionary/WordRules.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <fstream>
#include <span>
#include <thread>
#include <utility>

#ifdef __linux__
	#include <fcntl.h>
	#include <sys/mman.h>
	#include <unistd.h>
#endif

namespace
{

	namespace lg   = lexiglance;
	namespace test = lexiglance::test;
	using lg::dict::format::GlossKind;
	using lg::dict::format::MetaKind;

	std::shared_ptr<const lg::dict::Dictionary> compiled( const std::filesystem::path& source, std::string_view name )
	{
		const auto output  = test::scratch( name ) / "fixture.lgd";
		const auto summary = lg::dict::compile( source, output );
		if ( !test::expect( summary.has_value() ) )
		{
			return nullptr;
		}
		test::expectEqual( summary->title, std::string( "Fixture Dictionary [2026-01-01]" ) );
		test::expectEqual( summary->terms, std::uint64_t{ 11 } );
		auto dictionary = lg::dict::Dictionary::open( output );
		return dictionary ? *dictionary : nullptr;
	}

	bool containsTerm( const lg::dict::Dictionary& d, std::string_view key, std::string_view expression )
	{
		return std::ranges::any_of( d.findTerms( key ), [&]( std::uint32_t index ) { return d.string( d.terms()[index].expression ) == expression; } );
	}

	const test::Registrar compile_directory( "compile extracted dictionary", [] {
		const auto dictionary = compiled( test::fixtureDirectory(), "directory" );
		if ( !test::expect( dictionary != nullptr ) )
		{
			return;
		}
		const auto& d = *dictionary;
		test::expectEqual( d.info().title, std::string( "Fixture Dictionary [2026-01-01]" ) );
		test::expectEqual( d.info().revision, std::string( "fixture.1" ) );
		test::expect( d.info().updatable );

		test::expect( containsTerm( d, "食べる", "食べる" ) );
		test::expect( containsTerm( d, "たべる", "食べる" ) );
		test::expect( d.findTerms( "存在しない" ).empty() );

		const auto  index = d.findTerms( "食べる" ).front();
		const auto& term  = d.terms()[index];
		test::expect( ( term.rules & lg::dict::rule::v1 ) != 0 );
		test::expectEqual( d.string( term.term_tags ), std::string_view( "★" ) );
		const auto glossary = d.glossary( term );
		test::expect( glossary.size() == 2 && glossary[0].kind == GlossKind::Text && glossary[1].kind == GlossKind::StructuredContent );

		// Suru nouns are recognised from their part of speech tags.
		const auto study = d.findTerms( "勉強" );
		test::expect( !study.empty() && ( d.terms()[study.front()].rules & lg::dict::rule::vs ) != 0 );
	} );

	const test::Registrar compile_zip( "compile zip archive", [] {
		const auto dictionary = compiled( test::fixtureZip(), "zip" );
		test::expect( dictionary != nullptr && containsTerm( *dictionary, "コーヒー", "コーヒー" ) );
	} );

	const test::Registrar meta_and_kanji( "meta, kanji and tags", [] {
		const auto dictionary = compiled( test::fixtureDirectory(), "meta" );
		if ( !test::expect( dictionary != nullptr ) )
		{
			return;
		}
		const auto& d = *dictionary;

		int frequencies = 0;
		int pitches     = 0;
		for ( const auto index : d.findMeta( "食べる" ) )
		{
			const auto& meta = d.meta()[index];
			frequencies += meta.kind == MetaKind::Frequency && meta.value == 199 ? 1 : 0;
			pitches += meta.kind == MetaKind::Pitch && meta.value == 2 ? 1 : 0;
		}
		test::expectEqual( frequencies, 1 );
		test::expectEqual( pitches, 1 );

		const auto* kanji = d.findKanji( U'日' );
		if ( test::expect( kanji != nullptr ) )
		{
			test::expectEqual( d.string( kanji->onyomi ), std::string_view( "ニチ ジツ" ) );
			test::expectEqual( kanji->meanings_count, std::uint32_t{ 3 } );
			test::expectEqual( kanji->stats_count, std::uint32_t{ 4 } );
		}
		test::expect( d.findKanji( U'月' ) == nullptr );

		const auto* tag = d.findTag( "v1" );
		test::expect( tag != nullptr && d.string( tag->category ) == "partOfSpeech" );
		test::expect( d.findTag( "missing" ) == nullptr );
		test::expect( d.styles().contains( "data-sc-content" ) );
	} );

	const test::Registrar store_management( "dictionary store", [] {
		const lg::dict::DictionaryStore store( test::scratch( "store" ) );
		test::expect( store.install( test::fixtureDirectory(), {}, false ).has_value() );
		test::expect( !store.install( test::fixtureDirectory(), {}, false ).has_value() );
		test::expect( store.install( test::fixtureDirectory(), {}, true ).has_value() );
		test::expectEqual( store.loadAll().size(), std::size_t{ 1 } );
		test::expect( store.fileFor( "Fixture Dictionary [2026-01-01]" ).filename().string().starts_with( "fixture-dictionary-2026-01-01-" ) );
		// Imports leave no lock files; one a killed import left goes with the dictionary, or when the folder is read.
		const auto locks = [&] { return std::ranges::count_if( std::filesystem::directory_iterator( store.directory() ), []( const auto& entry ) { return entry.path().extension() == ".lock"; } ); };
		test::expectEqual( locks(), 0 );
		const auto file = store.fileFor( "Fixture Dictionary [2026-01-01]" );
		std::ofstream( std::filesystem::path( file ).concat( ".lock" ) ) << "1\n";
		std::ofstream( store.directory() / "other.lgd.lock" ) << "1\n";
		std::ofstream( store.directory() / "killed.lgd.tmp" ) << "half";
		test::expect( store.remove( "Fixture Dictionary [2026-01-01]" ).has_value() );
		test::expectEqual( locks(), 1 );
		test::expect( store.loadAll().empty() );
		test::expectEqual( locks(), 0 );
		test::expect( !std::filesystem::exists( store.directory() / "killed.lgd.tmp" ) );
	} );

#ifdef __linux__
	const test::Registrar read_ahead( "reads the pages of a range ahead, its last one too", [] {
		const auto page = static_cast<std::size_t>( ::sysconf( _SC_PAGESIZE ) );
		const auto path = test::scratch( "read-ahead" ) / "file";
		std::ofstream( path, std::ios::binary ) << std::string( 64 * page, 'x' );
		// Out of the memory again; a file system without a disk keeps it there, and leaves nothing to test.
		const int file = ::open( path.c_str(), O_RDONLY | O_CLOEXEC ); // NOLINT(cppcoreguidelines-pro-type-vararg): open(2) is one
		::fdatasync( file );
		::posix_fadvise( file, 0, 0, POSIX_FADV_DONTNEED );
		::close( file );
		const auto mapped = lg::MappedFile::open( path );
		if ( !test::expect( mapped.has_value() ) )
		{
			return;
		}
		mapped->adviseRandom();
		lg::ReadAhead pages;
		pages.add( std::span<const char>() );
		pages.add( std::span( mapped->view().substr( ( 20 * page ) - 1, page + 2 ) ) );
		pages.start();
		std::array<unsigned char, 3> resident{};
		const auto                   all = [&] { return ::mincore( const_cast<char*>( mapped->data() ) + ( 19 * page ), 3 * page, resident.data() ) == 0 && std::ranges::all_of( resident, []( unsigned char r ) { return ( r & 1U ) != 0; } ); };
		for ( int i = 0; i < 500 && !all(); ++i )
		{
			std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
		}
		test::expect( all() );
	} );
#endif

	void corruptFiles()
	{
		const auto directory = test::scratch( "corrupt" );
		{
			std::ofstream out( directory / "broken.lgd", std::ios::binary );
			out << "not a dictionary at all, just some bytes that are long enough to look like a header maybe";
		}
		test::expect( !lg::dict::Dictionary::open( directory / "broken.lgd" ).has_value() );
		test::expect( !lg::dict::compile( directory, directory / "out.lgd" ).has_value() );
	}

	const test::Registrar corrupt_files( "rejects corrupt files", &corruptFiles );

	const test::Registrar too_many_records( "rejects a dictionary with too many entries", [] {
		const auto directory = test::scratch( "too-many" );
		const auto refused   = [&]( const std::filesystem::path& source, std::uint64_t limit ) {
			const bool ok = lg::dict::compile( source, directory / "out.lgd", { .max_records = limit } ).has_value();
			test::expect( ok || ( !std::filesystem::exists( directory / "out.lgd" ) && !std::filesystem::exists( directory / "out.lgd.tmp" ) ) );
			return !ok;
		};
		test::expect( refused( test::fixtureDirectory(), 5 ) );

		// Three rows, with brackets in their text, and six entries: each term has one definition.
		std::ofstream( directory / "index.json" ) << R"({"title":"rows","format":3,"revision":"1"})";
		std::ofstream( directory / "term_bank_1.json" ) << R"([["[[","","","",0,["\"[a"],1,""],["b]","","","",0,["b"],1,""],["c","","","",0,["c"],1,""]])";
		test::expect( refused( directory, 2 ) && refused( directory, 5 ) && !refused( directory, 6 ) );
	} );

	const test::Registrar repeated_bank( "reads a bank named twice in an archive once", [] {
		const auto    path = test::scratch( "repeated-bank" ) / "twice.zip";
		lg::ZipWriter zip( path );
		const auto    add = [&]( std::string_view name, std::string_view text ) { test::expect( zip.add( name, std::as_bytes( std::span( text ) ) ).has_value() ); };
		add( "index.json", R"({"title":"twice","format":3,"revision":"1"})" );
		add( "term_bank_1.json", R"([["a","","","",0,["a"],1,""]])" );
		add( "term_bank_1.json", R"([["b","","","",0,["b"],1,""]])" );
		test::expect( zip.close().has_value() );
		const auto summary = lg::dict::compile( path, path.parent_path() / "out.lgd" );
		test::expect( summary.has_value() && summary->terms == 1 );
	} );

	const test::Registrar kept_text( "keeps no more text in memory for an import than allowed", [] {
		const auto directory = test::scratch( "kept-text" );
		std::ofstream( directory / "index.json" ) << R"({"title":"kept","format":3,"revision":"1"})";
		std::ofstream( directory / "tag_bank_1.json" ) << R"([["n","partOfSpeech",0,"noun",0]])";
		std::ofstream( directory / "term_bank_1.json" ) << R"([["same","x","","",0,["1"],1,""],["same","y","","",0,["2"],2,""]])";
		const auto imported = [&]( std::size_t most ) {
			const auto file = directory / std::format( "{}.lgd", most );
			test::expect( lg::dict::compile( directory, file, { .max_kept_text = most } ).has_value() );
			return lg::dict::Dictionary::open( file );
		};
		const auto shared   = imported( lg::dict::ImportOptions{}.max_kept_text );
		const auto repeated = imported( 0 );
		if ( !test::expect( shared.has_value() && repeated.has_value() ) )
		{
			return;
		}
		const auto offsets = []( const lg::dict::Dictionary& d ) { return std::pair( d.terms()[0].expression.offset, d.terms()[1].expression.offset ); };
		test::expect( offsets( **shared ).first == offsets( **shared ).second && ( *shared )->findTag( "n" ) != nullptr );
		test::expect( offsets( **repeated ).first != offsets( **repeated ).second && ( *repeated )->findTag( "n" ) == nullptr );
		test::expect( containsTerm( **repeated, "same", "same" ) && ( *repeated )->findTerms( "same" ).size() == 2 );
	} );

	const test::Registrar update_title( "an update cannot take the place of a dictionary from elsewhere", [] {
		const auto                      directory = test::scratch( "update-title" );
		const lg::dict::DictionaryStore store( directory / "store" );
		const auto                      source = [&]( std::string_view name, std::string_view title, std::string_view index, std::string_view revision ) {
			const auto folder = directory / name;
			std::filesystem::create_directories( folder );
			std::ofstream( folder / "index.json" ) << std::format( R"({{"title":"{}","format":3,"revision":"{}","isUpdatable":true,"indexUrl":"https://{}/index.json","downloadUrl":"https://{}/a.zip"}})", title, revision, index, index );
			std::ofstream( folder / "term_bank_1.json" ) << R"([["a","","","",0,["a"],1,""]])";
			return folder;
		};
		test::expect( store.install( source( "words", "Words", "words.example", "1" ), {}, false ).has_value() );
		test::expect( store.install( source( "names", "Names [1]", "names.example", "1" ), {}, false ).has_value() );
		test::expect( store.install( source( "names-2", "Names [2]", "names.example", "2" ), {}, false ).has_value() );

		const auto forged = source( "forged", "Words", "names.example", "3" );
		test::expect( !store.install( forged, {}, true, "Names [1]" ).has_value() );
		const auto kept = lg::dict::Dictionary::open( store.fileFor( "Words" ) );
		test::expect( kept.has_value() && ( *kept )->info().revision == "1" );
		// A new title, its own title, and that of another edition of itself.
		test::expect( store.install( source( "names-3", "Names [3]", "names.example", "3" ), {}, true, "Names [1]" ).has_value() );
		test::expect( store.install( source( "words-2", "Words", "words.example", "2" ), {}, true, "Words" ).has_value() );
		test::expect( store.install( source( "names-2b", "Names [2]", "names.example", "2b" ), {}, true, "Names [1]" ).has_value() );
	} );

	const test::Registrar markup_size( "a small definition cannot ask for a huge popup", [] {
		std::string items;
		for ( int i = 0; i < 1000; ++i )
		{
			items += i == 0 ? R"({"tag":"li","data":{"class":"a"},"content":"x"})" : R"(,{"tag":"li","data":{"class":"a"},"content":"x"})";
		}
		const std::string long_word( 100'000, 'x' );
		const auto        styles = lg::dict::StyleSheet::parse( "[data-sc-class=\"a\"]{color:" + long_word + "}" );
		const auto        render = [&]( std::string_view content, lg::dict::Markup format ) {
			std::string out;
			lg::dict::renderGlossary( out, GlossKind::StructuredContent, content, { .format = format, .styles = &styles } );
			return out;
		};
		for ( const auto format : { lg::dict::Markup::Plain, lg::dict::Markup::Pango, lg::dict::Markup::Html } )
		{
			test::expect( render( std::format( R"({{"tag":"ul","style":{{"listStyleType":"{}"}},"content":[{}]}})", long_word, items ), format ).size() < 100'000 );
		}
		test::expectEqual( render( R"({"tag":"ul","style":{"listStyleType":"\"➡️ \""},"content":{"tag":"li","content":"x"}})", lg::dict::Markup::Plain ), std::string( "➡️ x" ) );

		// Whatever makes it large, it ends, with every tag closed.
		const std::string text( 1U << 20U, 'x' );
		std::string       large;
		for ( int i = 0; i < 16; ++i )
		{
			large += ( i == 0 ? R"({"tag":"span","content":")" : R"(,{"tag":"span","content":")" ) + text + "\"}";
		}
		const auto html  = render( R"({"tag":"div","content":[)" + large + "]}", lg::dict::Markup::Html );
		const auto count = [&]( std::string_view tag ) {
			std::size_t found = 0;
			for ( auto at = html.find( tag ); at != std::string::npos; at = html.find( tag, at + 1 ) )
			{
				++found;
			}
			return found;
		};
		test::expect( html.size() > text.size() && html.size() < 8 * text.size() && html.ends_with( "</div>" ) );
		test::expectEqual( count( "<span" ), count( "</span>" ) );

		std::string many;
		for ( int i = 0; i < 10'000; ++i )
		{
			many += std::format( "[data-sc-class=\"c{}\"]{{color:red}}", i );
		}
		const auto          sheet = lg::dict::StyleSheet::parse( many );
		lg::dict::TextStyle first;
		lg::dict::TextStyle last;
		sheet.apply( "span", {}, "c0", first );
		sheet.apply( "span", {}, "c9999", last );
		test::expect( first.foreground == "red" && last.plain() );
	} );

	const test::Registrar structured_content( "structured content rendering", [] {
		constexpr std::string_view content =
				R"({"tag":"ul","content":[{"tag":"li","content":"to live on"},{"tag":"li","content":{"tag":"span","data":{"content":"note"},"content":"figurative"}}]})";

		std::string plain;
		lg::dict::renderGlossary( plain, GlossKind::StructuredContent, content, { .format = lg::dict::Markup::Plain } );
		test::expectEqual( plain, std::string( "• to live on\n• figurative" ) );

		const auto styles =
				lg::dict::StyleSheet::parse( R"(span[data-sc-content="note"] { color: #ff0000; font-weight: bold; } div[data-sc-content="x"] { & ul { color: red; } })" );
		std::string pango;
		lg::dict::renderGlossary( pango, GlossKind::StructuredContent, content, { .format = lg::dict::Markup::Pango, .styles = &styles } );
		test::expect( pango.contains( "foreground=\"#ff0000\"" ) && pango.contains( "weight=\"bold\"" ) );

		// Markup Pango rejects would show the whole definition as raw tags.
		const auto  keywords = lg::dict::StyleSheet::parse( R"(span[data-sc-content="note"] { background: none; color: inherit; })" );
		std::string rejected;
		lg::dict::renderGlossary( rejected, GlossKind::StructuredContent, content, { .format = lg::dict::Markup::Pango, .styles = &keywords } );
		lg::dict::renderGlossary(
				rejected,
				GlossKind::StructuredContent,
				R"([{"tag":"span","style":{"fontSize":"1e30em","backgroundColor":"transparent"},"content":"a"},{"tag":"span","style":{"fontSize":"0.4%"},"content":"b"},{"tag":"span","style":{"fontSize":"nanem"},"content":"c"}])",
				{ .format = lg::dict::Markup::Pango }
		);
		test::expect( !rejected.contains( "inherit" ) && !rejected.contains( "none" ) && !rejected.contains( "transparent" ) );
		test::expect( rejected.contains( "size=\"300%\"" ) && rejected.contains( "size=\"50%\"" ) && !rejected.contains( "size=\"-" ) );

		std::string html;
		lg::dict::renderGlossary( html, GlossKind::Text, "a < b & \"c\"", { .format = lg::dict::Markup::Html } );
		test::expectEqual( html, std::string( "a &lt; b &amp; &quot;c&quot;" ) );

		std::string tags;
		lg::dict::renderGlossary( tags, GlossKind::StructuredContent, R"([{"tag":"span","data":{"class":"tag"},"content":"n"},{"tag":"span","data":{"class":"tag"},"content":"vt"}])", { .format = lg::dict::Markup::Html } );
		test::expect( tags.contains( "&nbsp;n&nbsp;</span> " ) && tags.contains( "&nbsp;vt&nbsp;</span> " ) );

		std::string ruby;
		lg::dict::renderGlossary( ruby, GlossKind::StructuredContent, R"({"tag":"ruby","content":["食",{"tag":"rt","content":"た"}]})", { .format = lg::dict::Markup::Html } );
		test::expect( ruby.contains( "(た)" ) && !ruby.contains( "<rt" ) );

		std::string links;
		lg::dict::renderGlossary( links, GlossKind::StructuredContent, R"([{"tag":"a","href":"https://example.org/a","content":"web"},{"tag":"a","href":"?query=食べる","content":"word"},{"tag":"a","href":"javascript:x","content":"script"},{"tag":"a","href":"file://host/share","content":"share"},{"tag":"a","href":"?file=//host/share","content":"other"},{"tag":"span","title":"<img src=\"file://host/x\">","content":"tip"},{"tag":"span","title":"noun","content":"n"}])", { .format = lg::dict::Markup::Html } );
		test::expect( links.contains( "href=\"https://example.org/a\"" ) && links.contains( "href=\"?query=" ) && links.contains( "title=\"noun\"" ) );
		test::expect( links.contains( "script" ) && !links.contains( "javascript:" ) && !links.contains( "file" ) );

		// Jitendex: numbered senses, each a list of glosses.
		std::string nested;
		lg::dict::renderGlossary( nested, GlossKind::StructuredContent, R"({"tag":"ol","content":{"tag":"li","content":{"tag":"ul","content":[{"tag":"li","content":"to eat"},{"tag":"li","content":"to live on"}]}}})", { .format = lg::dict::Markup::Plain } );
		test::expectEqual( nested, std::string( "1. • to eat\n\u2003• to live on" ) );

		// Wiktionary: grammar and examples in collapsed sections, which only the settings application shows.
		constexpr std::string_view sections =
				R"([{"tag":"details","content":[{"tag":"summary","content":"Grammar"},"f inan"]},"book",{"tag":"details","open":true,"content":[{"tag":"summary","content":"Usage"},"common"]}])";
		std::string closed;
		lg::dict::renderGlossary( closed, GlossKind::StructuredContent, sections, { .format = lg::dict::Markup::Plain } );
		test::expectEqual( closed, std::string( "book\nUsage\ncommon" ) );
		std::string all;
		lg::dict::renderGlossary( all, GlossKind::StructuredContent, sections, { .format = lg::dict::Markup::Html } );
		test::expect( all.contains( "Grammar" ) && all.contains( "f inan" ) );
	} );

} // namespace
