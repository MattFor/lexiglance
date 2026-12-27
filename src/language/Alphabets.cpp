#include <lexiglance/core/Json.h>
#include <lexiglance/core/Text.h>
#include <lexiglance/core/Utf8.h>
#include <lexiglance/language/Addon.h>

#include <algorithm>
#include <array>
#include <format>
#include <ranges>
#include <string>
#include <utility>

// Language files for people who write no JSON: an alphabet, a name and a code give the rest.
namespace lexiglance::lang::addon
{

	namespace
	{

		// Letters and the marks on them only: a range with punctuation in it would have it looked up. The order of the
		// list in the settings application.
		constexpr std::array table{
			Alphabet{ .script = "Latn", .name = text::mark( "Latin" ), .ranges = "0041-005A 0061-007A 00C0-00D6 00D8-00F6 00F8-024F 1E00-1EFF", .joiners = "-", .ocr = true },
			Alphabet{ .script = "Cyrl", .name = text::mark( "Cyrillic" ), .ranges = "0400-052F 1C80-1C8F 2DE0-2DFF A640-A69F", .joiners = "-'’", .paddle = "PP-OCRv5/rec/cyrillic_PP-OCRv5_rec_mobile.onnx", .ocr = true },
			Alphabet{ .script = "Grek", .name = text::mark( "Greek" ), .ranges = "0370-037D 037F-0386 0388-03FF 1F00-1FFF", .joiners = "-", .paddle = "PP-OCRv5/rec/el_PP-OCRv5_rec_mobile.onnx", .ocr = true },
			Alphabet{ .script = "Arab", .name = text::mark( "Arabic" ), .ranges = "0620-065F 066E-06D3 06D5-06DC 06DF-06E8 06EA-06EF 06FA-06FF 0750-077F 08A0-08FF", .joiners = "\u200C", .paddle = "PP-OCRv5/rec/arabic_PP-OCRv5_rec_mobile.onnx", .marks = "0640 064B-065F 0670", .right_to_left = true, .ocr = true },
			Alphabet{ .script = "Hebr", .name = text::mark( "Hebrew" ), .ranges = "0591-05BD 05BF 05C1-05C2 05C4-05C5 05C7 05D0-05EA 05EF-05F4", .marks = "0591-05BD 05BF 05C1-05C2 05C4-05C5 05C7", .right_to_left = true },
			Alphabet{ .script = "Deva", .name = text::mark( "Devanagari" ), .ranges = "0900-0963 0971-097F A8E0-A8FF", .joiners = "\u200C\u200D", .paddle = "PP-OCRv5/rec/devanagari_PP-OCRv5_rec_mobile.onnx", .ocr = true },
			Alphabet{ .script = "Beng", .name = text::mark( "Bengali" ), .ranges = "0980-09FE", .joiners = "\u200C\u200D" },
			Alphabet{ .script = "Guru", .name = text::mark( "Gurmukhi" ), .ranges = "0A00-0A75", .joiners = "\u200C\u200D" },
			Alphabet{ .script = "Gujr", .name = text::mark( "Gujarati" ), .ranges = "0A80-0AEF 0AF9-0AFF", .joiners = "\u200C\u200D" },
			Alphabet{ .script = "Orya", .name = text::mark( "Odia" ), .ranges = "0B00-0B6F 0B71", .joiners = "\u200C\u200D" },
			Alphabet{ .script = "Taml", .name = text::mark( "Tamil" ), .ranges = "0B80-0BEF", .joiners = "\u200C", .paddle = "PP-OCRv5/rec/ta_PP-OCRv5_rec_mobile.onnx", .ocr = true },
			Alphabet{ .script = "Telu", .name = text::mark( "Telugu" ), .ranges = "0C00-0C6F", .joiners = "\u200C\u200D", .paddle = "PP-OCRv5/rec/te_PP-OCRv5_rec_mobile.onnx", .ocr = true },
			Alphabet{ .script = "Knda", .name = text::mark( "Kannada" ), .ranges = "0C80-0CF3", .joiners = "\u200C\u200D" },
			Alphabet{ .script = "Mlym", .name = text::mark( "Malayalam" ), .ranges = "0D00-0D6F 0D7A-0D7F", .joiners = "\u200C\u200D" },
			Alphabet{ .script = "Sinh", .name = text::mark( "Sinhala" ), .ranges = "0D80-0DF3", .joiners = "\u200D" },
			Alphabet{ .script = "Thai", .name = text::mark( "Thai" ), .ranges = "0E01-0E3A 0E40-0E4E", .paddle = "PP-OCRv5/rec/th_PP-OCRv5_rec_mobile.onnx", .ocr = true },
			Alphabet{ .script = "Laoo", .name = text::mark( "Lao" ), .ranges = "0E81-0ECE 0EDC-0EDF" },
			Alphabet{ .script = "Tibt", .name = text::mark( "Tibetan" ), .ranges = "0F00 0F18-0F19 0F35-0F39 0F40-0FBC" },
			Alphabet{ .script = "Mymr", .name = text::mark( "Burmese" ), .ranges = "1000-103F 1050-109F A9E0-A9FF AA60-AA7F" },
			Alphabet{ .script = "Khmr", .name = text::mark( "Khmer" ), .ranges = "1780-17D3 17D7 17DC-17DD" },
			Alphabet{ .script = "Geor", .name = text::mark( "Georgian" ), .ranges = "10A0-10FA 10FC-10FF 1C90-1CBF 2D00-2D2F", .joiners = "-" },
			Alphabet{ .script = "Armn", .name = text::mark( "Armenian" ), .ranges = "0531-0556 0561-0588", .joiners = "-" },
			Alphabet{ .script = "Ethi", .name = text::mark( "Ethiopic" ), .ranges = "1200-135F 1380-139F 2D80-2DDF" },
			Alphabet{ .script = "Hang", .name = text::mark( "Hangul" ), .ranges = "1100-11FF 3130-318F AC00-D7AF", .paddle = "PP-OCRv5/rec/korean_PP-OCRv5_rec_mobile.onnx", .ocr = true },
			Alphabet{ .script = "Hani", .name = text::mark( "Chinese characters" ), .ranges = "3400-4DBF 4E00-9FFF F900-FAFF 20000-323AF", .ocr = true },
			// Any other: its letters are typed.
			Alphabet{ .script = "Zzzz", .name = text::mark( "Another one" ) },
		};

		constexpr std::string_view wty = "https://github.com/yomidevs/wiktionary-to-yomitan";

		// The models of tessdata_fast that are named by the ISO 639-2 code alone.
		constexpr std::string_view tesseract_models = " afr amh ara asm aze bel ben bod bos bre bul cat ceb ces chr cos cym dan deu div dzo ell eng enm epo est eus fao fas fil fin fra frm fry gla gle glg grc guj hat heb hin hrv hun hye iku ind isl ita jav jpn kan kat kaz khm kir kmr kor lao lat lav lit ltz mal mar mkd mlt mon mri msa mya nep nld nor oci ori pan pol por pus que ron rus san sin slk slv snd spa sqi srp sun swa swe syr tam tat tel tgk tha tir ton tur uig ukr urd uzb vie yid yor ";

	} // namespace

	std::string_view tesseractName( std::string_view iso639 )
	{
		const auto at = iso639.size() == 3 ? tesseract_models.find( iso639 ) : std::string_view::npos;
		return at != std::string_view::npos && tesseract_models[at - 1] == ' ' && tesseract_models[at + 3] == ' ' ? tesseract_models.substr( at, 3 ) : std::string_view();
	}

	std::span<const Alphabet> alphabets()
	{
		return table;
	}

	std::string dictionaryAddress( std::string_view code )
	{
		return std::format( "https://huggingface.co/datasets/daxida/wty-release/resolve/main/latest/dict/{0}/en/wty-{0}-en.zip", code );
	}

	std::string codeFor( std::string_view name )
	{
		std::string code;
		for ( const char c : name )
		{
			const char lower = c >= 'A' && c <= 'Z' ? static_cast<char>( c - 'A' + 'a' ) : c;
			if ( lower >= 'a' && lower <= 'z' )
			{
				code.push_back( lower );
			}
			else if ( !code.empty() && code.back() != '-' )
			{
				code.push_back( '-' );
			}
		}
		code.resize( std::min<std::size_t>( code.size(), 16 ) );
		while ( code.ends_with( '-' ) )
		{
			code.pop_back();
		}
		return code;
	}

	std::string compose( const Draft& draft )
	{
		const Alphabet& alphabet = draft.alphabet != nullptr ? *draft.alphabet : table.front();
		json::Writer    out( true );
		out.beginObject().field( "code", draft.code ).field( "name", draft.name.empty() ? draft.code : draft.name );

		std::u32string letters;
		for ( const char32_t c : utf8::codepoints( draft.letters ) )
		{
			if ( c > U' ' && !letters.contains( c ) )
			{
				letters.push_back( c );
			}
		}
		// Each range as text and as numbers, "0640" being a range of one.
		const auto ranges = []( std::string_view text ) {
			std::vector<std::pair<std::string_view, std::pair<char32_t, char32_t>>> all;
			for ( const auto part : text | std::views::split( ' ' ) )
			{
				const std::string_view range( part );
				const auto             number = []( std::string_view digits ) { return static_cast<char32_t>( std::stoul( std::string( digits ), nullptr, 16 ) ); };
				if ( !range.empty() )
				{
					all.emplace_back( range, std::pair{ number( range.substr( 0, range.find( '-' ) ) ), number( range.substr( range.find( '-' ) + 1 ) ) } );
				}
			}
			return all;
		};
		const auto script = ranges( alphabet.ranges );
		out.key( "script" ).beginArray();
		for ( const auto& [text, range] : script )
		{
			out.value( text );
		}
		for ( const char32_t c : letters )
		{
			if ( std::ranges::none_of( script, [c]( const auto& range ) { return c >= range.second.first && c <= range.second.second; } ) )
			{
				out.value( std::format( "{:04X}", static_cast<std::uint32_t>( c ) ) );
			}
		}
		out.endArray();
		if ( !alphabet.joiners.empty() )
		{
			out.field( "word_characters", alphabet.joiners );
		}
		if ( !alphabet.marks.empty() )
		{
			out.key( "folds" ).beginObject();
			for ( const auto& [text, range] : ranges( alphabet.marks ) )
			{
				for ( char32_t c = range.first; c <= range.second; ++c )
				{
					std::string mark;
					utf8::append( mark, c );
					out.field( mark, "" );
				}
			}
			out.endObject();
		}
		if ( !letters.empty() && !alphabet.ranges.empty() )
		{
			std::string distinctive;
			std::ranges::for_each( letters, [&]( char32_t c ) { utf8::append( distinctive, c ); } );
			out.field( "distinctive_letters", distinctive );
		}
		if ( !draft.sample.empty() )
		{
			out.field( "sample_text", draft.sample ).key( "sample_words" ).beginArray().value( draft.sample ).endArray();
		}
		if ( !alphabet.paddle.empty() || !draft.tesseract.empty() )
		{
			out.key( "ocr" ).beginObject();
			if ( !alphabet.paddle.empty() )
			{
				out.field( "paddle", alphabet.paddle );
			}
			if ( !draft.tesseract.empty() )
			{
				out.field( "tesseract", draft.tesseract );
			}
			out.endObject();
		}
		if ( draft.dictionary )
		{
			out.key( "dictionaries" ).beginArray().beginObject();
			out.field( "name", std::format( "Wiktionary {}-English", draft.name ) )
					.field( "category", "Terms" )
					.field( "title", std::format( "wty-{}-en", draft.code ) )
					.field( "description", std::format( "{}-English dictionary built from Wiktionary by kaikki.org and wty.", draft.name ) )
					.field( "homepage", wty )
					.field( "download", dictionaryAddress( draft.code ) );
			out.endObject().endArray();
		}
		out.endObject();
		return out.take();
	}

} // namespace lexiglance::lang::addon
