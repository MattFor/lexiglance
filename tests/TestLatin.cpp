#include "Test.h"

#include <lexiglance/config/Config.h>
#include <lexiglance/dictionary/Classify.h>
#include <lexiglance/dictionary/Dictionary.h>
#include <lexiglance/dictionary/Importer.h>
#include <lexiglance/language/Language.h>
#include <lexiglance/lookup/Translator.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// German and Polish: telling them from English and from each other, and looking up words that are spelled alike.
namespace
{

	namespace lg   = lexiglance;
	namespace test = lexiglance::test;

	const lg::lang::Language* german()
	{
		return lg::lang::findLanguage( "de" );
	}

	const lg::lang::Language* polish()
	{
		return lg::lang::findLanguage( "pl" );
	}

	void expectLanguage( std::string_view text, std::string_view code )
	{
		const auto* found = lg::lang::translationLanguage( text, lg::lang::findLanguage( "ja" ) );
		if ( const std::string_view actual = found != nullptr ? found->code() : "none"; actual != code )
		{
			test::report( std::string( "\"" ).append( text ).append( "\" is taken for " ).append( actual ), std::source_location::current() );
		}
	}

	const test::Registrar english_guard( "english is not taken for german or polish", [] {
		constexpr std::array<std::string_view, 36> english{
			"The war was not over when the men came home.",
			"I also want a gift for my dad",
			"He was so rot-proof that no one would die",
			"That man was in the bad hut",
			"In an hour we go to the bar, so be fast",
			"was so fast man",
			"hat trick in 10 min",
			"also bald",
			"no hat",
			"to be or not to be",
			"Do not touch the hot pan!",
			"Press any key to continue",
			"Start Game",
			"Load Game",
			"Options",
			"Save and exit",
			"File Edit View Tools Help",
			"Angst",
			"Kindergarten",
			"The Müller family lives in Düsseldorf",
			"Thomas Müller",
			"Łukasz joined the game",
			"Robert Lewandowski scored a goal against Köln",
			"Zażółć was here and he left",
			"gg wp",
			"brb 5 min",
			"lol ok",
			"xX_der_Koenig_Xx joined the server",
			"https://www.beispiel.de/ist/das/nicht/schön",
			"mail an.hans.und.ich@beispiel.de",
			"for ( int i = 0; i < 10; ++i ) { die( hut ); }",
			"The word \"und\" is German for and",
			"Doppelgänger is a loan word that we use in English",
			"Is that a dom in the park?",
			"I don't know, über cool maybe",
			"café and naïve are fine words",
		};
		for ( const std::string_view text : english )
		{
			expectLanguage( text, "none" );
		}
	} );

	const test::Registrar latin_languages( "german and polish are told apart", [] {
		for ( const std::string_view text : { "Wo bist du gerade?", "ich komme gleich, warte kurz", "Das Spiel ist nicht gespeichert.", "Möchtest du den Vorgang wirklich abbrechen?", "keine Ahnung", "wir müssen links rum, hinter dem Haus", "Koennen wir spaeter weiter machen?", "ja klar, wer kommt noch?", "Einstellungen speichern" } )
		{
			expectLanguage( text, "de" );
		}
		for ( const std::string_view text : { "Gdzie teraz jesteś?", "nie wiem co robić", "Gra nie została zapisana.", "Czy na pewno chcesz przerwać?", "zaraz wracam, poczekaj chwilę", "musimy isc w lewo, za domem", "Zapisz ustawienia", "dzieki, bardzo mi pomogles" } )
		{
			expectLanguage( text, "pl" );
		}
		// Other languages' letters are neither's, and scripts of their own are told as before.
		for ( const std::string_view text : { "Jag går till affären på torsdag", "¿Dónde está el baño, señor?", "Où est-ce que tu habites déjà ?" } )
		{
			expectLanguage( text, "none" );
		}
		expectLanguage( "了解 gg", "ja" );
		expectLanguage( "gg wp всем", "ru" );
	} );

	const test::Registrar latin_words( "words in english text are not looked up in german", [] {
		const std::vector<const lg::lang::Language*> both{ lg::lang::findLanguage( "ja" ), german(), polish() };
		const std::vector<const lg::lang::Language*> neither{ lg::lang::findLanguage( "ja" ), lg::lang::findLanguage( "ru" ) };
		test::expect( !lg::lang::startsInKnownScript( "war was not over", both, "The war was not over." ) );
		test::expect( !lg::lang::startsInKnownScript( "Settings", both ) );
		test::expect( lg::lang::startsInKnownScript( "war nicht vorbei", both, "Der Krieg war nicht vorbei." ) );
		// Unknown words alone may be anything: they are looked up.
		test::expect( lg::lang::startsInKnownScript( "Inventar", both ) && lg::lang::startsInKnownScript( "książka", both ) );
		test::expect( !lg::lang::startsInKnownScript( "Inventar", neither ) );
		test::expect( !lg::lang::foreignTo( "the 了解 of it", *lg::lang::findLanguage( "ja" ) ) );

		// An added language that names no words of its own: only what is plainly English is not in it.
		const auto french = lg::lang::parseLanguage( R"({"code": "fr", "script": ["0041-005A", "0061-007A", "00C0-00FF"]})" );
		test::expect( french && !lg::lang::foreignTo( "il me parle déjà", **french ) && lg::lang::foreignTo( "Press any key to continue", **french ) );

		auto among = both;
		lg::lang::keepSentenceLanguage( "Ten dom jest za duży.", among );
		test::expect( among == std::vector<const lg::lang::Language*>{ both[0], polish() } );
		among = both;
		lg::lang::keepSentenceLanguage( "Dom", among );
		test::expect( among == both );
	} );

	const test::Registrar latin_config( "german and polish are off until they are chosen", [] {
		const auto off = lg::lang::languagesOffUntilChosen();
		test::expect( off == std::vector<std::string>{ "de", "pl" } );
		test::expect( lg::config::Config{}.disabled_languages == off );
		// A file of an earlier version knows neither.
		const auto old = lg::config::Config::parse( R"({"disabled_languages": ["ko"]})" );
		test::expect( old && old->disabled_languages == std::vector<std::string>{ "ko", "de", "pl" } );
		lg::config::Config config;
		config.disabled_languages = { "ko", "pl" };
		const auto parsed         = lg::config::Config::parse( config.toJson() );
		test::expect( parsed && parsed->disabled_languages == config.disabled_languages );
	} );

	std::shared_ptr<const lg::dict::Dictionary> dictionaryOf( std::string_view name, std::string_view index, std::string_view terms )
	{
		const auto directory = test::scratch( name );
		std::ofstream( directory / "index.json" ) << index;
		std::ofstream( directory / "term_bank_1.json" ) << terms;
		if ( !test::expect( lg::dict::compile( directory, directory / "dictionary.lgd" ).has_value() ) )
		{
			return nullptr;
		}
		auto dictionary = lg::dict::Dictionary::open( directory / "dictionary.lgd" );
		return dictionary ? *dictionary : nullptr;
	}

	const test::Registrar latin_dictionaries( "a dictionary with latin headwords is only german if it says so", [] {
		constexpr std::string_view terms  = R"json([["war", "", "n", "", 0, ["x"], 1, ""], ["die", "", "v", "", 0, ["x"], 2, ""], ["taberu", "", "v", "", 0, ["to eat"], 3, ""]])json";
		const auto                 silent = dictionaryOf( "latin-silent", R"json({"title": "Words", "revision": "1", "format": 3})json", terms );
		const auto                 saying = dictionaryOf( "latin-saying", R"json({"title": "Wörter", "revision": "1", "format": 3, "sourceLanguage": "de"})json", terms );
		if ( test::expect( silent != nullptr && saying != nullptr ) )
		{
			test::expectEqual( lg::dict::dictionaryLanguage( *silent ), std::string() );
			test::expectEqual( lg::dict::dictionaryLanguage( *saying ), std::string( "de" ) );
		}
	} );

	const test::Registrar latin_in_use( "german stays read beside a dictionary that does not say its language", [] {
		const auto                                   enabled  = lg::lang::enabledLanguages( std::vector<std::string>{ "pl" } );
		const auto                                   read     = [&]( const std::vector<std::string>& codes ) { return lg::lang::languagesWithWords( enabled, codes ); };
		const auto* const                            japanese = lg::lang::findLanguage( "ja" );
		const std::vector<const lg::lang::Language*> both{ japanese, german() };
		test::expect( read( { "ja" } ) == std::vector<const lg::lang::Language*>{ japanese } );
		test::expect( std::ranges::is_permutation( read( { "ja", "" } ), both ) );
		// With no other to go by, nothing is left out.
		test::expect( read( { "" } ) == enabled && read( {} ) == enabled );
	} );

	const test::Registrar latin_lookups( "german and polish lookups", [] {
		const auto german_words = dictionaryOf( "german", R"json({"title": "German", "revision": "1", "format": 3, "sourceLanguage": "de"})json", R"json([
			["Haus", "", "n", "", 0, ["house"], 1, ""],
			["Häuser", "", "non-lemma", "", 0, [["Haus", ["nominative plural"]]], 0, ""],
			["schön", "", "adj", "", 0, ["beautiful"], 2, ""], ["schon", "", "adv", "", 0, ["already"], 3, ""],
			["Maße", "", "n", "", 0, ["measures"], 4, ""], ["Masse", "", "n", "", 0, ["mass"], 5, ""],
			["müssen", "", "v", "", 0, ["must"], 6, ""], ["grüßen", "", "v", "", 0, ["to greet"], 7, ""], ["Ärzte", "", "n", "", 0, ["doctors"], 8, ""],
			["Angst", "", "n", "", 0, ["fear"], 9, ""], ["in", "", "prep", "", 0, ["in"], 10, ""], ["geht", "", "v", "", 0, ["goes"], 11, ""],
			["dom", "", "x", "", 0, ["not a word"], 12, ""], ["Geschwindigkeitsbegrenzung", "", "n", "", 0, ["speed limit"], 13, ""]
		])json" );
		const auto polish_words = dictionaryOf( "polish", R"json({"title": "Polish", "revision": "1", "format": 3, "sourceLanguage": "pl"})json", R"json([
			["dom", "", "n", "", 0, ["house"], 1, ""], ["zrobić", "", "v", "", 0, ["to do"], 2, ""],
			["łaska", "", "n", "", 0, ["grace"], 3, ""], ["laska", "", "n", "", 0, ["cane"], 4, ""]
		])json" );
		if ( !test::expect( german_words != nullptr && polish_words != nullptr ) )
		{
			return;
		}
		std::vector<lg::lookup::LoadedDictionary> loaded;
		loaded.push_back( { .dictionary = german_words, .styles = nullptr, .name = "German" } );
		loaded.push_back( { .dictionary = polish_words, .styles = nullptr, .name = "Polish" } );
		const auto set = std::make_shared<const lg::lookup::DictionarySet>( std::move( loaded ) );

		lg::lookup::Translator translator;
		const auto             found = [&]( std::string_view text, const lg::lang::Language* language ) {
			const auto  result = translator.lookup( set, text, { .language = language, .languages = { language } } );
			std::string out;
			for ( const auto& term : result.terms )
			{
				out.append( out.empty() ? "" : " " ).append( term.expression );
			}
			return out;
		};
		test::expectEqual( found( "Häuser sind", german() ), std::string( "Haus" ) );
		test::expectEqual( found( "haus", german() ), std::string( "Haus" ) );
		// Typed without umlauts and ß, unless that is a word itself; an umlaut left out altogether is another word.
		test::expectEqual( found( "schoen", german() ), std::string( "schön" ) );
		test::expectEqual( found( "schon", german() ), std::string( "schon" ) );
		test::expectEqual( found( "muessen", german() ), std::string( "müssen" ) );
		test::expectEqual( found( "gruessen", german() ), std::string( "grüßen" ) );
		test::expectEqual( found( "Aerzte", german() ), std::string( "Ärzte" ) );
		test::expectEqual( found( "Masse", german() ), std::string( "Masse" ) );
		test::expectEqual( found( "GRÜSSEN", german() ), std::string( "grüßen" ) );
		// The start of a word is no word (in), but for the long first part of a compound.
		test::expectEqual( found( "Inventar", german() ), std::string() );
		test::expectEqual( found( "Angsthase", german() ), std::string( "Angst" ) );
		test::expectEqual( found( "geht's", german() ), std::string( "geht" ) );
		// Whole, however long the text looked up may be.
		test::expect( !translator.lookup( set, "Geschwindigkeitsbegrenzung", { .max_length = 16, .language = german(), .languages = { german() } } ).terms.empty() );
		test::expectEqual( found( "zrobic", polish() ), std::string( "zrobić" ) );
		test::expectEqual( found( "laska", polish() ), std::string( "laska" ) );
		test::expectEqual( found( "łaska", polish() ), std::string( "łaska" ) );
		// Only the dictionaries of the languages looked in.
		test::expectEqual( found( "dom", polish() ), std::string( "dom" ) );
		test::expectEqual( translator.lookup( set, "dom", { .language = polish(), .languages = { polish() } } ).terms.front().definitions.size(), std::size_t{ 1 } );
	} );

} // namespace
