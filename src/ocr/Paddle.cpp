#include <lexiglance/ocr/Paddle.h>

#include <lexiglance/core/Log.h>
#include <lexiglance/core/Utf8.h>
#include <lexiglance/language/Language.h>
#include <lexiglance/ocr/Onnx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <numeric>
#include <ranges>
#include <span>
#include <utility>

namespace lexiglance::ocr
{

	namespace
	{

		constexpr int rec_height    = 48;
		constexpr int rec_min_width = 320;
		constexpr int rec_max_width = 3200;
		// Reads the languages that name no recogniser of their own.
		constexpr const char* default_recognizer = "rec.onnx";

		// The region of the image a model looks at, possibly rotated a quarter turn counter-clockwise (vertical text).
		struct View
		{
			const Image* image = nullptr;
			Box          box;
			bool         rotate = false;

			[[nodiscard]] int width() const noexcept
			{
				return rotate ? box.height : box.width;
			}

			[[nodiscard]] int height() const noexcept
			{
				return rotate ? box.width : box.height;
			}

			// Channel c of the pixel at (x, y) in view coordinates, sampled bilinearly.
			[[nodiscard]] float sample( double x, double y, int c ) const
			{
				double       sx = x;
				double       sy = y;
				const double w  = box.width;
				if ( rotate )
				{
					sx = w - 1.0 - y;
					sy = x;
				}
				sx += box.x;
				sy += box.y;
				const int    x0 = std::clamp( static_cast<int>( std::floor( sx ) ), 0, image->width - 1 );
				const int    y0 = std::clamp( static_cast<int>( std::floor( sy ) ), 0, image->height - 1 );
				const int    x1 = std::min( x0 + 1, image->width - 1 );
				const int    y1 = std::min( y0 + 1, image->height - 1 );
				const double fx = std::clamp( sx - x0, 0.0, 1.0 );
				const double fy = std::clamp( sy - y0, 0.0, 1.0 );
				const auto   at = [&]( int px, int py ) {
					return static_cast<double>( image->rgb[( ( static_cast<std::size_t>( py ) * static_cast<std::size_t>( image->width ) ) + static_cast<std::size_t>( px ) ) * 3 + static_cast<std::size_t>( c )] );
				};
				const double top    = ( at( x0, y0 ) * ( 1.0 - fx ) ) + ( at( x1, y0 ) * fx );
				const double bottom = ( at( x0, y1 ) * ( 1.0 - fx ) ) + ( at( x1, y1 ) * fx );
				return static_cast<float>( ( top * ( 1.0 - fy ) ) + ( bottom * fy ) );
			}
		};

		// A view resized to width x height into a CHW tensor in BGR order, scaled to [-1, 1]; columns from `content` on
		// stay 0 (padding).
		std::vector<float> tensor( const View& view, int width, int height, int content )
		{
			std::vector<float> out( static_cast<std::size_t>( width ) * static_cast<std::size_t>( height ) * 3, 0.0F );
			const double       sx    = static_cast<double>( view.width() ) / std::max( 1, content );
			const double       sy    = static_cast<double>( view.height() ) / height;
			const auto         plane = static_cast<std::size_t>( width ) * static_cast<std::size_t>( height );
			for ( int y = 0; y < height; ++y )
			{
				for ( int x = 0; x < content; ++x )
				{
					const double vx = ( ( x + 0.5 ) * sx ) - 0.5;
					const double vy = ( ( y + 0.5 ) * sy ) - 0.5;
					const auto   i  = ( static_cast<std::size_t>( y ) * static_cast<std::size_t>( width ) ) + static_cast<std::size_t>( x );
					for ( int c = 0; c < 3; ++c )
					{
						// PaddleOCR models were trained on BGR images.
						out[( static_cast<std::size_t>( 2 - c ) * plane ) + i] = ( view.sample( vx, vy, c ) / 127.5F ) - 1.0F;
					}
				}
			}
			return out;
		}

		struct Variant
		{
			char32_t from;
			char32_t to;
		};

		// Simplified Chinese forms the recogniser sometimes prefers (it was trained mostly on Chinese), sorted.
		constexpr std::array simplified = std::to_array<Variant>( {
#include "Simplified.inc"
		} );

		std::string japaneseForm( const std::string& text )
		{
			std::size_t    at = 0;
			const char32_t c  = utf8::decode( text, at );
			if ( at != text.size() )
			{
				return text;
			}
			// A radical nobody writes on its own, read for the comma it looks like.
			if ( c == U'丶' )
			{
				return "、";
			}
			const auto* const it = std::ranges::lower_bound( simplified, c, {}, &Variant::from );
			return it != simplified.end() && it->from == c ? utf8::fromUtf32( std::u32string( 1, it->to ) ) : text;
		}

		float meanConfidence( const TextLine& line )
		{
			float sum = 0.0F;
			for ( const Character& c : line.characters )
			{
				sum += c.confidence;
			}
			return line.characters.empty() ? 0.0F : sum / static_cast<float>( line.characters.size() );
		}

		int roundTo32( double value )
		{
			return std::max( 32, static_cast<int>( std::lround( value / 32.0 ) ) * 32 );
		}

		bool isBlank( const Character& c )
		{
			const char32_t letter = utf8::first( c.text );
			return letter == U' ' || letter == 0x3000;
		}

		// ONNX Runtime explains itself over several lines, the first of which says it.
		std::string_view firstLine( std::string_view message )
		{
			return message.substr( 0, message.find( '\n' ) );
		}

		// Whether a detector of the user's own answers as PaddleOCR's do: one map of the picture's size.
		Result<> tryDetector( OnnxModel& model )
		{
			std::vector<float>                blank( static_cast<std::size_t>( 64 ) * 64 * 3, 0.0F );
			const std::array<std::int64_t, 4> shape{ 1, 3, 64, 64 };
			const auto                        output = model.run( blank, shape );
			if ( !output )
			{
				return fail( "it is not a PaddleOCR text detection model ({})", firstLine( output.error().message.english ) );
			}
			return output->shape == std::vector<std::int64_t>{ 1, 1, 64, 64 } ? Result<>() : fail( "it is not a PaddleOCR text detection model" );
		}

		// Cyrillic and Greek letters drawn as Latin ones are: a word only of them does not tell its script.
		constexpr std::u32string_view look_alikes = U"АВЕЅІЈКМНОРСТХУаеѕіјорсхуΑΒΕΖΗΙΚΜΝΟΡΤΥΧονυ";

	} // namespace

	std::pair<float, float> readingWorth( const TextLine& line, std::span<const lang::Language* const> languages, std::span<const lang::Language* const> latin )
	{
		float own    = 0.0F;
		float beside = 0.0F;
		float all    = 0.0F;
		int   tells  = 0;
		for ( const Character& c : line.characters )
		{
			const char32_t letter = utf8::first( c.text );
			if ( letter == U' ' || letter == 0x3000 )
			{
				continue;
			}
			const auto in = [&]( std::span<const lang::Language* const> some ) { return std::ranges::any_of( some, [&]( const lang::Language* language ) { return language->isScriptCharacter( letter ); } ); };
			all += c.confidence;
			if ( in( languages ) )
			{
				own += c.confidence;
				tells += look_alikes.contains( letter ) ? 0 : 1;
			}
			else if ( in( latin ) )
			{
				beside += c.confidence;
			}
		}
		return { tells >= 2 ? own + beside : own, all };
	}

	bool readSurely( const TextLine& line, std::span<const lang::Language* const> languages )
	{
		const auto letters = std::ranges::count_if( line.characters, []( const Character& c ) {
			const char32_t letter = utf8::first( c.text );
			return letter != U' ' && letter != 0x3000;
		} );
		return letters >= 4 && readingWorth( line, languages ).first >= 0.9F * static_cast<float>( letters );
	}

	std::size_t messageStart( const TextLine& line )
	{
		std::string text;
		for ( const Character& c : line.characters )
		{
			text += c.text;
		}
		const std::size_t label = lang::speakerLabel( text, true );
		std::size_t       first = 0;
		for ( std::size_t bytes = 0; bytes < label; ++first )
		{
			bytes += line.characters[first].text.size();
		}
		return first < line.characters.size() ? first : 0;
	}

	void takeWords( TextLine& line, std::size_t first, const TextLine& again, std::span<const lang::Language* const> languages )
	{
		using Word       = std::span<const Character>;
		const auto words = []( Word characters ) {
			std::vector<Word> out;
			std::size_t       begin = 0;
			for ( std::size_t i = 0; i <= characters.size(); ++i )
			{
				if ( i == characters.size() || isBlank( characters[i] ) )
				{
					if ( i > begin )
					{
						out.push_back( characters.subspan( begin, i - begin ) );
					}
					begin = i + 1;
				}
			}
			return out;
		};
		// How surely a word was read in the letters of `languages`, and whether one of them is unlike any Latin letter.
		const auto own = [&]( Word word ) {
			float sure  = 0.0F;
			bool  tells = false;
			for ( const Character& c : word )
			{
				const char32_t letter = utf8::first( c.text );
				if ( std::ranges::any_of( languages, [&]( const lang::Language* language ) { return language->isScriptCharacter( letter ); } ) )
				{
					sure += c.confidence;
					tells = tells || !look_alikes.contains( letter );
				}
			}
			return std::pair( sure, tells );
		};
		if ( again.vertical != line.vertical || first >= line.characters.size() )
		{
			return;
		}
		// What was read again starts a little early, where the label's colon may be.
		Word rest( again.characters );
		while ( !rest.empty() && ( isBlank( rest.front() ) || rest.front().text == ":" || rest.front().text == "：" ) )
		{
			rest = rest.subspan( 1 );
		}
		const auto had  = words( Word( line.characters ).subspan( first ) );
		const auto read = words( rest );
		if ( had.size() != read.size() )
		{
			return;
		}
		std::vector<Character> out( line.characters.begin(), line.characters.begin() + static_cast<std::ptrdiff_t>( first ) );
		std::size_t            word = 0;
		for ( std::size_t i = first; i < line.characters.size(); )
		{
			if ( word < had.size() && &line.characters[i] == had[word].data() )
			{
				const auto [sure, tells] = own( read[word] );
				const Word taken         = tells && sure > own( had[word] ).first && read[word].size() == had[word].size() ? read[word] : had[word];
				out.insert( out.end(), taken.begin(), taken.end() );
				i += had[word].size();
				++word;
				continue;
			}
			out.push_back( line.characters[i++] );
		}
		line.characters = std::move( out );
	}

	std::vector<Box> textBoxes( std::span<const float> map, int width, int height, float threshold, float box_threshold, double unclip )
	{
		const auto index = [&]( int x, int y ) { return ( static_cast<std::size_t>( y ) * static_cast<std::size_t>( width ) ) + static_cast<std::size_t>( x ); };

		// Threshold, then a 2x2 dilation as PaddleOCR does.
		std::vector<std::uint8_t> bitmap( map.size(), 0 );
		for ( int y = 0; y < height; ++y )
		{
			for ( int x = 0; x < width; ++x )
			{
				if ( map[index( x, y )] > threshold )
				{
					bitmap[index( x, y )] = 1;
					if ( x + 1 < width )
					{
						bitmap[index( x + 1, y )] = 1;
					}
					if ( y + 1 < height )
					{
						bitmap[index( x, y + 1 )] = 1;
					}
					if ( x + 1 < width && y + 1 < height )
					{
						bitmap[index( x + 1, y + 1 )] = 1;
					}
				}
			}
		}

		std::vector<Box>                 boxes;
		std::vector<std::uint8_t>        seen( map.size(), 0 );
		std::vector<std::pair<int, int>> stack;
		for ( int sy = 0; sy < height; ++sy )
		{
			for ( int sx = 0; sx < width; ++sx )
			{
				if ( bitmap[index( sx, sy )] == 0 || seen[index( sx, sy )] != 0 )
				{
					continue;
				}
				int x0 = sx;
				int y0 = sy;
				int x1 = sx;
				int y1 = sy;
				stack.assign( 1, { sx, sy } );
				seen[index( sx, sy )] = 1;
				while ( !stack.empty() )
				{
					const auto [x, y] = stack.back();
					stack.pop_back();
					x0 = std::min( x0, x );
					y0 = std::min( y0, y );
					x1 = std::max( x1, x );
					y1 = std::max( y1, y );
					for ( const auto& [dx, dy] : std::array<std::pair<int, int>, 4>{ { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } } } )
					{
						const int nx = x + dx;
						const int ny = y + dy;
						if ( nx >= 0 && ny >= 0 && nx < width && ny < height && bitmap[index( nx, ny )] != 0 && seen[index( nx, ny )] == 0 )
						{
							seen[index( nx, ny )] = 1;
							stack.emplace_back( nx, ny );
						}
					}
				}

				const int w = x1 - x0 + 1;
				const int h = y1 - y0 + 1;
				if ( std::min( w, h ) < 3 )
				{
					continue;
				}
				double sum = 0.0;
				for ( int y = y0; y <= y1; ++y )
				{
					for ( int x = x0; x <= x1; ++x )
					{
						sum += map[index( x, y )];
					}
				}
				const auto score = static_cast<float>( sum / ( static_cast<double>( w ) * h ) );
				if ( score < box_threshold )
				{
					continue;
				}
				// DB unclip: grow by area * ratio / perimeter.
				const double grow = ( static_cast<double>( w ) * h * unclip ) / ( 2.0 * ( w + h ) );
				const int    g    = static_cast<int>( std::lround( grow ) );
				if ( std::min( w, h ) + ( 2 * g ) < 5 )
				{
					continue;
				}
				boxes.push_back( { .x = x0 - g, .y = y0 - g, .width = w + ( 2 * g ), .height = h + ( 2 * g ), .score = score, .inner_x = x0, .inner_y = y0, .inner_width = w, .inner_height = h } );
			}
		}
		return boxes;
	}

	Box withMarks( const Image& image, Box box )
	{
		const bool vertical = box.height * 2 >= box.width * 3;
		const int  size     = vertical ? box.inner_width : box.inner_height;
		const int  end      = vertical ? box.inner_y + box.inner_height : box.inner_x + box.inner_width;
		const int  start    = vertical ? box.inner_y : box.inner_x;
		const int  across   = vertical ? box.inner_x : box.inner_y;
		const int  length   = vertical ? image.height : image.width;
		// The box hugs the middle of the letters: half of its size again on both sides holds them whole.
		const int  top    = std::max( 0, across - ( size / 2 ) );
		const int  bottom = std::min( vertical ? image.width : image.height, across + size + ( size / 2 ) );
		const auto gray   = [&]( int a, int c ) {
			const std::size_t at = ( ( static_cast<std::size_t>( vertical ? a : c ) * static_cast<std::size_t>( image.width ) ) + static_cast<std::size_t>( vertical ? c : a ) ) * 3;
			return ( ( image.rgb[at] * 299 ) + ( image.rgb[at + 1] * 587 ) + ( image.rgb[at + 2] * 114 ) ) / 1000;
		};
		if ( size < 4 || start < 0 || end + 2 >= length || bottom <= top )
		{
			return box;
		}
		std::vector<int> after;
		for ( int a = end; a < std::min( length, end + ( 6 * size ) ); ++a )
		{
			for ( int c = top; c < bottom; ++c )
			{
				after.push_back( gray( a, c ) );
			}
		}
		const auto middle = after.begin() + static_cast<std::ptrdiff_t>( after.size() / 2 );
		std::ranges::nth_element( after, middle );
		const int background = *middle;
		int       contrast   = 0;
		for ( int a = std::max( start, end - ( 6 * size ) ); a < end; ++a )
		{
			for ( int c = across; c < across + size; ++c )
			{
				contrast = std::max( contrast, std::abs( gray( a, c ) - background ) );
			}
		}
		// The rows of a column that hold ink, as a first one and the one after the last (none: nothing there).
		const auto ink = [&]( int a ) {
			std::pair<int, int> rows{ bottom, top };
			for ( int c = top; c < bottom; ++c )
			{
				if ( std::abs( gray( a, c ) - background ) * 3 > std::max( contrast, 60 ) )
				{
					rows = { std::min( rows.first, c ), c + 1 };
				}
			}
			return rows;
		};
		// The last letter sticks out of the box; past it, marks of about half a letter follow up to a letter apart.
		int at = end;
		while ( at < std::min( length, end + size ) && ink( at ).second > top )
		{
			++at;
		}
		int to = end;
		for ( int blank = 0; at < length && blank * 5 <= size * 8; )
		{
			auto rows = ink( at );
			if ( rows.second <= top )
			{
				++blank;
				++at;
				continue;
			}
			const int from = at;
			for ( ; at < length && ink( at ).second > top; ++at )
			{
				const auto more = ink( at );
				rows            = { std::min( rows.first, more.first ), std::max( rows.second, more.second ) };
			}
			if ( blank == 0 || ( at - from ) * 10 > size * 7 || ( rows.second - rows.first ) * 10 > size * 8 )
			{
				break;
			}
			to    = at;
			blank = 0;
		}
		// The margin around the letters holds a lone full stop already.
		if ( to <= ( vertical ? box.y + box.height : box.x + box.width ) )
		{
			return box;
		}
		( vertical ? box.inner_height : box.inner_width ) += to - end;
		( vertical ? box.height : box.width ) = std::min( ( vertical ? box.height : box.width ) + to - end, vertical ? image.height - box.y : image.width - box.x );
		return box;
	}

	std::vector<Decoded> decodeCtc( std::span<const float> probabilities, int steps, int classes, std::span<const std::string> dictionary )
	{
		std::vector<Decoded> out;
		// A model says itself how large its output is.
		if ( steps <= 0 || classes <= 0 || probabilities.size() / static_cast<std::size_t>( classes ) < static_cast<std::size_t>( steps ) )
		{
			return out;
		}
		int previous = 0;
		int count    = 0;
		for ( int t = 0; t < steps; ++t )
		{
			const auto row  = probabilities.subspan( static_cast<std::size_t>( t ) * static_cast<std::size_t>( classes ), static_cast<std::size_t>( classes ) );
			const auto best = static_cast<int>( std::ranges::max_element( row ) - row.begin() );
			const auto p    = row[static_cast<std::size_t>( best )];
			if ( best != 0 && best == previous && !out.empty() )
			{
				out.back().last = t;
				out.back().confidence += p;
				++count;
			}
			else if ( best != 0 )
			{
				if ( !out.empty() )
				{
					out.back().confidence /= static_cast<float>( count );
				}
				const auto  index = static_cast<std::size_t>( best - 1 );
				std::string text  = index < dictionary.size() ? dictionary[index] : std::string( " " );
				out.push_back( { .text = std::move( text ), .confidence = p, .first = t, .last = t } );
				count = 1;
			}
			previous = best;
		}
		if ( !out.empty() )
		{
			out.back().confidence /= static_cast<float>( count );
		}
		return out;
	}

	std::vector<std::string> characterList( std::string_view text )
	{
		std::vector<std::string>   out;
		constexpr std::string_view mark = "\xEF\xBB\xBF";
		text.remove_prefix( text.starts_with( mark ) ? mark.size() : 0 );
		while ( !text.empty() )
		{
			const auto       end  = text.find( '\n' );
			std::string_view line = text.substr( 0, end );
			line.remove_suffix( line.ends_with( '\r' ) ? 1 : 0 );
			out.emplace_back( line );
			text.remove_prefix( end == std::string_view::npos ? text.size() : end + 1 );
		}
		return out;
	}

	Result<std::unique_ptr<PaddleOcr>> PaddleOcr::load( const std::filesystem::path& directory, const std::filesystem::path& runtime_dir, int threads, std::span<const lang::Language* const> languages )
	{
		// Nothing downloaded yet: no runtime is loaded either, so the one downloaded with the models is the one used.
		if ( std::error_code ec; !std::filesystem::exists( directory / "det.onnx", ec ) )
		{
			return fail( "{}", text::known( paddle_absent ) );
		}
		auto detector = OnnxModel::load( directory / "det.onnx", runtime_dir, threads );
		if ( !detector )
		{
			return std::unexpected( detector.error() );
		}
		auto ocr       = std::make_unique<PaddleOcr>();
		ocr->detector_ = std::move( *detector );

		const auto                         custom = directory.parent_path() / "custom";
		const auto                         all    = languages.empty() ? lang::languages() : languages;
		std::vector<const lang::Language*> wanted( all.begin(), all.end() );
		std::error_code                    missing;
		const auto                         unused = [&]( std::string_view file, text::Both reason ) {
			// ONNX Runtime ends its messages with a full stop.
			for ( std::string* part : { &reason.english, &reason.translated } )
			{
				part->resize( part->size() - ( part->ends_with( '.' ) ? 1 : 0 ) );
			}
			log::warn( "ocr: the own model {} is not used: {}", file, reason );
			ocr->problem_.add( text::both( "The own OCR model {} is not used: {}. The default one reads in its place.", file, reason ), ocr->problem_.empty() ? "" : "\n" );
		};
		if ( std::filesystem::exists( custom / "det.onnx", missing ) )
		{
			auto own = OnnxModel::load( custom / "det.onnx", runtime_dir, threads );
			if ( const auto works = own ? tryDetector( **own ) : Result<>( std::unexpected( own.error() ) ); works )
			{
				ocr->detector_ = std::move( *own );
			}
			else
			{
				unused( "det.onnx", works.error().message );
			}
		}
		if ( std::filesystem::exists( custom / "rec.onnx", missing ) )
		{
			if ( auto own = loadOwnRecognizer( custom / "rec.onnx", runtime_dir, threads, wanted ) )
			{
				std::erase_if( wanted, [&]( const lang::Language* language ) { return std::ranges::contains( own->reads, language ); } );
				ocr->recognizers_.push_back( std::move( *own ) );
			}
			else
			{
				unused( "rec.onnx", own.error().message );
			}
		}

		for ( const lang::Language* language : wanted )
		{
			const auto models = language->ocrModels();
			for ( const std::string& name : { models.paddle.empty() ? std::string( default_recognizer ) : models.paddleFile(), std::string( models.replaces ) } )
			{
				// Languages sharing a model share its recogniser.
				if ( const auto it = std::ranges::find( ocr->recognizers_, name, &Recognizer::file ); !name.empty() && it != ocr->recognizers_.end() )
				{
					it->languages.emplace_back( language->code() );
					it->reads.push_back( language );
					break;
				}
				if ( std::error_code ec; name.empty() || !std::filesystem::exists( directory / name, ec ) )
				{
					continue;
				}
				auto own = loadRecognizer( directory / name, runtime_dir, threads );
				if ( own )
				{
					own->file = name;
					own->languages.emplace_back( language->code() );
					own->reads.push_back( language );
					ocr->recognizers_.push_back( std::move( *own ) );
					break;
				}
				log::warn( "ocr: {} not loaded: {}", name, own.error().message );
			}
		}
		if ( ocr->recognizers_.empty() )
		{
			auto recognizer = loadRecognizer( directory / default_recognizer, runtime_dir, threads );
			if ( !recognizer )
			{
				return std::unexpected( recognizer.error() );
			}
			ocr->recognizers_.push_back( std::move( *recognizer ) );
		}
		// One for Latin letters alone is asked last: it leaves out what is beside them, sure of the rest.
		const auto latin = []( const lang::Language* language ) { return language->isScriptCharacter( U'a' ); };
		std::ranges::copy_if( wanted, std::back_inserter( ocr->latin_ ), latin );
		std::ranges::stable_partition( ocr->recognizers_, [&]( const Recognizer& recognizer ) { return !std::ranges::all_of( recognizer.reads, latin ); } );
		return ocr;
	}

	std::vector<const lang::Language*> PaddleOcr::ownRecognizerReads() const
	{
		const auto own = std::ranges::find( recognizers_, true, &Recognizer::own );
		return own != recognizers_.end() ? own->reads : std::vector<const lang::Language*>();
	}

	Result<PaddleOcr::Recognizer> PaddleOcr::loadOwnRecognizer( const std::filesystem::path& file, const std::filesystem::path& runtime_dir, int threads, std::span<const lang::Language* const> languages )
	{
		auto own = loadRecognizer( file, runtime_dir, threads );
		if ( !own )
		{
			return own;
		}
		std::vector<float>                blank( static_cast<std::size_t>( rec_height ) * rec_min_width * 3, 0.0F );
		const std::array<std::int64_t, 4> shape{ 1, 3, rec_height, rec_min_width };
		const auto                        output = own->model->run( blank, shape );
		if ( !output )
		{
			return fail( "it is not a PaddleOCR text recognition model ({})", firstLine( output.error().message.english ) );
		}
		// Its classes are the characters, the blank before them and, in most models, the space after them.
		const auto characters = static_cast<std::int64_t>( own->dictionary.size() );
		if ( output->shape.size() != 3 )
		{
			return fail( "it is not a PaddleOCR text recognition model" );
		}
		if ( output->shape[2] != characters + 1 && output->shape[2] != characters + 2 )
		{
			return fail( "it tells {} characters apart, and its character list has {}", output->shape[2] - 1, characters );
		}
		own->own = true;
		// Its name is the default recogniser's, which other languages may look for.
		own->file.clear();
		const auto knows = [&]( const lang::Language* language ) {
			std::u32string letters = utf8::toUtf32( language->sampleText() );
			std::erase_if( letters, [&]( char32_t c ) { return !language->isScriptCharacter( c ); } );
			return !letters.empty() && std::ranges::all_of( letters, [&]( char32_t c ) { return std::ranges::contains( own->dictionary, utf8::fromUtf32( std::u32string( 1, c ) ) ); } );
		};
		std::ranges::copy_if( languages, std::back_inserter( own->reads ), knows );
		// A Chinese and Japanese model has the letters of other alphabets as symbols, and was not taught to read them.
		const auto ideographs = []( const lang::Language* language ) { return language->isScriptCharacter( U'日' ); };
		if ( std::ranges::any_of( own->reads, ideographs ) )
		{
			std::erase_if( own->reads, std::not_fn( ideographs ) );
		}
		if ( own->reads.empty() )
		{
			return fail( "its character list lacks letters of every language in use" );
		}
		std::ranges::transform( own->reads, std::back_inserter( own->languages ), []( const lang::Language* language ) { return std::string( language->code() ); } );
		return own;
	}

	Result<PaddleOcr::Recognizer> PaddleOcr::loadRecognizer( const std::filesystem::path& file, const std::filesystem::path& runtime_dir, int threads )
	{
		auto model = OnnxModel::load( file, runtime_dir, threads );
		if ( !model )
		{
			return std::unexpected( model.error() );
		}
		Recognizer recognizer{ .model = std::move( *model ), .dictionary = {}, .file = file.filename().string(), .languages = {}, .reads = {} };
		// The character list travels inside the recognition model, or lies beside it.
		recognizer.dictionary = characterList( recognizer.model->metadata( "character" ) );
		if ( recognizer.dictionary.empty() )
		{
			auto beside = file;
			if ( std::ifstream list( beside.replace_extension( ".txt" ), std::ios::binary ); list )
			{
				recognizer.dictionary = characterList( std::string( std::istreambuf_iterator<char>( list ), {} ) );
			}
		}
		if ( recognizer.dictionary.empty() )
		{
			return fail( "{} carries no character list, and there is no {} beside it", file.filename().string(), file.stem().string() + ".txt" );
		}
		return recognizer;
	}

	std::vector<std::string> PaddleOcr::languages() const
	{
		std::vector<std::string> out;
		for ( const Recognizer& recognizer : recognizers_ )
		{
			out.insert( out.end(), recognizer.languages.begin(), recognizer.languages.end() );
		}
		return out;
	}

	std::vector<Box> PaddleOcr::detect( const Image& image, double zoom )
	{
		map_.clear();
		if ( image.width < 8 || image.height < 8 )
		{
			return {};
		}
		// Screen text is detected at its own size (half the work of enlarging it); only small regions are enlarged,
		// to about 480 px, and nothing goes beyond 1600 px.
		const double                      scale  = zoom > 0.0 ? zoom : std::min( std::max( 480.0 / std::min( image.width, image.height ), 1.0 ), 1600.0 / std::max( image.width, image.height ) );
		const int                         width  = roundTo32( image.width * scale );
		const int                         height = roundTo32( image.height * scale );
		const View                        view{ .image = &image, .box = { .x = 0, .y = 0, .width = image.width, .height = image.height, .score = 0.0F }, .rotate = false };
		auto                              input = tensor( view, width, height, width );
		const std::array<std::int64_t, 4> shape{ 1, 3, height, width };
		auto                              output = detector_->run( input, shape );
		if ( !output || output->shape.size() != 4 || output->data.size() != static_cast<std::size_t>( output->shape[2] * output->shape[3] ) )
		{
			return {};
		}
		map_height_   = static_cast<int>( output->shape[2] );
		map_width_    = static_cast<int>( output->shape[3] );
		image_width_  = image.width;
		image_height_ = image.height;
		map_          = std::move( output->data );
		auto boxes    = redetect( 0.3F, 0.5F );
		std::ranges::transform( boxes, boxes.begin(), [&]( const Box& box ) { return withMarks( image, box ); } );
		return boxes;
	}

	std::vector<Box> PaddleOcr::redetect( float threshold, float box_threshold ) const
	{
		if ( map_.empty() )
		{
			return {};
		}
		auto       boxes = textBoxes( map_, map_width_, map_height_, threshold, box_threshold );
		const auto sx    = static_cast<double>( image_width_ ) / map_width_;
		const auto sy    = static_cast<double>( image_height_ ) / map_height_;
		for ( Box& box : boxes )
		{
			const int x0 = std::clamp( static_cast<int>( std::floor( box.x * sx ) ), 0, image_width_ );
			const int y0 = std::clamp( static_cast<int>( std::floor( box.y * sy ) ), 0, image_height_ );
			const int x1 = std::clamp( static_cast<int>( std::ceil( ( box.x + box.width ) * sx ) ), 0, image_width_ );
			const int y1 = std::clamp( static_cast<int>( std::ceil( ( box.y + box.height ) * sy ) ), 0, image_height_ );
			box          = { .x            = x0,
			                 .y            = y0,
			                 .width        = x1 - x0,
			                 .height       = y1 - y0,
			                 .score        = box.score,
			                 .inner_x      = static_cast<int>( std::floor( box.inner_x * sx ) ),
			                 .inner_y      = static_cast<int>( std::floor( box.inner_y * sy ) ),
			                 .inner_width  = static_cast<int>( std::ceil( box.inner_width * sx ) ),
			                 .inner_height = static_cast<int>( std::ceil( box.inner_height * sy ) ) };
		}
		std::erase_if( boxes, []( const Box& box ) { return box.width < 4 || box.height < 4; } );
		return boxes;
	}

	TextLine PaddleOcr::recognize( const Image& image, const Box& box, bool prefer_vertical )
	{
		// Each recogniser reads its scripts; the reading worth most is the text's.
		const Recognizer*       chosen = nullptr;
		TextLine                best;
		std::pair<float, float> most;
		for ( const Recognizer& recognizer : recognizers_ )
		{
			TextLine line = read( recognizer, image, box, prefer_vertical );
			if ( const auto value = readingWorth( line, recognizer.reads, latin_ ); chosen == nullptr || value > most )
			{
				best   = std::move( line );
				chosen = &recognizer;
				most   = value;
			}
			if ( readSurely( best, chosen->reads ) )
			{
				break;
			}
		}
		if ( chosen == nullptr || meanConfidence( best ) >= 0.9F )
		{
			readMessage( image, best );
			return best;
		}
		// Stylised lettering (thick outlines, shadows, pixel fonts) reads better with another margin around it; the
		// most confident reading wins.
		const int side = std::max( 1, std::min( box.inner_width, box.inner_height ) );
		for ( const double margin : { 0.3, 0.5 } )
		{
			const int pad = static_cast<int>( std::lround( side * margin ) );
			const int x0  = std::max( 0, box.inner_x - pad );
			const int y0  = std::max( 0, box.inner_y - pad );
			const int x1  = std::min( image.width, box.inner_x + box.inner_width + pad );
			const int y1  = std::min( image.height, box.inner_y + box.inner_height + pad );
			Box       other{ box };
			other.x       = x0;
			other.y       = y0;
			other.width   = x1 - x0;
			other.height  = y1 - y0;
			TextLine line = read( *chosen, image, other, prefer_vertical || best.vertical );
			if ( line.vertical == best.vertical && meanConfidence( line ) > meanConfidence( best ) )
			{
				best = std::move( line );
			}
		}
		readMessage( image, best );
		return best;
	}

	void PaddleOcr::readMessage( const Image& image, TextLine& line ) const
	{
		// A label in Latin letters before a chat message leads every recogniser to read the message in Latin too (Bcem for
		// всем, 6 for б). Where it holds Latin letters or digits, the message is read again without the label.
		const std::size_t first = messageStart( line );
		const auto        latin = []( const Character& c ) {
			const char32_t letter = utf8::first( c.text );
			return ( letter >= U'A' && letter <= U'Z' ) || ( letter >= U'a' && letter <= U'z' ) || ( letter >= U'0' && letter <= U'9' );
		};
		if ( first == 0 || line.vertical || std::ranges::none_of( line.characters | std::views::drop( first ), latin ) )
		{
			return;
		}
		Box message   = line.box;
		message.x     = std::clamp( static_cast<int>( line.characters[first].from ) - std::max( 2, line.box.inner_height / 4 ), line.box.x, line.box.x + line.box.width - 2 );
		message.width = line.box.x + line.box.width - message.x;
		for ( const Recognizer& recognizer : recognizers_ )
		{
			takeWords( line, first, read( recognizer, image, message, false ), recognizer.reads );
		}
	}

	TextLine PaddleOcr::read( const Recognizer& recognizer, const Image& image, const Box& box, bool prefer_vertical )
	{
		TextLine line;
		line.box      = box;
		line.vertical = box.height * 2 >= box.width * 3 || ( prefer_vertical && box.height > box.width );
		const View view{ .image = &image, .box = box, .rotate = line.vertical };
		if ( view.width() < 2 || view.height() < 2 )
		{
			return line;
		}

		const int content = std::clamp( static_cast<int>( std::ceil( rec_height * static_cast<double>( view.width() ) / view.height() ) ), 1, rec_max_width );
		// Without blank room after it the end of a long line is misread.
		const int                         width = std::max( content * 3 / 2, rec_min_width );
		auto                              input = tensor( view, width, rec_height, content );
		const std::array<std::int64_t, 4> shape{ 1, 3, rec_height, width };
		const auto                        output = recognizer.model->run( input, shape );
		if ( !output || output->shape.size() != 3 )
		{
			return line;
		}
		const int  steps   = static_cast<int>( output->shape[1] );
		const int  classes = static_cast<int>( output->shape[2] );
		const auto decoded = decodeCtc( output->data, steps, classes, recognizer.dictionary );

		// Time steps map linearly onto the input width, of which `content` columns are the view.
		const double        step_px = static_cast<double>( width ) / steps * view.width() / content;
		const double        origin  = line.vertical ? box.y : box.x;
		const double        length  = view.width();
		std::vector<double> centres;
		centres.reserve( decoded.size() );
		for ( const Decoded& d : decoded )
		{
			centres.push_back( ( ( d.first + d.last + 1 ) / 2.0 ) * step_px );
		}
		for ( std::size_t i = 0; i < decoded.size(); ++i )
		{
			const double previous = i > 0 ? centres[i - 1] : ( centres[i] - ( i + 1 < centres.size() ? centres[i + 1] - centres[i] : centres[i] ) );
			const double next     = i + 1 < centres.size() ? centres[i + 1] : ( centres[i] + ( centres[i] - previous ) );
			const double from     = std::clamp( ( previous + centres[i] ) / 2.0, 0.0, length );
			const double to       = std::clamp( ( centres[i] + next ) / 2.0, 0.0, length );
			line.characters.push_back( { .text = japaneseForm( decoded[i].text ), .confidence = decoded[i].confidence, .from = static_cast<float>( origin + from ), .to = static_cast<float>( origin + to ) } );
		}
		return line;
	}

} // namespace lexiglance::ocr
