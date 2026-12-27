#include "Test.h"

#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Process.h>
#include <lexiglance/core/Zip.h>
#include <lexiglance/dictionary/DictionaryStore.h>
#include <lexiglance/dictionary/Importer.h>
#include <lexiglance/dictionary/SearchKey.h>
#include <lexiglance/language/Addon.h>
#include <lexiglance/language/Language.h>
#include <lexiglance/translate/Local.h>

#include <algorithm>
#include <cstdlib>
#include <format>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace lg    = lexiglance;
namespace test  = lexiglance::test;
namespace addon = lexiglance::lang::addon;
namespace fs    = std::filesystem;

namespace
{

	// A home of its own for what a test installs; the languages are those built in again after it.
	class Home
	{
	public:
		explicit Home( std::string_view name ) :
			folder( test::scratch( name ) )
		{
			if ( const char* was = std::getenv( "LEXIGLANCE_HOME" ) )
			{
				before_ = was;
			}
			set( folder.string() );
			lg::lang::reload();
		}

		~Home()
		{
			set( before_ );
			lg::lang::reload();
		}

		Home( const Home& )            = delete;
		Home& operator=( const Home& ) = delete;
		Home( Home&& )                 = delete;
		Home& operator=( Home&& )      = delete;

		fs::path folder;

	private:
		static void set( const std::string& value )
		{
#ifdef _WIN32
			_putenv_s( "LEXIGLANCE_HOME", value.c_str() );
#else
			value.empty() ? ::unsetenv( "LEXIGLANCE_HOME" ) : ::setenv( "LEXIGLANCE_HOME", value.c_str(), 1 );
#endif
		}

		std::string before_;
	};

	std::string read( const fs::path& file )
	{
		std::ifstream in( file, std::ios::binary );
		return { std::istreambuf_iterator<char>( in ), std::istreambuf_iterator<char>() };
	}

	fs::path write( const fs::path& file, std::string_view text )
	{
		fs::create_directories( file.parent_path() );
		std::ofstream( file, std::ios::binary ) << text;
		return file;
	}

	fs::path zip( const fs::path& file, std::initializer_list<std::pair<std::string_view, std::string_view>> entries )
	{
		lg::ZipWriter writer( file );
		for ( const auto& [name, text] : entries )
		{
			test::expect( writer.add( name, std::as_bytes( std::span( text ) ) ).has_value() );
		}
		test::expect( writer.close().has_value() );
		return file;
	}

	std::string problem( const fs::path& file )
	{
		const auto opened = addon::Addon::open( file );
		return opened ? std::string() : opened.error().message.english;
	}

	const lg::lang::Language* language( std::string_view code )
	{
		return lg::lang::findLanguage( code );
	}

	constexpr std::string_view spanish    = R"({"code":"es","name":"Spanish","author":"Ana","version":"1.0","script":["0041-005A","0061-007A","00C0-00FF"],"folds":{"é":"e"},"ocr":{"tesseract":"spa"}})";
	constexpr std::string_view recogniser = "\x08\x07 weights \x0A\x09"
											"character\x12\x03"
											"a\nb";
	constexpr std::string_view weights    = "\x08\x07 weights";

	const test::Registrar reading_again( "languages are read again without a restart", [] {
		const Home  home( "language-reload" );
		const auto* greek  = language( "el" );
		const auto  before = lg::lang::languages();
		test::expect( greek != nullptr && language( "es" ) == nullptr );
		test::expect( !lg::lang::reload() );
		test::expect( lg::lang::languages().data() == before.data() );
		test::expectEqual( lg::dict::searchKey( "café" ), std::string() );

		const auto file = write( lg::lang::languagesDirectory() / "mine.json", spanish );
		test::expect( lg::lang::reload() );
		const auto* added = language( "es" );
		test::expect( added != nullptr && added->name() == "Spanish" );
		// What did not change is the same object, and the list from before still stands.
		test::expect( language( "el" ) == greek );
		test::expect( before.size() + 1 == lg::lang::languages().size() && std::ranges::contains( before, greek ) );
		test::expectEqual( lg::dict::searchKey( "café" ), std::string( "cafe" ) );
		test::expect( !lg::lang::reload() );

		write( file, R"({"code":"es","name":"Castilian","script":["0061-007A"],"off_until_chosen":true})" );
		test::expect( lg::lang::reload() );
		// Adding it was choosing it.
		test::expect( !language( "es" )->offUntilChosen() );
		test::expect( language( "es" )->name() == "Castilian" && added->name() == "Spanish" );

		// A mistake is told, and the language is gone until it is right again.
		write( file, R"({"code":"es","script":["what"]})" );
		test::expect( lg::lang::reload() );
		test::expect( language( "es" ) == nullptr );
		test::expectEqual( lg::lang::ownLanguages().size(), std::size_t{ 1 } );
		test::expect( lg::lang::ownLanguages().front().problem.english.contains( "what" ) );
		write( file, "{" );
		test::expect( lg::lang::reload() );
		test::expect( lg::lang::ownLanguages().front().code.empty() && !lg::lang::ownLanguages().front().problem.empty() );

		// A built-in one replaced keeps its place, and is itself again afterwards.
		write( file, R"({"code":"el","name":"Old Greek","script":["0370-03FF"]})" );
		test::expect( lg::lang::reload() );
		test::expect( language( "el" )->name() == "Old Greek" && lg::lang::languages().size() == before.size() && lg::lang::builtIn( "el" ) );
		write( lg::lang::languagesDirectory() / "other.json", R"({"code":"el","name":"New Greek","script":["0370-03FF"]})" );
		test::expect( lg::lang::reload() );
		test::expect( language( "el" )->name() == "New Greek" );
		test::expect( lg::lang::ownLanguages().front().problem.english.contains( "other.json" ) && lg::lang::ownLanguages().back().problem.empty() );
		fs::remove_all( lg::lang::languagesDirectory() );
		test::expect( lg::lang::reload() );
		test::expect( language( "el" )->name() == "Greek" && lg::lang::ownLanguages().empty() );
	} );

	const test::Registrar add_on_round( "a language add-on is installed, shared and removed", [] {
		const Home home( "language-addon" );
		const auto file = zip( home.folder / "spanish.zip", {
																	{ "spanish-main/", "" },
																	{ "spanish-main/language.json", spanish },
																	{ "spanish-main/recogniser.onnx", recogniser },
																	{ "spanish-main/translation/config.json", "{}" },
																	{ "spanish-main/translation/tokenizer.json", "{}" },
																	{ "spanish-main/translation/encoder_model_quantized.onnx", weights },
																	{ "spanish-main/translation/decoder_model_merged_quantized.onnx", weights },
																	{ "spanish-main/dictionaries/../../../evil.zip", "x" },
																	{ "spanish-main/dictionaries/words.zip", read( test::fixtureZip() ) },
																	{ "spanish-main/README.md", "hello" },
																	{ "__MACOSX/spanish-main/._language.json", "x" },
																	{ "../../escape.json", "x" },
															} );
		test::expect( addon::holdsLanguage( file ) && !addon::holdsLanguage( test::fixtureZip() ) );
		{
			auto opened = addon::Addon::open( file );
			if ( !test::expect( opened.has_value() ) )
			{
				test::expectEqual( opened.error().message.english, std::string() );
				return;
			}
			const auto& contents = opened->contents();
			test::expect( contents.code == "es" && contents.name == "Spanish" && contents.author == "Ana" && contents.hasModels() );
			test::expectEqual( contents.dictionaries.size(), std::size_t{ 1 } );
			test::expectEqual( contents.ignored, std::size_t{ 3 } );
			test::expect( contents.replaces.empty() && contents.downloads.empty() );
			// Nothing is in place before it is installed, and there is room for one at a time.
			test::expect( language( "es" ) == nullptr && !fs::exists( lg::lang::languagesDirectory() / "es.json" ) );
			test::expect( problem( file ).contains( "another language add-on" ) );
			const auto dictionaries = opened->install();
			test::expect( dictionaries.has_value() && dictionaries->size() == 1 && read( dictionaries->front() ) == read( test::fixtureZip() ) );
		}
		const auto* added = language( "es" );
		if ( !test::expect( added != nullptr ) )
		{
			return;
		}
		test::expect( added->ocrModels().bundled() && added->ocrModels().tesseract == "spa" );
		test::expect( fs::exists( lg::paths::ocrDir() / "paddle" / added->ocrModels().paddleFile() ) );
		test::expect( added->translationModel().bundled() && added->translationModel().compactOnly() && added->translationModel().credit == "Ana" );
		test::expect( fs::exists( lg::paths::translationDir() / added->translationModel().directory() / "config.json" ) );
		test::expect( !fs::exists( lg::paths::dataDir() / "language-addon.part" ) );
		const auto escaped = std::ranges::count_if( fs::recursive_directory_iterator( home.folder ), []( const auto& entry ) { return entry.path().filename() == "evil.zip" || entry.path().filename() == "escape.json"; } );
		test::expect( escaped == 0 && !fs::exists( home.folder.parent_path() / "escape.json" ) );

		// Shared with its models it is the same language again; without them, one that does not ask for them.
		const auto own    = lg::lang::ownLanguages().front();
		const auto models = addon::installedModels( *added );
		test::expect( models.recogniser == recogniser.size() && models.translation > 0 );
		// Weights whose download stopped halfway stay out of it.
		write( lg::paths::translationDir() / added->translationModel().directory() / "encoder_model.onnx", weights );
		test::expectEqual( addon::installedModels( *added ).translation, models.translation );
		test::expect( addon::share( own, home.folder / "whole.zip", true, true ).has_value() );
		test::expect( addon::share( own, home.folder / "bare.zip", false, false ).has_value() );
		{
			const auto whole = addon::Addon::open( home.folder / "whole.zip" );
			test::expect( whole && whole->contents().recogniser == models.recogniser && whole->contents().translation == models.translation );
			test::expect( whole && whole->contents().replaces.size() == 1 && whole->contents().replaces.front().english.contains( "Spanish 1.0 by Ana" ) );
		}
		{
			auto bare = addon::Addon::open( home.folder / "bare.zip" );
			test::expect( bare && bare->contents().replaces.size() == 2 && bare->contents().replaces.back().english.contains( "deleted" ) );
			test::expect( bare && !bare->contents().hasModels() && bare->install().has_value() );
		}
		// One of its dictionaries takes the place of an installed one of the same title, which is said before.
		test::expect( lg::dict::DictionaryStore( lg::paths::dictionariesDir() ).install( test::fixtureZip(), {}, false ).has_value() );
		{
			const auto again = addon::Addon::open( file );
			test::expect( again && again->contents().replaces.size() == 2 && again->contents().replaces.back().english.starts_with( "The installed dictionary" ) );
		}
		// The models of the earlier one went with it.
		test::expect( !addon::bringsModels( "es" ) );
		test::expect( language( "es" )->ocrModels().paddle.empty() && language( "es" )->translationModel().empty() );
		test::expect( !fs::exists( lg::paths::ocrDir() / "paddle" / "rec-addon-es.onnx" ) && !fs::exists( lg::paths::translationDir() / "addon-es" ) );

		{
			auto whole = addon::Addon::open( home.folder / "whole.zip" );
			test::expect( whole && whole->install().has_value() && addon::bringsModels( "es" ) );
		}
		test::expect( addon::remove( lg::lang::ownLanguages().front() ).has_value() );
		test::expect( language( "es" ) == nullptr && lg::lang::ownLanguages().empty() );
		test::expect( !fs::exists( lg::paths::ocrDir() / "paddle" / "rec-addon-es.onnx" ) && !fs::exists( lg::paths::translationDir() / "addon-es" ) );
	} );

	const test::Registrar add_on_removal( "removing a language keeps the models others use", [] {
		const Home home( "language-addon-shared" );
		const auto eslav = write( lg::paths::ocrDir() / "paddle" / "rec-eslav_PP-OCRv5_rec_mobile.onnx", weights );
		const auto extra = write( lg::paths::ocrDir() / "paddle" / "rec-ka.onnx", weights );
		const auto best  = write( lg::paths::ocrDir() / "best" / "kat.traineddata", "x" );
		const auto file  = write( home.folder / "mine.json", R"({"code":"be","script":["0400-052F"],"ocr":{"paddle":"PP-OCRv5/rec/eslav_PP-OCRv5_rec_mobile.onnx"}})" );
		const auto other = write( home.folder / "other.json", R"({"code":"ka","script":["10A0-10FF"],"ocr":{"paddle":"x/ka.onnx","tesseract":"kat"}})" );
		// The model Japanese had before translates until its own is downloaded.
		const auto older = write( lg::paths::translationDir() / "opus-mt-ja-en" / "config.json", "{}" );
		const auto third = write( home.folder / "third.json", R"({"code":"ain","script":["30A0-30FF"],"translation":{"model":"Xenova/opus-mt-ja-en"}})" );
		for ( const auto& path : { file, other, third } )
		{
			auto opened = addon::Addon::open( path );
			test::expect( opened && opened->contents().downloads.size() == 1 && opened->install().has_value() );
		}
		while ( !lg::lang::ownLanguages().empty() )
		{
			test::expect( addon::remove( lg::lang::ownLanguages().front() ).has_value() );
		}
		// Russian reads with the first; nobody with the others.
		test::expect( fs::exists( eslav ) && !fs::exists( extra ) && !fs::exists( best ) );
		test::expect( fs::exists( older ) );
	} );

	const test::Registrar add_on_downloads( "an add-on shows every address it downloads from", [] {
		const Home home( "language-addon-downloads" );
		const auto title  = lg::dict::readTitle( test::fixtureZip() ).value_or( "" );
		const auto file   = std::format( R"({{"code":"es","script":["0061"],"translation":{{"model":"x/m"}},"dictionaries":[{{"title":"{}","download":"https://huggingface.co/x/m"}}]}})", title );
		const auto opened = addon::Addon::open( zip( home.folder / "x.zip", { { "language.json", file }, { "dictionaries/a.zip", read( test::fixtureZip() ) } } ) );
		// The dictionary that comes with it is not one of them, but does not take the model's line along.
		test::expect( opened && opened->contents().downloads == std::vector<std::pair<lg::text::Both, std::string>>{ { "Translation model", "https://huggingface.co/x/m" } } );
	} );

	const test::Registrar add_on_folders( "removing a language keeps the language models beside its own", [] {
		const Home home( "language-addon-llm" );
		const auto own  = write( lg::translate::localModelPath( "mine.gguf" ), "GGUF" );
		const auto file = write( home.folder / "mine.json", R"({"code":"xx","script":["0061-007A"],"translation":{"model":"someone/llm"}})" );
		{
			auto opened = addon::Addon::open( file );
			test::expect( opened && opened->contents().downloads.empty() && opened->install().has_value() );
		}
		test::expect( language( "xx" ) != nullptr && addon::remove( lg::lang::ownLanguages().front() ).has_value() );
		test::expect( fs::exists( own ) );
	} );

	const test::Registrar add_on_failure( "an add-on that cannot be installed changes nothing", [] {
		const Home home( "language-addon-failure" );
		const auto old = write( lg::lang::languagesDirectory() / "old.json", spanish );
		lg::lang::reload();
		auto opened = addon::Addon::open( zip( home.folder / "es.zip", { { "language.json", R"({"code":"es","name":"New","script":["0061-007A"]})" }, { "recogniser.onnx", recogniser } } ) );
		if ( !test::expect( opened.has_value() ) )
		{
			return;
		}
		// Something in the way of the last step.
		write( home.folder / "data" / "ocr", "a file where a folder should be" );
		const auto installed = opened->install();
		test::expect( !installed.has_value() );
		test::expect( read( old ) == spanish && !fs::exists( lg::lang::languagesDirectory() / "es.json" ) );
		test::expect( language( "es" ) != nullptr && language( "es" )->name() == "Spanish" );
	} );

	const test::Registrar add_on_refusals( "what no language add-on may be", [] {
		const Home home( "language-addon-refused" );
		const auto file = home.folder / "x.zip";
		const auto json = [&]( std::string_view text ) { return problem( write( home.folder / "x.json", text ) ); };
		test::expect( !problem( home.folder / "missing.zip" ).empty() && !json( "[]" ).empty() && !json( "{" ).empty() );
		test::expect( problem( zip( file, { { "a/b/language.json", spanish } } ) ).contains( "there is no language.json" ) );
		test::expect( problem( zip( file, { { "language.json", spanish }, { "language.json", spanish } } ) ).contains( "twice" ) );
		test::expect( json( std::string( 2U << 20U, ' ' ) ).contains( "too large" ) );
		for ( const std::string_view code : { "", "e", "../x", "ES", "a/b", "1a", "con.txt", "abcdefghijklmnopqr" } )
		{
			test::expect( json( std::format( R"({{"code":"{}","script":["0061-007A"]}})", code ) ).contains( "code" ) );
		}
		test::expect( json( R"({"code":"es"})" ).contains( "script" ) );
		test::expect( json( R"({"code":"es","name":"a\nb","script":["0061"]})" ).contains( "name" ) );
		test::expect( json( R"({"code":"es","name":"<b>a</b>","script":["0061"]})" ).contains( "name" ) );
		test::expect( json( R"({"code":"es","script":["0061"],"dictionaries":[{"download":"file:///etc/passwd"}]})" ).contains( "https" ) );
		test::expect( json( R"({"code":"es","script":["0061"],"homepage":"http://example.org"})" ).contains( "https" ) );
		for ( const std::string_view text : { "a\\nb", "a\\u202eb", "a\\u2028b" } )
		{
			test::expect( json( std::format( R"({{"code":"es","script":["0061"],"dictionaries":[{{"name":"{}"}}]}})", text ) ).contains( "dictionaries" ) );
			test::expect( json( std::format( R"({{"code":"es","script":["0061"],"dictionaries":[{{"title":"{}"}}]}})", text ) ).contains( "dictionaries" ) );
			test::expect( json( std::format( R"({{"code":"es","script":["0061"],"dictionaries":[{{"download":"https://{}"}}]}})", text ) ).contains( "https" ) );
			const auto dictionary = zip( home.folder / "titled.zip", { { "index.json", std::format( R"({{"title":"{}","format":3,"revision":"1"}})", text ) } } );
			test::expect( problem( zip( file, { { "language.json", spanish }, { "dictionaries/a.zip", read( dictionary ) } } ) ).contains( "dictionaries" ) );
		}
		// The folder of another language's model, and of the one it had before, however written.
		for ( const std::string_view model : { "x/fugumt-ja-en-onnx", "x/FUGUMT-JA-EN-ONNX", "x/Opus-MT-ja-en" } )
		{
			test::expect( json( std::format( R"({{"code":"es","script":["0061"],"translation":{{"model":"{}"}}}})", model ) ).contains( "folder" ) );
			test::expect( json( std::format( R"({{"code":"es","script":["0061"],"translation":{{"model":"x/own","replaces":[{{"model":"{}"}}]}}}})", model ) ).contains( "folder" ) );
		}
		test::expectEqual( json( R"({"code":"es","script":["0061"],"translation":{"model":"Kadonox/fugumt-ja-en-onnx","replaces":[{"model":"Xenova/opus-mt-ja-en"}]}})" ), std::string() );
		test::expect( problem( zip( file, { { "language.json", spanish }, { "recogniser.onnx", "MZ" } } ) ).contains( "not an ONNX model" ) );
		test::expect( problem( zip( file, { { "language.json", spanish }, { "recogniser.onnx", weights } } ) ).contains( "character" ) );
		test::expect( problem( zip( file, { { "language.json", R"({"code":"ja"})" }, { "recogniser.onnx", recogniser } } ) ).contains( "built into" ) );
		test::expect( problem( zip( file, { { "language.json", spanish }, { "translation/config.json", "{}" }, { "translation/tokenizer.json", "{}" } } ) ).contains( "no model" ) );
		test::expect( problem( zip( file, { { "language.json", spanish }, { "translation/config.json", "{}" }, { "translation/tokenizer.json", "{}" }, { "translation/encoder_model.onnx", weights } } ) ).contains( "both" ) );
		test::expect( problem( zip( file, { { "language.json", spanish }, { "translation/config.json", "x" } } ) ).contains( "config.json" ) );
		test::expect( problem( zip( file, { { "language.json", spanish }, { "dictionaries/a.zip", "x" } } ) ).contains( "not a Yomitan dictionary" ) );
		test::expect( lg::lang::ownLanguages().empty() && !fs::exists( lg::lang::languagesDirectory() ) );
		// Dictionaries alone are enough for one that comes as code.
		test::expectEqual( json( R"({"code":"ja","dictionaries":[{"title":"x","download":"https://example.org/x.zip"}]})" ), std::string() );
	} );

	const test::Registrar new_language( "a language made from an alphabet", [] {
		const Home  home( "language-new" );
		const auto  all    = addon::alphabets();
		const auto  script = [&]( std::string_view name ) { return &*std::ranges::find( all, name, &addon::Alphabet::script ); };
		std::size_t number = 0;
		for ( const addon::Alphabet& alphabet : all )
		{
			const std::string code = std::format( "x{:02}", ++number );
			test::expectEqual( problem( write( home.folder / "x.json", addon::compose( { .code = code, .name = "Mine", .alphabet = &alphabet, .letters = "ж", .dictionary = true } ) ) ), std::string() );
		}
		auto opened = addon::Addon::open( write( home.folder / "ar.json", addon::compose( { .code = "ar", .name = "Arabic", .alphabet = script( "Arab" ), .letters = "پ ٹ", .sample = "العربية", .tesseract = "ara", .dictionary = true } ) ) );
		test::expect( opened && opened->contents().downloads.size() == 2 && opened->install().has_value() );
		const auto* arabic = language( "ar" );
		if ( !test::expect( arabic != nullptr ) )
		{
			return;
		}
		test::expect( arabic->isScriptCharacter( U'ع' ) && !arabic->isScriptCharacter( U'،' ) && arabic->separatesWords() && arabic->sampleText() == "العربية" );
		test::expect( arabic->ocrModels().tesseract == "ara" && arabic->distinctiveLetters() == U"پٹ" );
		// Vowel marks are searched without.
		test::expectEqual( lg::dict::searchKey( "كِتَاب" ), std::string( "كتاب" ) );
		test::expect( arabic->recommendedDictionaries().front().matches( "wty-ar-en" ) );

		test::expect( addon::tesseractName( "spa" ) == "spa" && addon::tesseractName( "yor" ) == "yor" && addon::tesseractName( "afr" ) == "afr" );
		test::expect( addon::tesseractName( "zzz" ).empty() && addon::tesseractName( "" ).empty() && addon::tesseractName( "r a" ).empty() );
		test::expectEqual( addon::codeFor( "Toki Pona" ), std::string( "toki-pona" ) );
		test::expectEqual( addon::codeFor( "Ancient (Attic) Greek dialect" ), std::string( "ancient-attic-gr" ) );
		test::expectEqual( addon::codeFor( "Русский" ), std::string() );
	} );

	const test::Registrar zip_streaming( "zip entries unpack to disk piece by piece", [] {
		const auto folder = test::scratch( "zip-extract" );
		const auto big    = [] {
			std::string text( 3'500'000, 'x' );
			for ( std::size_t i = 0; i < text.size(); i += 7 )
			{
				text[i] = static_cast<char>( i * 31 );
			}
			return text;
		}();
		write( folder / "big.bin", big );
		write( folder / "empty.bin", "" );
		{
			lg::ZipWriter writer( folder / "a.zip" );
			test::expect( writer.addFile( "big.bin", folder / "big.bin" ).has_value() && writer.addFile( "empty.bin", folder / "empty.bin" ).has_value() );
			test::expect( !fs::exists( folder / "a.zip" ) && writer.close().has_value() );
		}
		{
			// Never closed: nothing is left.
			lg::ZipWriter writer( folder / "b.zip" );
			test::expect( writer.add( "a", {} ).has_value() );
		}
		test::expect( !fs::exists( folder / "b.zip" ) && !fs::exists( folder / "b.zip.part" ) );
		const auto archive = lg::ZipArchive::open( folder / "a.zip" );
		test::expect( archive && archive->entries().size() == 2 );
		for ( const auto& entry : archive->entries() )
		{
			test::expect( archive->extract( entry, folder / "out" ).has_value() );
			test::expect( read( folder / "out" ) == read( folder / entry.name ) );
		}
		// Deflated entries the same, and one that lies about its size is refused.
		const auto fixture = lg::ZipArchive::open( test::fixtureZip() );
		for ( const auto& entry : fixture->entries() )
		{
			test::expect( fixture->extract( entry, folder / "out" ).has_value() && read( folder / "out" ) == fixture->read( entry ).value_or( "?" ) );
			auto lying = entry;
			lying.size = entry.size - 1;
			test::expect( entry.size == 0 || !fixture->extract( lying, folder / "out" ).has_value() );
		}
	} );

} // namespace
