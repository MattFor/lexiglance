// The translation benchmark's driver (tools/translate-bench/run.sh): the daemon's own tokenizer, model and choice of
// sentence, a line at a time, so each can be scored apart from the others.
//   translatebench tokens <model directory>                           lines on stdin -> the ids of each
//   translatebench translate <model directory> [--precision full] [--threads 4] [--runtime <directory>]
//                                                                      lines on stdin -> milliseconds, the translation
//   translatebench feed <truth.tsv> <pictures directory> --languages ru,uk [--preferred ru] [--models <directory>]
//                       [--precision full] [--threads 4] [--debug]     what the sentence key would have translated
// feed shows each picture gen.py drew on a screen of its own making, points at the line the truth names and prints
// its id, the language the text was taken for (- when it would not be translated) and the text given to the model;
// with --models (a folder of model directories, as the daemon's), also the milliseconds and the translation.
#include "Translation.h"
#include "ocr/OcrCapture.h"

#include <lexiglance/core/Log.h>
#include <lexiglance/core/Paths.h>
#include <lexiglance/language/Language.h>
#include <lexiglance/translate/Model.h>
#include <lexiglance/translate/Tokenizer.h>

#include <algorithm>
#include <cairo.h>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <print>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace
{

	namespace lg = lexiglance;
	using lg::platform::Point;
	using lg::platform::Rect;

	// The picture on show, and where on the (otherwise empty) screen it is.
	struct Shown
	{
		int                       width  = 0;
		int                       height = 0;
		std::vector<std::uint8_t> rgb;
		Point                     origin;
	};

	bool show( Shown& shown, const std::string& path )
	{
		cairo_surface_t* png = cairo_image_surface_create_from_png( path.c_str() );
		const bool       ok  = cairo_surface_status( png ) == CAIRO_STATUS_SUCCESS;
		if ( ok )
		{
			shown.width      = cairo_image_surface_get_width( png );
			shown.height     = cairo_image_surface_get_height( png );
			const auto* data = cairo_image_surface_get_data( png );
			const auto  row  = static_cast<std::size_t>( cairo_image_surface_get_stride( png ) );
			const auto  wide = static_cast<std::size_t>( shown.width );
			shown.rgb.resize( wide * static_cast<std::size_t>( shown.height ) * 3 );
			for ( std::size_t y = 0; y < static_cast<std::size_t>( shown.height ); ++y )
			{
				for ( std::size_t x = 0; x < wide; ++x )
				{
					// Cairo's pixels are 0xAARRGGBB in the machine's byte order.
					std::uint32_t pixel = 0;
					std::copy_n( data + ( y * row ) + ( x * 4 ), 4, reinterpret_cast<unsigned char*>( &pixel ) );
					const auto at     = ( ( y * wide ) + x ) * 3;
					shown.rgb[at]     = static_cast<std::uint8_t>( pixel >> 16U );
					shown.rgb[at + 1] = static_cast<std::uint8_t>( pixel >> 8U );
					shown.rgb[at + 2] = static_cast<std::uint8_t>( pixel );
				}
			}
		}
		cairo_surface_destroy( png );
		return ok;
	}

	class Screen final : public lg::platform::ScreenReader
	{
	public:
		explicit Screen( const Shown* shown ) :
			shown_( shown )
		{
		}

		Rect bounds() override
		{
			return { .x = shown_->origin.x, .y = shown_->origin.y, .width = shown_->width, .height = shown_->height };
		}

		std::optional<Rect> windowRect( std::uint64_t /*id*/ ) override
		{
			return std::nullopt;
		}

		// Regions asked for lie within bounds().
		std::vector<std::uint8_t> read( const Rect& region ) override
		{
			std::vector<std::uint8_t> out( static_cast<std::size_t>( region.width ) * static_cast<std::size_t>( region.height ) * 3 );
			const auto                x = static_cast<std::ptrdiff_t>( region.x - shown_->origin.x );
			for ( int y = 0; y < region.height; ++y )
			{
				const auto from = ( ( static_cast<std::ptrdiff_t>( region.y - shown_->origin.y + y ) * shown_->width ) + x ) * 3;
				std::copy_n( shown_->rgb.begin() + from, static_cast<std::ptrdiff_t>( region.width ) * 3, out.begin() + ( static_cast<std::ptrdiff_t>( y ) * region.width * 3 ) );
			}
			return out;
		}

	private:
		const Shown* shown_;
	};

	std::vector<std::string> split( std::string_view text, char separator )
	{
		std::vector<std::string> out;
		for ( const auto part : std::views::split( text, separator ) )
		{
			out.emplace_back( std::string_view( part ) );
		}
		return out;
	}

	int number( std::string_view text )
	{
		int value = 0;
		std::from_chars( text.data(), text.data() + text.size(), value );
		return value;
	}

	// The value after `name` among the arguments, or `otherwise`.
	std::string option( const std::vector<std::string_view>& arguments, std::string_view name, std::string_view otherwise )
	{
		const auto at = std::ranges::find( arguments, name );
		return std::string( at != arguments.end() && at + 1 != arguments.end() ? *( at + 1 ) : otherwise );
	}

	std::vector<const lg::lang::Language*> languagesNamed( std::string_view codes )
	{
		std::vector<const lg::lang::Language*> out;
		for ( const std::string& code : split( codes, ',' ) )
		{
			if ( const auto* language = lg::lang::findLanguage( code ) )
			{
				out.push_back( language );
			}
		}
		return out;
	}

	int tokens( const std::string& directory )
	{
		const auto read = []( const std::string& path ) {
			std::ostringstream  text;
			const std::ifstream in( path, std::ios::binary );
			text << in.rdbuf();
			return text.str();
		};
		// Without the source model when it is not there, as the daemon does.
		auto tokenizer = lg::translate::Tokenizer::parse( read( directory + "/tokenizer.json" ), read( directory + "/" + std::string( lg::translate::source_vocabulary ) ) );
		if ( !tokenizer )
		{
			std::println( stderr, "error: {}", tokenizer.error().message );
			return 1;
		}
		for ( std::string line; std::getline( std::cin, line ); )
		{
			std::string ids;
			for ( const std::int64_t id : tokenizer->encode( line ) )
			{
				ids.append( ids.empty() ? "" : " " ).append( std::to_string( id ) );
			}
			std::println( "{}", ids );
		}
		return 0;
	}

	lg::Result<std::unique_ptr<lg::translate::Model>> load( const std::string& directory, const std::vector<std::string_view>& arguments )
	{
		// The weights asked for, or the others while only they are downloaded, as the daemon does.
		const auto wanted    = lg::translate::precisionNamed( option( arguments, "--precision", "full" ) );
		const auto precision = lg::translate::downloaded( directory, wanted ).value_or( wanted );
		const auto runtime   = option( arguments, "--runtime", ( lg::paths::ocrDir() / "runtime" ).string() );
		return lg::translate::Model::load( directory, precision, runtime, std::max( 1, number( option( arguments, "--threads", "4" ) ) ) );
	}

	// The milliseconds it took and the translation, as one row's last two fields.
	std::string timed( lg::translate::Model& model, std::string_view line )
	{
		const auto started    = std::chrono::steady_clock::now();
		auto       translated = model.translate( line );
		const auto took       = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - started ).count();
		return std::format( "{:.1f}\t{}", took, translated ? *translated : "<" + translated.error().message.english + ">" );
	}

	int translate( const std::string& directory, const std::vector<std::string_view>& arguments )
	{
		auto model = load( directory, arguments );
		if ( !model )
		{
			std::println( stderr, "error: {}", model.error().message );
			return 1;
		}
		for ( std::string line; std::getline( std::cin, line ); )
		{
			std::println( "{}", timed( **model, line ) );
		}
		return 0;
	}

	int feed( const std::string& truth, const std::string& pictures, const std::vector<std::string_view>& arguments )
	{
		Shown                    shown;
		lg::platform::OcrOptions ocr;
		ocr.engine    = lg::config::OcrEngine::Paddle;
		ocr.model     = "best";
		ocr.screen    = [&]() -> lg::Result<std::unique_ptr<lg::platform::ScreenReader>> { return std::make_unique<Screen>( &shown ); };
		ocr.languages = languagesNamed( option( arguments, "--languages", "" ) );
		auto capture  = lg::platform::createOcrCapture( ocr );
		if ( !capture )
		{
			std::println( stderr, "error: {}", capture.error().message );
			return 1;
		}
		std::println( stderr, "{}", ( *capture )->describe() );
		const auto* preferred = lg::lang::findLanguage( option( arguments, "--preferred", "" ) );
		// The models by their directory, each loaded when the first line needs it; none without --models.
		const std::string                                            models = option( arguments, "--models", "" );
		std::map<std::string, std::unique_ptr<lg::translate::Model>> loaded;
		const auto                                                   translated = [&]( const lg::lang::Language& language, std::string_view text ) -> std::string {
			const std::string directory = language.translationModel().directory();
			if ( !loaded.contains( directory ) )
			{
				auto model = load( models + "/" + directory, arguments );
				if ( !model )
				{
					std::println( stderr, "error: {}", model.error().message );
				}
				loaded[directory] = model ? std::move( *model ) : nullptr;
			}
			return loaded[directory] ? timed( *loaded[directory], text ) : "0.0\t";
		};

		std::ifstream in( truth );
		std::string   current;
		int           picture = 0;
		bool          drawn   = false;
		for ( std::string row; std::getline( in, row ); )
		{
			// picture, where to point (x, y), the line's id
			const auto field = split( row, '\t' );
			if ( field.size() < 4 )
			{
				continue;
			}
			if ( field[0] != current )
			{
				current = field[0];
				++picture;
				// A place of its own for each picture: nothing kept from the one before it is taken for it.
				shown.origin = { .x = picture * 3840, .y = 0 };
				drawn        = show( shown, pictures + "/" + current );
			}
			std::string fed;
			std::string code   = "-";
			std::string result = "0.0\t";
			if ( drawn )
			{
				const Point point{ .x = shown.origin.x + number( field[1] ), .y = shown.origin.y + number( field[2] ) };
				if ( const auto found = ( *capture )->capture( point, {}, { .characters = 20, .sentence = true } ) )
				{
					const std::string_view sentence = found->sentence.empty() ? std::string_view( found->text ) : std::string_view( found->sentence );
					const auto [begin, end]         = lg::daemon::sentenceSpan( sentence, found->sentence.empty() ? 0 : found->sentence_offset );
					fed                             = lg::daemon::oneLine( sentence.substr( begin, end - begin ) );
					if ( const auto* language = lg::lang::translationLanguage( fed, preferred, ocr.languages ) )
					{
						code = language->code();
						if ( !models.empty() )
						{
							result = translated( *language, fed );
						}
					}
				}
			}
			std::println( "{}\t{}\t{}{}", field[3], code, fed, models.empty() ? "" : "\t" + result );
		}
		return 0;
	}

} // namespace

int main( int argc, char** argv )
{
	const std::vector<std::string_view> arguments( argv + 1, argv + argc );
	if ( std::ranges::contains( arguments, "--debug" ) )
	{
		lg::log::setLevel( lg::log::Level::Debug );
	}
	if ( arguments.size() >= 2 && arguments[0] == "tokens" )
	{
		return tokens( std::string( arguments[1] ) );
	}
	if ( arguments.size() >= 2 && arguments[0] == "translate" )
	{
		return translate( std::string( arguments[1] ), arguments );
	}
	if ( arguments.size() >= 3 && arguments[0] == "feed" )
	{
		return feed( std::string( arguments[1] ), std::string( arguments[2] ), arguments );
	}
	std::println( stderr, "usage: translatebench tokens|translate <model directory> [options], or feed <truth.tsv> <pictures directory> --languages ru,uk" );
	return 2;
}
