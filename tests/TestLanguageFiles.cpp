#include "Test.h"

#include <lexiglance/dictionary/WordRules.h>
#include <lexiglance/language/Deinflector.h>
#include <lexiglance/language/Language.h>

#include <algorithm>
#include <format>

// Languages defined by files: what a file can say, and what is refused.
namespace
{

	namespace lg   = lexiglance;
	namespace test = lexiglance::test;

	const test::Registrar language_file( "a language defined by a file", [] {
		auto defined = lg::lang::parseLanguage( R"({
			"code": "xx", "name": "Testish", "script": ["0400-04FF", "0500"], "word_characters": "-",
			"folds": {"ё": "е"}, "sample_words": ["кот", "книга"], "commons_prefix": "Xx",
			"ocr": {"paddle": "PP-OCRv5/rec/eslav_PP-OCRv5_rec_mobile.onnx", "replaces": "rec-old.onnx", "tesseract": "xxx"},
			"minimum_stem": 2,
			"rules": [
				{"inflected": "ами", "dictionary": "а", "class": "n", "form": "instrumental plural"},
				{"inflected": "ого", "dictionary": "ый", "class": "adj", "form": "genitive"}
			],
			"dictionaries": [{"name": "X", "category": "Terms", "title": "x", "download": "https://example.invalid/x.zip"}]
		})" );
		if ( !test::expect( defined.has_value() ) )
		{
			return;
		}
		const auto& language = **defined;
		test::expect( language.code() == "xx" && language.name() == "Testish" );
		test::expect( language.isScriptCharacter( U'ж' ) && language.isScriptCharacter( 0x0500 ) && !language.isScriptCharacter( U'a' ) );
		test::expect( language.isLookupCharacter( U'-' ) && !language.isLookupCharacter( U' ' ) );
		test::expect( language.sampleWords().size() == 2 && language.sampleText() == "кот книга" && language.commonsPrefix() == "Xx" );
		test::expect( language.ocrModels().tesseract == "xxx" && language.ocrModels().paddleFile() == "rec-eslav_PP-OCRv5_rec_mobile.onnx" && language.ocrModels().replaces == "rec-old.onnx" );
		test::expect( language.folds().size() == 1 && language.recommendedDictionaries().size() == 1 && language.recommendedDictionaries().front().title == "x" );

		std::vector<lg::lang::Deinflection> results;
		language.deinflector().deinflect( "книгами", results );
		test::expect( std::ranges::any_of( results, []( const auto& d ) { return d.text == "книга" && ( d.conditions & lg::dict::rule::noun ) != 0; } ) );
		// Folded spellings are searched: ЁЛКИ in lower case and with е.
		std::vector<lg::lang::TextVariant> variants;
		language.variants( U"ЁЛКИ", variants );
		test::expect( std::ranges::any_of( variants, []( const auto& v ) { return v.text == "елки"; } ) );
	} );

	const test::Registrar model_names( "a language file names OCR models, not paths or addresses", [] {
		const auto accepted = []( std::string_view key, std::string_view name ) {
			return lg::lang::parseLanguage( std::format( R"({{"code": "xx", "script": ["0400-04FF"], "ocr": {{"{}": "{}"}}}})", key, name ) ).has_value();
		};
		for ( const std::string_view key : { "paddle", "replaces", "tesseract", "tesseract_vertical" } )
		{
			for ( const std::string_view name : { "", "jpn_vert", "script/Cyrillic", "PP-OCRv5/rec/el_PP-OCRv5_rec_mobile.onnx" } )
			{
				test::expect( accepted( key, name ) );
			}
			for ( const std::string_view name : { "..", "../x.onnx", "a/../../x.onnx", "/etc/x.onnx", "a//x.onnx", "a/", ".hidden", "https://example.invalid/x.onnx", "C:x.onnx", R"(..\\x.onnx)", "x.onnx?y", "x#y", "%2e%2e/x", "a b", "модель" } )
			{
				test::expect( !accepted( key, name ) );
			}
		}
	} );

	const test::Registrar spaced_language_files( "whether a language file separates its words", [] {
		// By its script unless the file says: Chinese characters and Thai are written without spaces.
		const auto spaced = []( std::string_view json ) {
			auto defined = lg::lang::parseLanguage( json );
			return defined.has_value() && ( *defined )->separatesWords();
		};
		test::expect( spaced( R"({"code": "xx", "script": ["0400-04FF"]})" ) );
		test::expect( !spaced( R"({"code": "xx", "script": ["4E00-9FFF"]})" ) );
		test::expect( !spaced( R"({"code": "xx", "script": ["0E00-0E7F"]})" ) );
		test::expect( spaced( R"({"code": "xx", "script": ["4E00-9FFF"], "spaces": true})" ) );
		test::expect( !spaced( R"({"code": "xx", "script": ["0400-04FF"], "spaces": false})" ) );
		test::expect( !lg::lang::findLanguage( "ja" )->separatesWords() );
		for ( const std::string_view code : { "ru", "uk", "ko", "el", "de", "pl" } )
		{
			test::expect( lg::lang::findLanguage( code )->separatesWords() );
		}
	} );

	const test::Registrar broken_language_files( "mistakes in a language file are reported", [] {
		test::expect( !lg::lang::parseLanguage( R"({"name": "No code", "script": ["0400-04FF"]})" ).has_value() );
		test::expect( !lg::lang::parseLanguage( R"({"code": "xx"})" ).has_value() );
		test::expect( !lg::lang::parseLanguage( R"({"code": "xx", "script": ["zz"]})" ).has_value() );
		test::expect( !lg::lang::parseLanguage( R"({"code": "xx", "script": ["0500-0400"]})" ).has_value() );
		test::expect( !lg::lang::parseLanguage( R"({"code": "xx", "script": ["0400"], "folds": {"ab": "c"}})" ).has_value() );
		test::expect( !lg::lang::parseLanguage( R"({"code": "xx", "script": ["0061-007A"], "spellings": {"a": "b"}})" ).has_value() );
		test::expect( !lg::lang::parseLanguage( R"({"code": "xx", "script": ["0400"], "rules": [{"inflected": "a", "dictionary": "b", "class": "nonsense"}]})" ).has_value() );
		test::expect( !lg::lang::parseLanguage( "not json" ).has_value() );
		// Thousands of spellings would make a lookup take minutes.
		std::string many;
		for ( int i = 0; i < 33; ++i )
		{
			many.append( std::format( R"({}"a{:02}": "b")", i == 0 ? "" : ", ", i ) );
		}
		test::expect( !lg::lang::parseLanguage( std::format( R"({{"code": "xx", "script": ["0061-007A"], "spellings": {{{}}}}})", many ) ).has_value() );
	} );

	const test::Registrar builtin_language_files( "the built-in languages and their dictionaries", [] {
		for ( const std::string_view code : { "ja", "ru", "uk", "ko", "el", "de", "pl" } )
		{
			const auto* language = lg::lang::findLanguage( code );
			test::expect( language != nullptr && !language->recommendedDictionaries().empty() && !language->sampleWords().empty() );
		}
		test::expectEqual( lg::lang::languages().front()->code(), std::string_view( "ja" ) );
		// Russian and Ukrainian share one model, compact only, with source.spm from elsewhere; each new model names the one
		// an earlier version downloaded, which translates until it is.
		const auto& russian = lg::lang::findLanguage( "ru" )->translationModel();
		test::expect( russian.directory() == lg::lang::findLanguage( "uk" )->translationModel().directory() && russian.compactOnly() && !russian.vocabulary_repository.empty() );
		for ( const std::string_view code : { "ja", "ru", "uk" } )
		{
			const auto& model = lg::lang::findLanguage( code )->translationModel();
			test::expect( model.replaces.size() == 1 && model.replaces.front().directory() == std::format( "opus-mt-{}-en", code ) && model.revision.size() == 40 );
		}
		test::expect( lg::lang::languagesDirectory().filename() == "languages" );
	} );

} // namespace
