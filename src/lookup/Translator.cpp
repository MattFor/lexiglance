#include <lexiglance/lookup/Translator.h>

#include <lexiglance/core/Hash.h>
#include <lexiglance/core/Json.h>
#include <lexiglance/core/MappedFile.h>
#include <lexiglance/core/Utf8.h>
#include <lexiglance/dictionary/SearchKey.h>

#include <algorithm>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <tuple>

namespace lexiglance::lookup
{

	namespace
	{

		using dict::format::GlossKind;
		using dict::format::GlossRecord;
		using dict::format::TermRecord;

		// Form-of entries can point at other form-of entries (читающего -> читающий -> читать): followed this far.
		constexpr int max_form_depth = 3;
		// Routes followed through one form-of entry: each says what the text is of it, but pronoun tables have dozens.
		constexpr std::size_t max_form_routes = 4;
		// Bytes of what the text is of an entry, from which on no other route is added: pronouns came to 17,000.
		constexpr std::size_t enough_form_text = 400;

		// Rules applied, or the one step a form-of entry stands for; unresolved form-of entries go last.
		std::size_t steps( const TermEntry& entry ) noexcept
		{
			return entry.inflection_count + ( entry.form_of.empty() ? 0U : 1U ) + ( entry.unresolved ? 2U : 0U );
		}

		// Entries that only say which word they are a form of ("книги": genitive singular of книга), as Wiktionary's
		// dictionaries list every inflected form.
		bool isFormOf( const dict::Dictionary& dictionary, const TermRecord& term )
		{
			const auto glossary = dictionary.glossary( term );
			return !glossary.empty() && std::ranges::all_of( glossary, []( const GlossRecord& gloss ) { return gloss.kind == GlossKind::Deinflection; } );
		}

		// Whether every word of a form is in another: "first-person singular present" in the same with "indicative".
		bool saidBy( std::string_view shorter, std::string_view longer )
		{
			return std::ranges::all_of( std::views::split( shorter, ' ' ), [&]( const auto& word ) {
				return std::ranges::any_of( std::views::split( longer, ' ' ), [&]( const auto& other ) { return std::ranges::equal( word, other ); } );
			} );
		}

		// Adds forms to a list of them ("genitive singular, nominative plural"), without those another one says already.
		void addForms( std::string& list, std::string_view forms )
		{
			static constexpr std::string_view comma = ", ";
			const auto                        join  = []( std::string& out, std::string_view form ) { out.append( out.empty() ? "" : comma ).append( form ); };
			// What follows a « is said of every form before it.
			if ( list.contains( "«" ) || forms.contains( "«" ) )
			{
				if ( !list.contains( forms ) )
				{
					join( list, forms );
				}
				return;
			}
			for ( const auto part : std::views::split( forms, comma ) )
			{
				const std::string_view form( part.begin(), part.end() );
				std::string            kept;
				bool                   said = false;
				for ( const auto listed : std::views::split( std::string_view( list ), comma ) )
				{
					const std::string_view other( listed.begin(), listed.end() );
					said = said || saidBy( form, other );
					if ( said || !saidBy( other, form ) )
					{
						join( kept, other );
					}
				}
				if ( !said )
				{
					join( kept, form );
				}
				list = std::move( kept );
			}
		}

		struct FormOf
		{
			std::string lemma;
			std::string description;
		};

		// The words a form-of entry points at, each with what the entry is of it: ["книга", ["genitive singular"]].
		std::vector<FormOf> formsOf( const dict::Dictionary& dictionary, const TermRecord& term )
		{
			std::vector<FormOf> forms;
			for ( const GlossRecord& gloss : dictionary.glossary( term ) )
			{
				const auto document = json::Document::parse( std::string( dictionary.string( gloss.data ) ) );
				if ( !document || document->root()[0].asString().empty() )
				{
					continue;
				}
				const json::Value& root = document->root();
				std::string        description;
				for ( const json::Value& rule : root[1].items() )
				{
					if ( !rule.asString().empty() )
					{
						addForms( description, rule.asString() );
					}
				}
				const std::string_view lemma = root[0].asString();
				if ( const auto it = std::ranges::find( forms, lemma, &FormOf::lemma ); it == forms.end() )
				{
					forms.push_back( { .lemma = std::string( lemma ), .description = std::move( description ) } );
				}
				else
				{
					addForms( it->description, description );
				}
			}
			return forms;
		}

		// Searches for terms and for what is known of them (frequencies, pitch accents), as search() makes them.
		struct Terms
		{
			static auto slot( const dict::Dictionary& dictionary, std::uint64_t hash )
			{
				return dictionary.termSlot( hash );
			}
			static auto find( const dict::Dictionary& dictionary, std::uint64_t hash )
			{
				return dictionary.findTerms( hash );
			}
			static auto records( const dict::Dictionary& dictionary )
			{
				return dictionary.terms();
			}
			static void readAhead( ReadAhead& pages, const dict::Dictionary& dictionary, const TermRecord& term )
			{
				pages.add( std::span( dictionary.string( term.expression ) ) );
				pages.add( std::span( dictionary.string( term.reading ) ) );
				pages.add( dictionary.glossary( term ) );
			}
		};

		struct Meta
		{
			static auto slot( const dict::Dictionary& dictionary, std::uint64_t hash )
			{
				return dictionary.metaSlot( hash );
			}
			static auto find( const dict::Dictionary& dictionary, std::uint64_t hash )
			{
				return dictionary.findMeta( hash );
			}
			static auto records( const dict::Dictionary& dictionary )
			{
				return dictionary.meta();
			}
			static void readAhead( ReadAhead& pages, const dict::Dictionary& dictionary, const dict::format::MetaRecord& meta )
			{
				pages.add( std::span( dictionary.string( meta.expression ) ) );
				pages.add( std::span( dictionary.string( meta.reading ) ) );
				pages.add( std::span( dictionary.string( meta.display ) ) );
			}
		};

		// The records a dictionary has under the hash of one key.
		struct Hit
		{
			std::size_t                    key        = 0;
			std::uint16_t                  dictionary = 0;
			std::span<const std::uint32_t> records;
		};

		// Every key in every dictionary, by key and then by dictionary. Each page is found through the one before (the index,
		// the list of records, the records, their texts), so each step is read for all of them at the same time.
		template <typename Kind>
		std::vector<Hit> search( const DictionarySet& set, std::span<const std::uint16_t> dictionaries, std::span<const std::uint64_t> keys )
		{
			ReadAhead pages;
			for ( const std::uint64_t key : keys )
			{
				for ( const std::uint16_t index : dictionaries )
				{
					pages.add( Kind::slot( *set[index].dictionary, key ) );
				}
			}
			pages.start();
			std::vector<Hit> hits;
			for ( std::size_t key = 0; key < keys.size(); ++key )
			{
				for ( const std::uint16_t index : dictionaries )
				{
					if ( const auto records = Kind::find( *set[index].dictionary, keys[key] ); !records.empty() )
					{
						pages.add( records );
						hits.push_back( { .key = key, .dictionary = index, .records = records } );
					}
				}
			}
			pages.start();
			for ( const bool texts : { false, true } )
			{
				for ( const Hit& hit : hits )
				{
					const auto& dictionary = *set[hit.dictionary].dictionary;
					const auto  records    = Kind::records( dictionary );
					for ( const std::uint32_t record : hit.records )
					{
						if ( record < records.size() && texts )
						{
							Kind::readAhead( pages, dictionary, records[record] );
						}
						else if ( record < records.size() )
						{
							pages.add( records.subspan( record, 1 ) );
						}
					}
				}
				pages.start();
			}
			return hits;
		}

		// How much of the text an entry matches, as it ranks: what a folded spelling left out does not count.
		std::uint32_t ranked( const TermEntry& entry ) noexcept
		{
			return entry.matched_length - entry.left_out;
		}

		// What makes one match better than another, before how common the word is.
		auto standing( const TermEntry& entry ) noexcept
		{
			return std::tuple( ranked( entry ), steps( entry ), entry.folded, entry.expression_match );
		}

		// Equally good matches go by how common they are, by one frequency list, as values of different lists do not
		// compare: the one that ranks most of them (of those, the first by priority). Lists counting occurrences rank the
		// other way round; what the list does not rank goes after what it does.
		void rankByFrequency( const DictionarySet& set, std::span<TermEntry> tied )
		{
			std::vector<std::size_t> known( set.all().size() );
			for ( const TermEntry& entry : tied )
			{
				// An entry's frequencies are grouped by dictionary.
				std::optional<std::uint16_t> previous;
				for ( const Frequency& frequency : entry.frequencies )
				{
					if ( frequency.value > 0 && frequency.dictionary != previous )
					{
						++known[frequency.dictionary];
						previous = frequency.dictionary;
					}
				}
			}
			const auto list = std::ranges::max_element( known );
			if ( list == known.end() || *list == 0 )
			{
				return;
			}
			const auto chosen      = static_cast<std::uint16_t>( list - known.begin() );
			const bool occurrences = set[chosen].dictionary->info().frequency_mode == "occurrence-based";
			for ( TermEntry& entry : tied )
			{
				for ( const Frequency& frequency : entry.frequencies )
				{
					if ( frequency.dictionary == chosen && frequency.value > 0 )
					{
						entry.frequency_rank = std::min<std::int64_t>( entry.frequency_rank, occurrences ? -std::int64_t{ frequency.value } : frequency.value );
					}
				}
			}
			// Stable: equally common ones stay in the order of their scores.
			std::ranges::stable_sort( tied, {}, &TermEntry::frequency_rank );
		}

		// How many of the code points of `source` are its first word, without an ending after an apostrophe (geht's).
		std::size_t firstWord( std::u32string_view source ) noexcept
		{
			return std::min( source.find_first_of( U"'’ʼ-‐‑" ), source.size() );
		}

	} // namespace

	std::string_view LookupResult::matchedText( std::uint32_t length ) const noexcept
	{
		return utf8::prefix( text, length );
	}

	std::string LookupResult::inflectionText( const TermEntry& entry ) const
	{
		std::string out;
		if ( language != nullptr )
		{
			for ( std::size_t i = entry.inflection_count; i-- > 0; )
			{
				if ( !out.empty() )
				{
					out.append( " « " );
				}
				out.append( language->deinflector().transformName( entry.inflections[i] ) );
			}
		}
		if ( !entry.form_of.empty() )
		{
			out.append( out.empty() ? "" : " « " ).append( entry.form_of );
		}
		return out;
	}

	std::vector<lang::RubySegment> LookupResult::headword( const TermEntry& entry ) const
	{
		const lang::Language& shown = language != nullptr ? *language : lang::languageOf( entry.expression );
		return shown.headword( entry.expression, entry.reading );
	}

	std::vector<lang::RubySegment> Translator::readings( const std::shared_ptr<const DictionarySet>& dictionaries, std::string_view text, LookupOptions options )
	{
		std::vector<lang::RubySegment> out;
		const auto                     plain = [&out]( std::string_view piece ) {
			if ( !out.empty() && out.back().reading.empty() )
			{
				out.back().text.append( piece );
			}
			else
			{
				out.push_back( { .text = std::string( piece ), .reading = {} } );
			}
		};
		options.selection = false;
		for ( std::size_t at = 0; at < text.size(); )
		{
			const std::string_view rest  = text.substr( at );
			const LookupResult     found = lookup( dictionaries, rest, options );
			// The longest entry written the way the text is, with its pieces as far as they fit: the same word spelled in
			// kana (いっしょに beside 一緒に) reads nothing here, and the longest match of all may belong to a dictionary
			// the popup does not show.
			std::vector<lang::RubySegment> pieces;
			std::size_t                    matched = 0;
			std::size_t                    fitted  = 0;
			for ( const TermEntry& entry : found.terms )
			{
				if ( entry.matched_length < matched )
				{
					continue;
				}
				const std::string_view         written = utf8::prefix( rest, entry.matched_length );
				std::vector<lang::RubySegment> theirs;
				std::size_t                    covers = 0;
				for ( const lang::RubySegment& segment : found.headword( entry ) )
				{
					if ( !written.substr( covers ).starts_with( segment.text ) )
					{
						break;
					}
					theirs.push_back( segment );
					covers += segment.text.size();
				}
				if ( covers > 0 && ( entry.matched_length > matched || covers > fitted ) )
				{
					matched = entry.matched_length;
					fitted  = covers;
					pieces  = std::move( theirs );
				}
			}
			if ( fitted == 0 )
			{
				std::size_t next = at;
				( void )utf8::decode( text, next );
				plain( text.substr( at, next - at ) );
				at = next;
				continue;
			}
			// An inflected ending, or anything else the entry does not cover, goes plain.
			const std::string_view surface = utf8::prefix( rest, matched );
			for ( const lang::RubySegment& segment : pieces )
			{
				if ( segment.reading.empty() )
				{
					plain( segment.text );
				}
				else
				{
					out.push_back( segment );
				}
			}
			if ( fitted < surface.size() )
			{
				plain( surface.substr( fitted ) );
			}
			at += surface.size();
		}
		return out;
	}

	void keepFirstDictionaries( LookupResult& result, std::size_t count )
	{
		if ( count == 0 )
		{
			return;
		}
		// Each dictionary with its longest match.
		std::vector<std::pair<std::uint32_t, std::uint16_t>> longest;
		for ( const TermEntry& entry : result.terms )
		{
			for ( const TermDefinition& definition : entry.definitions )
			{
				const auto it = std::ranges::find( longest, definition.dictionary, &std::pair<std::uint32_t, std::uint16_t>::second );
				if ( it == longest.end() )
				{
					longest.emplace_back( ranked( entry ), definition.dictionary );
				}
				else
				{
					it->first = std::max( it->first, ranked( entry ) );
				}
			}
		}
		if ( longest.size() <= count )
		{
			return;
		}
		std::ranges::sort( longest, []( const auto& a, const auto& b ) { return std::tuple( b.first, a.second ) < std::tuple( a.first, b.second ); } );
		std::vector<std::uint16_t> found;
		found.reserve( count );
		for ( std::size_t i = 0; i < count; ++i )
		{
			found.push_back( longest[i].second );
		}
		std::ranges::sort( found );
		for ( TermEntry& entry : result.terms )
		{
			std::erase_if( entry.definitions, [&]( const TermDefinition& definition ) { return !std::ranges::binary_search( found, definition.dictionary ); } );
			if ( !entry.definitions.empty() )
			{
				entry.best_dictionary = std::ranges::min( entry.definitions, {}, &TermDefinition::dictionary ).dictionary;
			}
		}
		std::erase_if( result.terms, []( const TermEntry& entry ) { return entry.definitions.empty(); } );
	}

	LookupResult Translator::lookup( std::shared_ptr<const DictionarySet> dictionaries, std::string_view text, const LookupOptions& options )
	{
		const auto started = std::chrono::steady_clock::now();

		const lang::Language& language = lang::languageOf( text, options.language, options.languages );
		LookupResult          result;
		result.dictionaries = std::move( dictionaries );
		result.language     = &language;

		// A word in Latin letters is looked up whole however long, but for what was selected of it.
		const std::size_t longest = language.latin() && !options.selection ? std::max<std::size_t>( options.max_length, 64 ) : options.max_length;
		std::u32string    source;
		for ( const char32_t c : utf8::codepoints( text ) )
		{
			if ( source.size() >= longest || !language.isLookupCharacter( c ) )
			{
				break;
			}
			source.push_back( c );
		}
		result.text     = utf8::fromUtf32( source );
		result.selected = options.selection ? static_cast<std::uint32_t>( source.size() ) : 0;
		if ( source.empty() || !result.dictionaries || result.dictionaries->empty() )
		{
			result.elapsed = std::chrono::steady_clock::now() - started;
			return result;
		}

		variants_.clear();
		matches_.clear();
		searched_.clear();
		followed_.clear();
		// Dictionaries of other languages are not searched: a Japanese one has nothing to say of Russian text (but for
		// a stray entry, Москва read もすくわ), and each search can cost a read from the disk.
		const auto readers = [&]( std::span<const std::uint16_t> all, std::vector<std::uint16_t>& out ) {
			out.clear();
			std::ranges::copy_if( all, std::back_inserter( out ), [&]( std::uint16_t index ) { return result.dictionaries->reads( index, language, source.front(), options.languages ); } );
		};
		readers( result.dictionaries->withTerms(), term_dictionaries_ );
		readers( result.dictionaries->withMeta(), meta_dictionaries_ );
		language.variants( source, variants_ );
		for ( const lang::TextVariant& variant : variants_ )
		{
			collect( *result.dictionaries, variant, language.deinflector() );
		}
		if ( language.latin() )
		{
			keepWholeWords( firstWord( source ) );
		}

		group( result );
		keepFirstDictionaries( result, options.max_dictionaries );

		if ( options.search_kanji )
		{
			const char32_t first = source.front();
			for ( const std::uint16_t index : result.dictionaries->withKanji() )
			{
				if ( const auto* record = ( *result.dictionaries )[index].dictionary->findKanji( first ) )
				{
					result.kanji.push_back( { .dictionary = index, .record = record } );
				}
			}
		}

		std::ranges::stable_sort( result.terms, []( const TermEntry& a, const TermEntry& b ) {
			return std::tuple( ranked( b ), steps( a ), a.folded, !a.expression_match, b.score, a.best_dictionary ) < std::tuple( ranked( a ), steps( b ), b.folded, !b.expression_match, a.score, b.best_dictionary );
		} );
		if ( result.terms.size() > options.max_results )
		{
			// Those as good a match as the last shown stay for now: frequency may move one of them up.
			const auto shown = options.max_results == 0 ? result.terms.begin() : std::find_if( result.terms.begin() + static_cast<std::ptrdiff_t>( options.max_results ), result.terms.end(), [&]( const TermEntry& entry ) {
				return standing( entry ) != standing( result.terms[options.max_results - 1] );
			} );
			result.terms.erase( shown, result.terms.end() );
		}
		attachMeta( result );
		// A dictionary's own score says less of how common a word is than frequency lists do (行って is 行く far more
		// often than 行う, whose JMdict score is higher).
		for ( auto run = result.terms.begin(); run != result.terms.end(); )
		{
			const auto end = std::find_if( run, result.terms.end(), [&]( const TermEntry& entry ) { return standing( entry ) != standing( *run ); } );
			rankByFrequency( *result.dictionaries, std::span( run, end ) );
			run = end;
		}
		if ( result.terms.size() > options.max_results )
		{
			result.terms.resize( options.max_results );
		}
		// What the first word matched: a folded one ranked after it may span more of the text (沖 over おーき of おーきい).
		result.matched_length = result.terms.empty() ? 0 : result.terms.front().matched_length;

		result.elapsed = std::chrono::steady_clock::now() - started;
		return result;
	}

	// In Latin letters the start of a word is mostly another word (In of Inventar). Only for a compound no dictionary has
	// is it of use: the longest first part that is a word itself, not a form of one (Speicher of Speicherstand). What is
	// spelled otherwise only counts when nothing is spelled as written.
	void Translator::keepWholeWords( std::size_t word )
	{
		if ( std::ranges::any_of( matches_, [word]( const Match& match ) { return match.length >= word; } ) )
		{
			std::erase_if( matches_, [word]( const Match& match ) { return match.length < word; } );
		}
		else
		{
			std::erase_if( matches_, [word]( const Match& match ) {
				return !match.form_of.empty() || match.unresolved || match.length < 4 || match.length * 3 < word || match.length + 3 > word;
			} );
			const std::uint32_t longest = matches_.empty() ? 0 : std::ranges::max( matches_, {}, &Match::length ).length;
			std::erase_if( matches_, [longest]( const Match& match ) { return match.length < longest; } );
		}
		if ( std::ranges::any_of( matches_, []( const Match& match ) { return !match.folded && !match.unresolved; } ) )
		{
			std::erase_if( matches_, []( const Match& match ) { return match.folded; } );
		}
	}

	void Translator::collect( const DictionarySet& set, const lang::TextVariant& variant, const lang::Deinflector& deinflector )
	{
		candidates_.clear();
		std::vector<std::uint64_t> keys;
		// Longest prefix first, so a candidate reached from several prefixes keeps the longest source span.
		for ( std::size_t k = variant.offsets.size() - 1; k > 0; --k )
		{
			deinflector.deinflect( std::string_view( variant.text.data(), variant.offsets[k] ), deinflections_ );
			for ( lang::Deinflection& form : deinflections_ )
			{
				if ( searched_.insert( hash64( form.text, form.conditions ) ).second )
				{
					keys.push_back( dict::format::indexHash( form.text ) );
					candidates_.push_back( { .form = std::move( form ), .prefix = k } );
				}
			}
		}

		for ( const Hit& hit : search<Terms>( set, term_dictionaries_, keys ) )
		{
			const auto& [candidate, k]         = candidates_[hit.key];
			const std::uint32_t     length     = variant.source_length[k];
			const dict::Dictionary& dictionary = *set[hit.dictionary].dictionary;
			const auto              terms      = dictionary.terms();
			for ( const std::uint32_t term_index : hit.records )
			{
				if ( term_index >= terms.size() )
				{
					continue;
				}
				// Terms are also found under their search key (ёлка as елка).
				const auto& term       = terms[term_index];
				const auto  spelling   = dictionary.string( term.expression );
				bool        expression = spelling == candidate.text;
				bool        folded     = false;
				if ( !expression && dictionary.string( term.reading ) != candidate.text )
				{
					expression = dict::matchesSearchKey( spelling, candidate.text );
					if ( !expression && !dict::matchesSearchKey( dictionary.string( term.reading ), candidate.text ) )
					{
						continue;
					}
					folded = true;
				}
				if ( candidate.conditions != 0 && ( term.rules & candidate.conditions ) == 0 )
				{
					continue;
				}
				Match match{
					.dictionary   = hit.dictionary,
					.term         = term_index,
					.length       = length,
					.expression   = expression,
					.chain_length = candidate.length,
					.chain        = candidate.chain,
					.form_of      = {},
					.folded       = folded || variant.folded,
					.unresolved   = false,
					.left_out     = variant.ranked_length.empty() ? 0 : length - variant.ranked_length[k],
				};
				if ( !addFormsOf( set, dictionary, term, match ) )
				{
					matches_.push_back( std::move( match ) );
				}
			}
		}
	}

	// A form-of entry stands for the entries of the word it is a form of, in every dictionary: the dictionary listing
	// forms serves the others too. It is kept itself (last) only when no dictionary has that word.
	bool Translator::addFormsOf( const DictionarySet& set, const dict::Dictionary& dictionary, const TermRecord& term, const Match& match, int depth )
	{
		if ( !isFormOf( dictionary, term ) )
		{
			return false;
		}
		bool found = false;
		for ( const FormOf& form : formsOf( dictionary, term ) )
		{
			// What an earlier form-of entry said comes last: present active participle « genitive singular.
			const std::string description = form.description.empty() ? std::string( "inflected form" ) : form.description;
			const std::string path        = match.form_of.empty() ? description : description + " « " + match.form_of;
			// The word may be written with stress marks (кни́га); its entries are found through their search key. Its own
			// entries are what it stands for; only a word with none is followed further, as a form of yet another word.
			const std::string                                    key = dict::searchKey( form.lemma );
			std::vector<std::pair<std::uint16_t, std::uint32_t>> forms_of_it;
			bool                                                 own = false;
			for ( const std::uint16_t index : term_dictionaries_ )
			{
				const dict::Dictionary& other       = *set[index].dictionary;
				const auto              terms       = other.terms();
				auto                    found_terms = other.findTerms( key.empty() ? std::string_view( form.lemma ) : std::string_view( key ) );
				// A dictionary imported before the language that folds these letters has them only as they are written.
				if ( found_terms.empty() )
				{
					found_terms = other.findTerms( form.lemma );
				}
				for ( const std::uint32_t term_index : found_terms )
				{
					if ( term_index >= terms.size() )
					{
						continue;
					}
					const auto& entry      = terms[term_index];
					const auto  expression = other.string( entry.expression );
					if ( expression != form.lemma && !dict::onlyAddsStress( form.lemma, expression ) )
					{
						continue;
					}
					if ( isFormOf( other, entry ) )
					{
						forms_of_it.emplace_back( index, term_index );
						continue;
					}
					Match resolved      = match;
					resolved.dictionary = index;
					resolved.term       = term_index;
					resolved.expression = true;
					resolved.form_of    = path;
					matches_.push_back( std::move( resolved ) );
					own = true;
				}
			}
			found = found || own;
			if ( own || depth + 1 >= max_form_depth )
			{
				continue;
			}
			// Pronoun tables make every form a form of every lemma: an entry is expanded once per route, for a few routes.
			for ( const auto& [index, term_index] : forms_of_it )
			{
				Followed& followed = followed_[{ index, term_index, depth, match.length, match.folded, match.chain_length, match.chain }];
				if ( followed.paths.size() < max_form_routes && std::ranges::find( followed.paths, path ) == followed.paths.end() )
				{
					followed.paths.push_back( path );
					const dict::Dictionary& other = *set[index].dictionary;
					Match                   next  = match;
					next.form_of                  = path;
					const bool walked             = addFormsOf( set, other, other.terms()[term_index], next, depth + 1 );
					followed.found                = followed.found || walked;
				}
				found = found || followed.found;
			}
		}
		if ( !found && depth == 0 )
		{
			Match unresolved      = match;
			unresolved.unresolved = true;
			matches_.push_back( std::move( unresolved ) );
			found = true;
		}
		return found;
	}

	void Translator::group( LookupResult& result )
	{
		groups_.clear();
		seen_terms_.clear();
		const DictionarySet& set = *result.dictionaries;

		// An entry reached several ways keeps its best match: the longest, then the one with the fewest steps, what a
		// dictionary says of the form rather than a rule, and the spelling as written. Matches arrive longest first and
		// with the fewest rules first, so only form-of entries and folded spellings need sorting.
		if ( std::ranges::any_of( matches_, []( const Match& m ) { return !m.form_of.empty() || m.folded || m.unresolved; } ) )
		{
			std::ranges::stable_sort( matches_, []( const Match& a, const Match& b ) {
				return std::tuple( b.ranked(), a.steps(), a.chain_length, a.folded, !a.expression ) < std::tuple( a.ranked(), b.steps(), b.chain_length, b.folded, !b.expression );
			} );
		}

		for ( Match& match : matches_ )
		{
			const dict::Dictionary& dictionary = *set[match.dictionary].dictionary;
			const auto&             term       = dictionary.terms()[match.term];
			const auto              expression = dictionary.string( term.expression );
			const auto              reading    = dictionary.string( term.reading );
			const std::uint64_t     key        = hash64( reading, hash64( expression ) );

			if ( !seen_terms_.insert( ( std::uint64_t{ match.dictionary } << 32U ) | match.term ).second )
			{
				// Reached again as well: dictionaries list a form under several entries (книги: genitive singular, and
				// nominative plural), and all they say of it is kept.
				if ( const auto it = groups_.find( key ); it != groups_.end() && !match.form_of.empty() )
				{
					TermEntry& entry = result.terms[it->second];
					if ( entry.expression == expression && entry.reading == reading && entry.matched_length == match.length && steps( entry ) == match.steps() && entry.form_of.size() < enough_form_text )
					{
						addForms( entry.form_of, match.form_of );
					}
				}
				continue;
			}

			auto [it, inserted] = groups_.try_emplace( key, result.terms.size() );
			if ( !inserted && ( result.terms[it->second].expression != expression || result.terms[it->second].reading != reading ) )
			{
				// 64-bit collision between two different spellings: keep them apart with a linear fallback.
				const auto same = std::ranges::find_if( result.terms, [&]( const TermEntry& e ) { return e.expression == expression && e.reading == reading; } );
				it->second      = same != result.terms.end() ? static_cast<std::size_t>( same - result.terms.begin() ) : result.terms.size();
				inserted        = same == result.terms.end();
			}
			if ( inserted )
			{
				result.terms.push_back( { .expression = expression, .reading = reading, .best_dictionary = match.dictionary } );
			}

			TermEntry& entry   = result.terms[it->second];
			const bool longer  = match.ranked() > ranked( entry );
			const bool simpler = match.ranked() == ranked( entry ) && match.steps() < steps( entry );
			if ( inserted || longer || simpler )
			{
				entry.matched_length   = match.length;
				entry.left_out         = match.left_out;
				entry.inflection_count = match.chain_length;
				entry.inflections      = match.chain;
				entry.expression_match = match.expression;
				entry.form_of          = std::move( match.form_of );
				entry.folded           = match.folded;
				entry.unresolved       = match.unresolved;
			}
			entry.score           = inserted ? term.score : std::max( entry.score, term.score );
			entry.best_dictionary = std::min( entry.best_dictionary, match.dictionary );
			entry.definitions.push_back( { .dictionary = match.dictionary, .term = match.term } );
		}

		for ( TermEntry& entry : result.terms )
		{
			std::ranges::stable_sort( entry.definitions, {}, &TermDefinition::dictionary );
		}
	}

	void Translator::attachMeta( LookupResult& result ) const
	{
		using dict::format::MetaKind;
		const DictionarySet& set = *result.dictionaries;

		std::vector<std::uint64_t> keys;
		keys.reserve( result.terms.size() );
		std::ranges::transform( result.terms, std::back_inserter( keys ), &dict::format::indexHash, &TermEntry::expression );
		for ( const Hit& hit : search<Meta>( set, meta_dictionaries_, keys ) )
		{
			TermEntry&              entry      = result.terms[hit.key];
			const dict::Dictionary& dictionary = *set[hit.dictionary].dictionary;
			const auto              meta       = dictionary.meta();
			for ( const std::uint32_t meta_index : hit.records )
			{
				if ( meta_index >= meta.size() )
				{
					continue;
				}
				const auto& record  = meta[meta_index];
				const auto  reading = dictionary.string( record.reading );
				if ( dictionary.string( record.expression ) != entry.expression || ( !reading.empty() && reading != entry.reading ) )
				{
					continue;
				}
				if ( record.kind == MetaKind::Frequency )
				{
					entry.frequencies.push_back( { .dictionary = hit.dictionary, .value = record.value, .display = dictionary.string( record.display ) } );
				}
				else if ( record.kind == MetaKind::Pitch && !reading.empty() )
				{
					entry.pitches.push_back( { .dictionary = hit.dictionary, .position = record.value, .pattern = dictionary.string( record.display ) } );
				}
			}
		}

		for ( KanjiEntry& entry : result.kanji )
		{
			const auto character = ( *result.dictionaries )[entry.dictionary].dictionary->string( entry.record->character );
			for ( const std::uint16_t index : meta_dictionaries_ )
			{
				const dict::Dictionary& dictionary = *set[index].dictionary;
				const auto              meta       = dictionary.meta();
				for ( const std::uint32_t meta_index : dictionary.findMeta( character ) )
				{
					if ( meta_index >= meta.size() )
					{
						continue;
					}
					const auto& record = meta[meta_index];
					if ( record.kind == MetaKind::KanjiFrequency && dictionary.string( record.expression ) == character )
					{
						entry.frequencies.push_back( { .dictionary = index, .value = record.value, .display = dictionary.string( record.display ) } );
					}
				}
			}
		}
	}

} // namespace lexiglance::lookup
