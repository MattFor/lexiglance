#include <lexiglance/language/Addon.h>

#include "Defined.h"

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Log.h>
#include <lexiglance/core/MappedFile.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/core/Process.h>
#include <lexiglance/core/Utf8.h>
#include <lexiglance/core/Zip.h>
#include <lexiglance/dictionary/DictionaryStore.h>
#include <lexiglance/dictionary/Importer.h>
#include <lexiglance/translate/Model.h>

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <sstream>
#include <system_error>
#include <utility>

namespace lexiglance::lang::addon
{

	namespace fs = std::filesystem;

	namespace
	{

		constexpr std::string_view language_name   = "language.json";
		constexpr std::string_view recogniser_name = "recogniser.onnx";

		// What each file may unpack to, and all of them together.
		constexpr std::uint64_t megabyte         = 1U << 20U;
		constexpr std::uint64_t max_recogniser   = 256 * megabyte;
		constexpr std::uint64_t max_text         = 64 * megabyte; // config.json, tokenizer.json, source.spm
		constexpr std::uint64_t max_weights      = 2048 * megabyte;
		constexpr std::uint64_t max_dictionary   = 512 * megabyte;
		constexpr std::uint64_t max_addon        = 4096 * megabyte;
		constexpr std::size_t   max_dictionaries = 32;
		// Left free on the disk.
		constexpr std::uint64_t disk_margin = 256 * megabyte;

		constexpr std::array<std::string_view, 7> translation_names{
			translate::compact_files[0],
			translate::compact_files[1],
			translate::compact_files[2],
			translate::compact_files[3],
			translate::full_files[2],
			translate::full_files[3],
			translate::source_vocabulary,
		};

		constexpr std::string_view dictionary_title = text::mark( "the name of one of its dictionaries is too long, or has characters that it cannot have" );

		// The names of the models that come with an add-on, which no download has.
		std::string bundledName( std::string_view code )
		{
			return std::format( "addon-{}", code );
		}

		fs::path languageFile( std::string_view code )
		{
			return languagesDirectory() / std::format( "{}.json", code );
		}

		fs::path bundledRecogniser( std::string_view code )
		{
			return paths::ocrDir() / "paddle" / std::format( "rec-{}.onnx", bundledName( code ) );
		}

		fs::path bundledTranslation( std::string_view code )
		{
			return paths::translationDir() / bundledName( code );
		}

		// The code becomes part of file names, so of a few plain characters.
		bool plainCode( std::string_view code )
		{
			return code.size() >= 2 && code.size() <= 16 && code.front() >= 'a' && code.front() <= 'z' && code.find_first_not_of( "abcdefghijklmnopqrstuvwxyz0123456789-" ) == std::string_view::npos;
		}

		// Control characters, and those that break the line or turn the direction of the text around them.
		bool barred( char32_t c )
		{
			return c < U' ' || ( c >= 0x7F && c <= 0x9F ) || ( c >= 0x2028 && c <= 0x202E ) || ( c >= 0x2066 && c <= 0x2069 );
		}

		bool showable( std::string_view text, std::size_t longest )
		{
			return utf8::length( text ) <= longest && std::ranges::none_of( utf8::codepoints( text ), barred );
		}

		bool webAddress( std::string_view address )
		{
			return address.starts_with( "https://" ) && address.size() > 8 && !address.contains( ' ' ) && std::ranges::none_of( utf8::codepoints( address ), barred );
		}

		std::string readable( std::uint64_t bytes )
		{
			return bytes < 1'000'000 ? std::format( "{} KB", ( bytes + 999 ) / 1000 ) : std::format( "{} MB", ( bytes + 500'000 ) / 1'000'000 );
		}

		std::uint64_t sizeOf( const fs::path& file )
		{
			std::error_code ec;
			const auto      size = fs::file_size( file, ec );
			return ec ? 0 : size;
		}

		Result<std::string> readText( const fs::path& file, std::uint64_t limit )
		{
			if ( sizeOf( file ) > limit )
			{
				return fail( "{} is too large for what it is", file.filename().string() );
			}
			const std::ifstream in( file, std::ios::binary );
			std::ostringstream  text;
			text << in.rdbuf();
			if ( !in )
			{
				return fail( "cannot read {}", file.string() );
			}
			return text.str();
		}

		Result<> writeText( const fs::path& file, std::string_view text )
		{
			std::ofstream out( file, std::ios::binary | std::ios::trunc );
			out.write( text.data(), static_cast<std::streamsize>( text.size() ) );
			out.close();
			if ( !out )
			{
				return fail( "cannot write {}", file.string() );
			}
			return {};
		}

		// The language file with the models it names set to what is there: those that come with the add-on when they do;
		// and none in place of ones that came with another copy of it.
		std::string withModels( const json::Value& root, bool recogniser, std::uint64_t compact, std::uint64_t full )
		{
			const std::string name = bundledName( root["code"].asString() );
			json::Writer      out( true );
			const auto        copy = [&out]( const json::Member& member ) { out.key( member.key ).raw( json::serialize( member.value ) ); };
			out.beginObject();
			for ( const json::Member& member : root.members() )
			{
				if ( member.key != "ocr" && member.key != "translation" )
				{
					copy( member );
				}
			}
			const auto paddle = root["ocr"]["paddle"].asString();
			if ( recogniser || !root["ocr"].members().empty() )
			{
				out.key( "ocr" ).beginObject();
				if ( recogniser )
				{
					out.field( "paddle", name + ".onnx" );
				}
				else if ( paddle.contains( '/' ) )
				{
					out.field( "paddle", paddle );
				}
				for ( const json::Member& member : root["ocr"].members() )
				{
					if ( member.key != "paddle" )
					{
						copy( member );
					}
				}
				out.endObject();
			}
			const json::Value& translation = root["translation"];
			if ( compact + full > 0 )
			{
				out.key( "translation" ).beginObject().field( "model", name ).field( "size", compact ).field( "full_size", full );
				for ( const std::string_view key : { "credit", "homepage" } )
				{
					// Without one it would be credited to OPUS-MT.
					out.field( key, translation[key].asString( key == "credit" ? root["author"].asString( "the add-on's author" ) : std::string_view() ) );
				}
				out.endObject();
			}
			else if ( translation["model"].asString().contains( '/' ) )
			{
				out.key( "translation" ).raw( json::serialize( translation ) );
			}
			out.endObject();
			return out.take();
		}

		// What is in an add-on's zip that it can have, by the place each file is unpacked to.
		struct Listing
		{
			std::vector<std::pair<const ZipArchive::Entry*, std::string>> files;
			std::size_t                                                   ignored = 0;
		};

		// How far the names go that lead to its language.json: nothing, or a folder; none when there is no such file.
		std::optional<std::string> folderIn( const ZipArchive& archive )
		{
			std::optional<std::string> found;
			for ( const auto& entry : archive.entries() )
			{
				std::string name = entry.name;
				std::ranges::replace( name, '\\', '/' );
				const auto slash = name.find( '/' );
				const auto file  = slash == std::string::npos ? 0 : slash + 1;
				if ( std::string_view( name ).substr( file ) == language_name && ( !found || file < found->size() ) )
				{
					found = name.substr( 0, file );
				}
			}
			return found;
		}

		Result<Listing> listing( const ZipArchive& archive )
		{
			const auto folder = folderIn( archive );
			if ( !folder )
			{
				return fail( "there is no {} in it, at the top or in one folder", language_name );
			}
			Listing       out;
			std::uint64_t total        = 0;
			std::size_t   dictionaries = 0;
			for ( const auto& entry : archive.entries() )
			{
				std::string name = entry.name;
				std::ranges::replace( name, '\\', '/' );
				const auto base = name.substr( name.rfind( '/' ) + 1 );
				if ( base.empty() || base.starts_with( '.' ) || name.starts_with( "__MACOSX/" ) )
				{
					continue; // A folder, or what file managers leave in zips.
				}
				const auto below = name.starts_with( *folder ) ? std::string_view( name ).substr( folder->size() ) : std::string_view();

				std::string   target;
				std::uint64_t limit = 0;
				if ( below == language_name )
				{
					target = language_name;
					limit  = max_language_file;
				}
				else if ( below == recogniser_name )
				{
					target = recogniser_name;
					limit  = max_recogniser;
				}
				else if ( below.starts_with( "translation/" ) && std::ranges::contains( translation_names, below.substr( 12 ) ) )
				{
					target = below;
					limit  = below.ends_with( ".onnx" ) ? max_weights : max_text;
				}
				else if ( below.starts_with( "dictionaries/" ) && below.ends_with( ".zip" ) && !below.substr( 13 ).contains( '/' ) )
				{
					// Its own name in the zip is not used.
					target = std::format( "dictionaries/{}.zip", ++dictionaries );
					limit  = max_dictionary;
				}
				else
				{
					++out.ignored;
					continue;
				}
				if ( entry.size > limit )
				{
					return fail( "{} is larger than the {} allowed", below, readable( limit ) );
				}
				if ( std::ranges::contains( out.files, target, &std::pair<const ZipArchive::Entry*, std::string>::second ) )
				{
					return fail( "{} is in it twice", below );
				}
				total += entry.size;
				out.files.emplace_back( &entry, std::move( target ) );
			}
			if ( dictionaries > max_dictionaries )
			{
				return fail( "it has {} dictionaries, and {} at most are allowed", dictionaries, max_dictionaries );
			}
			if ( total > max_addon )
			{
				return fail( "it unpacks to {}, and {} at most is allowed", readable( total ), readable( max_addon ) );
			}
			std::error_code ec;
			if ( const auto space = fs::space( paths::dataDir(), ec ); !ec && total + disk_margin > space.available )
			{
				return fail( "it needs {} on the disk, which has {} free", readable( total + disk_margin ), readable( space.available ) );
			}
			return out;
		}

		// ONNX models are protocol buffers that begin with the format's version (field 1).
		Result<MappedFile> openModel( const fs::path& file )
		{
			auto mapped = MappedFile::open( file );
			if ( !mapped || !mapped->view().starts_with( '\x08' ) )
			{
				return fail( "{} is not an ONNX model", file.filename().string() );
			}
			return mapped;
		}

		Result<> checkRecogniser( const fs::path& file )
		{
			const auto model = openModel( file );
			if ( !model )
			{
				return std::unexpected( model.error() );
			}
			// The key of a metadata entry (field 1, nine bytes).
			if ( !model->view().contains( "\x0A\x09"
			                              "character" ) )
			{
				return fail( "{} has no character list in its metadata (\"character\"), as PaddleOCR's recognisers for RapidOCR have", recogniser_name );
			}
			return {};
		}

		// The sizes of its compact and full weights, with the files both share; an empty model when there is none.
		Result<std::pair<std::uint64_t, std::uint64_t>> checkTranslation( const fs::path& folder )
		{
			std::pair<std::uint64_t, std::uint64_t> sizes{ 0, 0 };
			std::error_code                         ec;
			if ( !fs::exists( folder, ec ) )
			{
				return sizes;
			}
			for ( const std::string_view name : { translate::compact_files[0], translate::compact_files[1] } )
			{
				const auto text = readText( folder / name, max_text );
				if ( !fs::exists( folder / name, ec ) || !text || !json::Document::parse( *text ) )
				{
					return fail( "translation/{} is missing or is not JSON", name );
				}
			}
			for ( const auto precision : { translate::Precision::Compact, translate::Precision::Full } )
			{
				const auto [encoder, decoder] = translate::weightFiles( precision );
				if ( fs::exists( folder / encoder, ec ) != fs::exists( folder / decoder, ec ) )
				{
					return fail( "translation/ needs both {} and {}", encoder, decoder );
				}
				if ( !fs::exists( folder / encoder, ec ) )
				{
					continue;
				}
				std::uint64_t& size = precision == translate::Precision::Full ? sizes.second : sizes.first;
				size                = sizeOf( folder / translate::source_vocabulary );
				for ( const std::string_view name : translate::modelFiles( precision ) )
				{
					if ( name.ends_with( ".onnx" ) )
					{
						if ( const auto model = openModel( folder / name ); !model )
						{
							return std::unexpected( model.error() );
						}
					}
					size += sizeOf( folder / name );
				}
			}
			if ( sizes.first + sizes.second == 0 )
			{
				return fail( "translation/ has no model: it needs {} and {}", translate::compact_files[2], translate::compact_files[3] );
			}
			return sizes;
		}

		// Moves files into place one after another, and back again when one cannot be.
		class Moves
		{
		public:
			Result<> move( const fs::path& from, const fs::path& to )
			{
				std::error_code ec;
				fs::create_directories( to.parent_path(), ec );
				fs::rename( from, to, ec );
				if ( ec )
				{
					undo();
					return fail( "cannot put {} in place: {}", to.string(), ec.message() );
				}
				done_.emplace_back( from, to );
				return {};
			}

		private:
			void undo()
			{
				for ( const auto& [from, to] : done_ | std::views::reverse )
				{
					std::error_code ec;
					fs::rename( to, from, ec );
					if ( ec )
					{
						log::error( "language add-on: cannot move {} back to {}: {}", to.string(), from.string(), ec.message() );
					}
				}
				done_.clear();
			}

			std::vector<std::pair<fs::path, fs::path>> done_;
		};

		text::Both withVersion( const OwnLanguage& own )
		{
			const std::string name = own.name + ( own.version.empty() ? std::string() : " " + own.version );
			return own.author.empty() ? text::Both( name ) : text::both( "{} by {}", name, own.author );
		}

		Contents contentsOf( const json::Value& root, const Language* language, std::vector<std::string> dictionaries )
		{
			Contents out{
				.code         = std::string( root["code"].asString() ),
				.name         = std::string( root["name"].asString( root["code"].asString() ) ),
				.author       = std::string( root["author"].asString() ),
				.version      = std::string( root["version"].asString() ),
				.homepage     = std::string( root["homepage"].asString() ),
				.dictionaries = std::move( dictionaries ),
			};
			for ( const OwnLanguage& own : ownLanguages() )
			{
				if ( own.code == out.code )
				{
					out.replaces.push_back( text::both( "{}, installed before", withVersion( own ) ) );
				}
			}
			if ( writtenInCode( out.code ) )
			{
				out.replaces.push_back( text::both( "The dictionaries and the translation model offered for the built-in {}", text::known( findLanguage( out.code )->name() ) ) );
			}
			else if ( out.replaces.empty() && builtIn( out.code ) )
			{
				out.replaces.push_back( text::both( "The built-in {}, which is back once this one is removed", text::known( findLanguage( out.code )->name() ) ) );
			}
			for ( const Recommendation& dictionary : recommendationsOf( root ) )
			{
				// One that comes with it needs no download.
				if ( !dictionary.download.empty() && std::ranges::none_of( out.dictionaries, [&]( const std::string& title ) { return dictionary.matches( title ); } ) )
				{
					out.downloads.emplace_back( dictionary.name.empty() ? dictionary.title : dictionary.name, dictionary.download );
				}
			}
			if ( const auto paddle = language != nullptr ? language->ocrModels().paddle : std::string_view(); paddle.contains( '/' ) )
			{
				out.downloads.emplace_back( text::both( "OCR model" ), paddleSource( paddle ).url );
			}
			if ( const TranslationModel model = translationModelOf( root ); model.repository.contains( '/' ) )
			{
				out.downloads.emplace_back( text::both( "Translation model" ), "https://huggingface.co/" + model.repository );
				if ( !model.vocabulary_repository.empty() )
				{
					out.downloads.emplace_back( text::both( "Vocabulary of the translation model" ), "https://huggingface.co/" + model.vocabulary_repository );
				}
			}
			return out;
		}

		// What only an add-on's language file has to be, over any other: it comes from somebody else, and its name and
		// addresses are put before the person who is to decide.
		Result<> checkFields( const json::Value& root )
		{
			if ( const auto code = root["code"].asString(); !plainCode( code ) )
			{
				return fail( R"("{}" cannot be a language's code: that is 2 to 16 small letters, digits or hyphens, a letter first)", utf8::prefix( code, 40 ) );
			}
			for ( const std::string_view key : { "name", "author", "version", "homepage" } )
			{
				const auto text = root[key].asString();
				// The name goes into marked-up text.
				if ( !showable( text, key == "homepage" ? 200 : 60 ) || ( key == "name" && text.find_first_of( "<>&" ) != std::string_view::npos ) )
				{
					return fail( R"(its "{}" is too long, or has characters that it cannot have)", key );
				}
			}
			std::vector<std::string_view> links{ root["homepage"].asString(), root["translation"]["homepage"].asString() };
			for ( const json::Value& dictionary : root["dictionaries"].items() )
			{
				links.push_back( dictionary["download"].asString() );
				links.push_back( dictionary["homepage"].asString() );
				if ( !showable( dictionary["name"].asString(), 200 ) || !showable( dictionary["title"].asString(), 200 ) )
				{
					return fail( "{}", text::known( dictionary_title ) );
				}
			}
			for ( const std::string_view link : links )
			{
				if ( !link.empty() && !webAddress( link ) )
				{
					return fail( R"("{}" is not an address that starts with https://)", utf8::prefix( link, 80 ) );
				}
			}
			return {};
		}

		// A model's folder has the name of its repository, whoever owns that. Not one that another language's model has,
		// which would then translate with these files; Windows and macOS take capitals for small letters.
		Result<> checkModelFolders( const TranslationModel& model )
		{
			const auto small      = []( char c ) { return c >= 'A' && c <= 'Z' ? static_cast<char>( c - 'A' + 'a' ) : c; };
			const auto with_older = []( const TranslationModel& of ) {
				std::vector<TranslationModel> all = of.replaces;
				all.push_back( of );
				return all;
			};
			for ( const Language* language : languages() )
			{
				for ( const TranslationModel& theirs : with_older( language->translationModel() ) )
				{
					for ( const TranslationModel& wanted : with_older( model ) )
					{
						if ( wanted.repository != theirs.repository && std::ranges::equal( wanted.directory(), theirs.directory(), {}, small, small ) )
						{
							return fail( "its translation model {} would take the folder of another model", wanted.repository );
						}
					}
				}
			}
			return {};
		}

		// Where a language's own models are on this computer, there or not.
		std::vector<fs::path> modelPaths( const Language& language )
		{
			std::vector<fs::path> out;
			const auto            ocr = language.ocrModels();
			if ( !ocr.paddle.empty() )
			{
				out.push_back( paths::ocrDir() / "paddle" / ocr.paddleFile() );
			}
			for ( const std::string_view name : { ocr.tesseract, ocr.tesseract_vertical } )
			{
				for ( const char* kind : { "fast", "best" } )
				{
					if ( !name.empty() )
					{
						out.push_back( paths::ocrDir() / kind / std::string( name ).append( ".traineddata" ) );
					}
				}
			}
			if ( const auto& model = language.translationModel(); !model.empty() )
			{
				out.push_back( paths::translationDir() / model.directory() );
			}
			return out;
		}

		// The files of a translation model in its folder, of the weights that are there whole: a download may have stopped.
		std::vector<std::string_view> translationFiles( const fs::path& folder )
		{
			std::vector<std::string_view> out;
			for ( const auto precision : { translate::Precision::Compact, translate::Precision::Full } )
			{
				const auto files = translate::modelFiles( precision );
				if ( std::ranges::all_of( files, [&]( std::string_view name ) { return sizeOf( folder / name ) > 0; } ) )
				{
					std::ranges::copy_if( files, std::back_inserter( out ), [&]( std::string_view name ) { return !std::ranges::contains( out, name ); } );
				}
			}
			if ( !out.empty() && sizeOf( folder / translate::source_vocabulary ) > 0 )
			{
				out.push_back( translate::source_vocabulary );
			}
			return out;
		}

		bool isJson( const fs::path& file )
		{
			auto extension = file.extension().string();
			std::ranges::transform( extension, extension.begin(), []( char c ) { return c >= 'A' && c <= 'Z' ? static_cast<char>( c - 'A' + 'a' ) : c; } );
			return extension == ".json";
		}

	} // namespace

	// Where an add-on is unpacked: beside what it goes to, so that installing it only renames. One at a time, for every
	// program of the user's, so what a crash left there goes with the next.
	struct Addon::Folder
	{
		process::InstanceLock lock{ paths::dataDir() / "language-addon.lock", true };
		fs::path              path = paths::dataDir() / "language-addon.part";

		Folder()
		{
			clear();
		}

		~Folder()
		{
			clear();
		}

		Folder( const Folder& )            = delete;
		Folder& operator=( const Folder& ) = delete;
		Folder( Folder&& )                 = delete;
		Folder& operator=( Folder&& )      = delete;

		void clear() const
		{
			if ( lock.held() )
			{
				std::error_code ec;
				fs::remove_all( path, ec );
			}
		}
	};

	Addon::Addon( std::unique_ptr<Folder> folder ) noexcept :
		folder_( std::move( folder ) )
	{
	}

	Addon::Addon( Addon&& ) noexcept            = default;
	Addon& Addon::operator=( Addon&& ) noexcept = default;
	Addon::~Addon()                             = default;

	bool holdsLanguage( const fs::path& file )
	{
		if ( isJson( file ) )
		{
			return true;
		}
		const auto archive = ZipArchive::open( file );
		return archive && folderIn( *archive ).has_value();
	}

	Result<Addon> Addon::open( const fs::path& file )
	{
		std::error_code ec;
		fs::create_directories( paths::dataDir(), ec );
		Addon           addon( std::make_unique<Folder>() );
		const fs::path& folder = addon.folder_->path;
		if ( !addon.folder_->lock.held() )
		{
			return fail( "another language add-on is being installed" );
		}
		fs::create_directories( folder / "dictionaries", ec );
		std::size_t ignored = 0;
		if ( isJson( file ) )
		{
			const auto text = readText( file, max_language_file );
			if ( !text )
			{
				return std::unexpected( text.error() );
			}
			if ( auto written = writeText( folder / language_name, *text ); !written )
			{
				return std::unexpected( written.error() );
			}
		}
		else
		{
			const auto archive = ZipArchive::open( file );
			if ( !archive )
			{
				return std::unexpected( archive.error() );
			}
			const auto files = listing( *archive );
			if ( !files )
			{
				return std::unexpected( files.error() );
			}
			ignored = files->ignored;
			for ( const auto& [entry, target] : files->files )
			{
				fs::create_directories( ( folder / target ).parent_path(), ec );
				if ( auto extracted = archive->extract( *entry, folder / target ); !extracted )
				{
					return std::unexpected( extracted.error() );
				}
			}
		}

		const auto text     = readText( folder / language_name, max_language_file );
		const auto document = text ? json::Document::parse( *text ) : std::unexpected( text.error() );
		if ( !document )
		{
			return failWith( language_name, document.error() );
		}
		const json::Value& root = document->root();
		if ( auto checked = checkFields( root ); !checked )
		{
			return std::unexpected( checked.error() );
		}
		const std::string code( root["code"].asString() );
		const bool        recogniser = fs::exists( folder / recogniser_name, ec );
		if ( recogniser )
		{
			if ( writtenInCode( code ) )
			{
				return fail( "{} is built into Lexiglance: an add-on for it can bring dictionaries and a translation model, not a {}", findLanguage( code )->name(), recogniser_name );
			}
			if ( auto checked = checkRecogniser( folder / recogniser_name ); !checked )
			{
				return std::unexpected( checked.error() );
			}
		}
		const auto translation = checkTranslation( folder / "translation" );
		if ( !translation )
		{
			return std::unexpected( translation.error() );
		}

		// Read back as it will be, so that nothing is installed that would not be used.
		const std::string installed = withModels( root, recogniser, translation->first, translation->second );
		const auto        again     = json::Document::parse( installed );
		if ( !again )
		{
			return failWith( language_name, again.error() );
		}
		if ( auto checked = checkModelFolders( translationModelOf( again->root() ) ); !checked )
		{
			return std::unexpected( checked.error() );
		}
		std::unique_ptr<Language> language;
		if ( !writtenInCode( code ) )
		{
			auto defined = defineLanguage( again->root() );
			if ( !defined )
			{
				return std::unexpected( defined.error() );
			}
			language = std::move( *defined );
		}
		std::vector<std::string> dictionaries;
		for ( std::size_t number = 1; fs::exists( folder / "dictionaries" / std::format( "{}.zip", number ), ec ); ++number )
		{
			const auto title = dict::readTitle( folder / "dictionaries" / std::format( "{}.zip", number ) );
			if ( !title )
			{
				return failWith( text::both( "a file in dictionaries/ is not a Yomitan dictionary" ), title.error() );
			}
			if ( !showable( *title, 200 ) )
			{
				return fail( "{}", text::known( dictionary_title ) );
			}
			dictionaries.push_back( *title );
		}
		addon.contents_             = contentsOf( again->root(), language.get(), std::move( dictionaries ) );
		addon.contents_.recogniser  = recogniser ? sizeOf( folder / recogniser_name ) : 0;
		addon.contents_.translation = translation->first + translation->second;
		addon.contents_.ignored     = ignored;
		// Those that came with it are nowhere to be had again.
		if ( ( !recogniser && fs::exists( bundledRecogniser( code ), ec ) ) || ( addon.contents_.translation == 0 && fs::exists( bundledTranslation( code ), ec ) ) )
		{
			addon.contents_.replaces.push_back( text::both( "Its models that are not in this file are deleted" ) );
		}
		for ( const std::string& title : addon.contents_.dictionaries )
		{
			if ( fs::exists( dict::DictionaryStore( paths::dictionariesDir() ).fileFor( title ), ec ) )
			{
				addon.contents_.replaces.push_back( text::both( "The installed dictionary {}", title ) );
			}
		}
		if ( auto written = writeText( folder / language_name, installed ); !written )
		{
			return std::unexpected( written.error() );
		}
		return addon;
	}

	Result<std::vector<fs::path>> Addon::install()
	{
		const fs::path&    folder = folder_->path;
		const std::string& code   = contents_.code;
		std::error_code    ec;

		// What the language has now, whatever its file is called, then what is new; the language file last.
		std::vector<fs::path> old{ languageFile( code ), bundledRecogniser( code ), bundledTranslation( code ) };
		for ( const OwnLanguage& own : ownLanguages() )
		{
			if ( own.code == code && !std::ranges::contains( old, own.file ) )
			{
				old.push_back( own.file );
			}
		}
		std::vector<std::pair<fs::path, fs::path>> moves;
		for ( const fs::path& path : old )
		{
			if ( fs::exists( path, ec ) )
			{
				moves.emplace_back( path, folder / "old" / std::to_string( moves.size() ) );
			}
		}
		if ( contents_.recogniser > 0 )
		{
			moves.emplace_back( folder / recogniser_name, bundledRecogniser( code ) );
		}
		if ( contents_.translation > 0 )
		{
			moves.emplace_back( folder / "translation", bundledTranslation( code ) );
		}
		std::vector<fs::path> dictionaries;
		for ( std::size_t i = 0; i < contents_.dictionaries.size(); ++i )
		{
			dictionaries.push_back( paths::addonDictionariesDir() / std::format( "{}-{}.zip", code, i + 1 ) );
			moves.emplace_back( folder / "dictionaries" / std::format( "{}.zip", i + 1 ), dictionaries.back() );
		}
		moves.emplace_back( folder / language_name, languageFile( code ) );

		Moves moving;
		for ( const auto& [from, to] : moves )
		{
			if ( auto moved = moving.move( from, to ); !moved )
			{
				return std::unexpected( moved.error() );
			}
		}
		log::info( "language add-on: installed {} ({})", contents_.name, code );
		reload();
		return dictionaries;
	}

	std::vector<std::pair<text::Both, text::Both>> describe( const Contents& contents )
	{
		using text::both;
		std::vector<std::pair<text::Both, text::Both>> out;
		const auto                                     add = [&out]( text::Both heading, text::Both value ) {
			if ( !value.empty() )
			{
				out.emplace_back( std::move( heading ), std::move( value ) );
			}
		};
		add( both( "Language" ), std::format( "{} ({})", contents.name, contents.code ) );
		add( both( "Author" ), contents.author );
		add( both( "Version" ), contents.version );
		add( both( "Home page" ), contents.homepage );
		std::vector<text::Both> inside;
		if ( contents.recogniser > 0 )
		{
			inside.push_back( both( "OCR model ({})", readable( contents.recogniser ) ) );
		}
		if ( contents.translation > 0 )
		{
			inside.push_back( both( "Translation model ({})", readable( contents.translation ) ) );
		}
		for ( const std::string& title : contents.dictionaries )
		{
			inside.push_back( both( "Dictionary: {}", title ) );
		}
		add( both( "Comes with" ), inside.empty() ? both( "The language only, no models or dictionaries" ) : text::joined( inside, "\n" ) );
		add( both( "Replaces" ), text::joined( contents.replaces, "\n" ) );
		std::vector<text::Both> downloads;
		for ( const auto& [what, address] : contents.downloads )
		{
			downloads.push_back( both( "{}: {}", what, address ) );
		}
		add( both( "Offers to download" ), text::joined( downloads, "\n" ) );
		if ( contents.ignored > 0 )
		{
			add( both( "Left out" ), both( "Other files in the zip: {}", contents.ignored ) );
		}
		return out;
	}

	Models installedModels( const Language& language )
	{
		Models out;
		// The one every other language is read with is not this one's.
		if ( const auto ocr = language.ocrModels(); !ocr.paddle.empty() )
		{
			out.recogniser = sizeOf( paths::ocrDir() / "paddle" / ocr.paddleFile() );
		}
		if ( const auto& model = language.translationModel(); !model.empty() )
		{
			const auto folder = paths::translationDir() / model.directory();
			for ( const std::string_view name : translationFiles( folder ) )
			{
				out.translation += sizeOf( folder / name );
			}
		}
		return out;
	}

	Result<> share( const OwnLanguage& own, const fs::path& zip, bool recogniser, bool translation )
	{
		const Language* language = findLanguage( own.code );
		if ( !own.problem.empty() || language == nullptr )
		{
			return fail( "{} is not in use: {}", own.file.filename().string(), own.problem );
		}
		const auto text     = readText( own.file, max_language_file );
		const auto document = text ? json::Document::parse( *text ) : std::unexpected( text.error() );
		if ( !document )
		{
			return std::unexpected( document.error() );
		}
		const auto models = writtenInCode( own.code ) ? Models{ .recogniser = 0, .translation = installedModels( *language ).translation } : installedModels( *language );
		recogniser        = recogniser && models.recogniser > 0;
		translation       = translation && models.translation > 0;

		ZipWriter  writer( zip );
		const auto folder = paths::translationDir() / language->translationModel().directory();
		// The sizes are written when it is installed; here only that there is a model counts.
		const std::string file    = withModels( document->root(), recogniser, translation ? models.translation : 0, 0 );
		Result<>          written = writer.add( language_name, std::as_bytes( std::span( file ) ) );
		if ( written && recogniser )
		{
			written = writer.addFile( recogniser_name, paths::ocrDir() / "paddle" / language->ocrModels().paddleFile() );
		}
		for ( const std::string_view name : translation ? translationFiles( folder ) : std::vector<std::string_view>() )
		{
			if ( written )
			{
				written = writer.addFile( std::format( "translation/{}", name ), folder / name );
			}
		}
		return written ? writer.close() : written;
	}

	bool bringsModels( std::string_view code )
	{
		std::error_code ec;
		return plainCode( code ) && ( fs::exists( bundledRecogniser( code ), ec ) || fs::exists( bundledTranslation( code ), ec ) );
	}

	Result<> remove( const OwnLanguage& own )
	{
		std::vector<fs::path> models;
		if ( own.problem.empty() && !writtenInCode( own.code ) )
		{
			if ( const Language* language = findLanguage( own.code ) )
			{
				models = modelPaths( *language );
			}
		}
		if ( plainCode( own.code ) )
		{
			models.push_back( bundledRecogniser( own.code ) );
			models.push_back( bundledTranslation( own.code ) );
		}
		if ( auto removed = removeMapped( own.file ); !removed )
		{
			return removed;
		}
		reload();
		for ( const Language* language : languages() )
		{
			auto used = modelPaths( *language );
			// Or the older one, until its own is downloaded.
			used.push_back( paths::ocrDir() / "paddle" / language->ocrModels().replaces );
			for ( const TranslationModel& older : language->translationModel().replaces )
			{
				used.push_back( paths::translationDir() / older.directory() );
			}
			// Not by name: Windows and macOS take one in other capitals for the same file.
			std::erase_if( models, [&]( const fs::path& model ) {
				return std::ranges::any_of( used, [&]( const fs::path& other ) {
					std::error_code ec;
					return fs::equivalent( model, other, ec );
				} );
			} );
		}
		for ( const fs::path& model : models )
		{
			std::error_code ec;
			fs::remove_all( model, ec );
			if ( ec )
			{
				log::warn( "language add-on: cannot delete {}: {}", model.string(), ec.message() );
			}
		}
		return {};
	}

} // namespace lexiglance::lang::addon
