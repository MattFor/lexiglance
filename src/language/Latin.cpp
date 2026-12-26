#include "Latin.h"

#include <lexiglance/core/Utf8.h>
#include <lexiglance/language/Case.h>
#include <lexiglance/language/Language.h>

#include <algorithm>
#include <cstddef>
#include <string>

namespace lexiglance::lang
{

	namespace
	{

		// Common in English, and hardly ever words of German or Polish (hat, war, die; to, do, on): a space before and after
		// each.
		constexpr std::u32string_view english_words =
				U" the you of he it that for and this have she his me are with not what can your they there has had know from about "
				U"time out up we get at if how one but when were would did just been who than more should our people some us got now "
				U"never much could why where work please need make day many too only any really something into their tell or new made "
				U"back money say said must two well always way right before after off over them other does thought down anything "
				U"better today little every give old look first put three years because nothing these find asked again away without "
				U"wanted ever world which being things makes hard great read keep used best around call friends believe feel hear "
				U"understand soon morning gave cannot water use done found enough wants own stay each those looking mind few then "
				U"through himself since yet hope might someone its matter both true knew having him want think see be is as good like "
				U"very here come take let going doing getting yes thanks dont didnt doesnt isnt cant wont ive youre thats whats lets "
				U"gonna wanna gotta "
				U"file edit view settings search save close cancel delete loading press enter exit your next click download upload ";

		struct Counts
		{
			std::size_t words = 0;
			std::size_t own   = 0;
			// Capitalised words that merely have a letter of the language, which a name has too (Müller).
			std::size_t names = 0;
			// English words, and those with a letter the language lacks (på, año).
			std::size_t other = 0;

			// More of another language than of this one. One whose file has no words to tell it by may have words English
			// has too (il me parle), so there it takes a third of all.
			[[nodiscard]] bool foreign( const Language& language ) const
			{
				return language.distinctiveWords().empty() ? other * 3 > words : other > own + names;
			}
		};

		bool isLetter( char32_t c ) noexcept
		{
			return ( c >= U'a' && c <= U'z' ) || ( c >= U'A' && c <= U'Z' ) || ( c >= 0xC0 && c <= 0x24F && c != 0xD7 && c != 0xF7 ) || c == 0x1E9E;
		}

		bool isSpace( char32_t c ) noexcept
		{
			return c <= U' ' || c == 0xA0 || c == 0x3000;
		}

		bool isWordCharacter( char32_t c ) noexcept
		{
			return isLetter( c ) || c == U'\'' || c == U'’';
		}

		// How many of the characters `text` starts with are `wanted`, or are not.
		std::size_t run( std::u32string_view text, bool ( *wanted )( char32_t ), bool or_not = false ) noexcept
		{
			std::size_t length = 0;
			while ( length < text.size() && wanted( text[length] ) != or_not )
			{
				++length;
			}
			return length;
		}

		// Links, addresses, nicknames and code (der-kaiser.de, das_boot, x86) have no words that tell a language.
		bool isMachineText( std::u32string_view chunk )
		{
			for ( std::size_t i = 0; i < chunk.size(); ++i )
			{
				const char32_t c      = chunk[i];
				const bool     inside = i > 0 && i + 1 < chunk.size() && isLetter( chunk[i - 1] ) && isLetter( chunk[i + 1] );
				if ( ( c >= U'0' && c <= U'9' ) || std::u32string_view( U"_@/\\#=<>{}|" ).contains( c ) || ( inside && ( c == U'.' || c == U':' ) ) )
				{
					return true;
				}
			}
			return false;
		}

		void countWord( std::u32string_view word, const Language& language, Counts& counts )
		{
			// Don't, we're, I'll: the ending is English. Before any other (geht's, that's) is a word as good as others.
			const std::u32string_view base   = word.substr( 0, run( word, isLetter ) );
			const std::u32string_view ending = word.substr( std::min( base.size() + 1, word.size() ) );
			if ( base.empty() )
			{
				return;
			}
			std::u32string key( 1, U' ' );
			for ( const char32_t c : base )
			{
				key.push_back( lowercase( c ) );
			}
			key.push_back( U' ' );
			++counts.words;
			const auto own     = [&]( char32_t c ) { return language.distinctiveLetters().contains( c ); };
			const auto foreign = [&]( char32_t c ) { return c > 0x7F && !own( c ) && !language.distinctiveLetters().empty(); };
			if ( language.distinctiveWords().contains( key ) )
			{
				++counts.own;
			}
			else if ( std::ranges::contains( std::initializer_list<std::u32string_view>{ U"t", U"re", U"ll", U"ve" }, ending ) || english_words.contains( key ) || std::ranges::any_of( base, foreign ) )
			{
				++counts.other;
			}
			else if ( std::ranges::any_of( base, own ) )
			{
				++( isUppercase( word.front() ) ? counts.names : counts.own );
			}
		}

		Counts countsOf( std::string_view text, const Language& language )
		{
			Counts               counts;
			const std::u32string all = utf8::toUtf32( text );
			for ( std::u32string_view rest( all ); !rest.empty(); )
			{
				std::u32string_view chunk = rest.substr( 0, run( rest, isSpace, true ) );
				rest.remove_prefix( std::min( chunk.size() + 1, rest.size() ) );
				if ( isMachineText( chunk ) )
				{
					continue;
				}
				while ( !chunk.empty() )
				{
					chunk.remove_prefix( run( chunk, isLetter, true ) );
					const std::u32string_view word = chunk.substr( 0, run( chunk, isWordCharacter ) );
					countWord( word, language, counts );
					chunk.remove_prefix( word.size() );
				}
			}
			return counts;
		}

	} // namespace

	bool readsAs( std::string_view text, const Language& language )
	{
		const Counts counts = countsOf( text, language );
		if ( counts.foreign( language ) )
		{
			return false;
		}
		const std::size_t own = counts.own + counts.names;
		return language.distinctiveWords().empty() || ( counts.own > 0 && own > counts.other && own * 6 >= counts.words );
	}

	bool foreignTo( std::string_view text, const Language& language )
	{
		return language.latin() && countsOf( text, language ).foreign( language );
	}

} // namespace lexiglance::lang
