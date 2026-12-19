#include <lexiglance/translate/Tokenizer.h>

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Utf8.h>

#include <algorithm>
#include <array>
#include <bit>
#include <limits>

namespace lexiglance::translate
{

	namespace
	{

		constexpr std::string_view word_mark = "▁";

		// In a cut: a character no piece covers.
		constexpr std::int64_t no_piece = -2;

		// Unicode's White_Space characters, where the text is split into words.
		bool isWhitespace( char32_t c ) noexcept
		{
			return ( c >= 0x09 && c <= 0x0D ) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 || ( c >= 0x2000 && c <= 0x200A ) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F ||
			       c == 0x3000;
		}

		void replaceAll( std::string& text, std::string_view from, std::string_view to )
		{
			for ( std::size_t at = text.find( from ); at != std::string::npos; at = text.find( from, at + to.size() ) )
			{
				text.replace( at, from.size(), to );
			}
		}

		// A field of a protobuf message (SentencePiece's model file is one): its number, and its value as a number or as
		// the bytes of a string or of a message within.
		struct Field
		{
			std::uint64_t    number = 0;
			std::uint64_t    value  = 0;
			std::string_view bytes;
		};

		bool readVarint( std::string_view data, std::size_t& at, std::uint64_t& value )
		{
			value = 0;
			for ( unsigned shift = 0; shift < 64 && at < data.size(); shift += 7 )
			{
				const auto byte = static_cast<unsigned char>( data[at++] );
				value |= static_cast<std::uint64_t>( byte & 0x7FU ) << shift;
				if ( ( byte & 0x80U ) == 0 )
				{
					return true;
				}
			}
			return false;
		}

		std::uint32_t littleEndian( std::string_view four )
		{
			std::uint32_t value = 0;
			for ( std::size_t i = 0; i < 4; ++i )
			{
				value |= static_cast<std::uint32_t>( static_cast<unsigned char>( four[i] ) ) << ( 8U * i );
			}
			return value;
		}

		// Reads the field at `at` and moves past it; false at the end of the message or where it is damaged.
		bool readField( std::string_view data, std::size_t& at, Field& field )
		{
			std::uint64_t key = 0;
			if ( !readVarint( data, at, key ) )
			{
				return false;
			}
			field           = { .number = key >> 3U };
			const auto left = data.size() - at;
			switch ( key & 7U )
			{
				case 0:
					return readVarint( data, at, field.value );
				case 1:
					at += 8;
					return left >= 8;
				case 2:
				{
					std::uint64_t length = 0;
					if ( !readVarint( data, at, length ) || length > data.size() - at )
					{
						return false;
					}
					field.bytes = data.substr( at, static_cast<std::size_t>( length ) );
					at += static_cast<std::size_t>( length );
					return true;
				}
				case 5:
					if ( left < 4 )
					{
						return false;
					}
					field.value = littleEndian( data.substr( at, 4 ) );
					at += 4;
					return true;
				default:
					return false;
			}
		}

	} // namespace

	Result<Tokenizer> Tokenizer::parse( std::string json, std::string_view source_model )
	{
		auto document = json::Document::parse( std::move( json ) );
		if ( !document )
		{
			return std::unexpected( document.error() );
		}
		const json::Value& root  = document->root();
		const json::Value& model = root["model"];
		if ( model["type"].asString() != "Unigram" )
		{
			return fail( "the tokenizer is not a unigram model, the only kind supported (OPUS-MT's)" );
		}

		Tokenizer          tokenizer;
		std::vector<float> scores;
		for ( const json::Value& entry : model["vocab"].items() )
		{
			tokenizer.pieces_.emplace_back( entry[0].asString() );
			scores.push_back( static_cast<float>( entry[1].asDouble() ) );
		}
		const std::size_t size = tokenizer.pieces_.size();
		if ( size == 0 )
		{
			return fail( "the tokenizer has no vocabulary" );
		}
		tokenizer.special_.assign( size, false );
		for ( const json::Value& added : root["added_tokens"].items() )
		{
			const auto id = added["id"].asInt( -1 );
			if ( id >= 0 && std::cmp_less( id, size ) && added["special"].asBool() )
			{
				tokenizer.special_[static_cast<std::size_t>( id )] = true;
			}
		}

		// Found by name: OPUS-MT's converted files give an unk_id that points at another piece.
		const auto named = [&]( std::string_view piece ) -> std::int64_t {
			const auto it = std::ranges::find( tokenizer.pieces_, piece );
			return it == tokenizer.pieces_.end() ? -1 : static_cast<std::int64_t>( it - tokenizer.pieces_.begin() );
		};
		tokenizer.unknown_ = named( "<unk>" );
		if ( tokenizer.unknown_ < 0 )
		{
			tokenizer.unknown_ = model["unk_id"].asInt( 0 );
		}
		tokenizer.eos_ = named( "</s>" );
		if ( tokenizer.eos_ < 0 )
		{
			return fail( "the tokenizer has no end of sequence (</s>)" );
		}

		// Special tokens are never matched in the text ("</s>" written out is just letters).
		for ( std::size_t id = 0; id < size; ++id )
		{
			if ( !tokenizer.special_[id] && !tokenizer.pieces_[id].empty() )
			{
				tokenizer.cut_.try_emplace( tokenizer.pieces_[id], Piece{ .id = static_cast<std::int64_t>( id ), .score = scores[id] } );
			}
		}
		if ( !source_model.empty() && !tokenizer.readSourceModel( source_model ) )
		{
			return fail( "source.spm is not a SentencePiece model" );
		}
		float lowest = 0.0F;
		for ( const auto& [piece, cut] : tokenizer.cut_ )
		{
			tokenizer.longest_ = std::max( tokenizer.longest_, piece.size() );
			lowest             = std::min( lowest, cut.score );
		}
		tokenizer.unknown_score_ = lowest - 10.0F;
		return tokenizer;
	}

	bool Tokenizer::readSourceModel( std::string_view model )
	{
		// The model's own pieces take the place of tokenizer.json's, with the ids those have there: a piece of the
		// language written is not one the text read is cut into.
		std::unordered_map<std::string, Piece, Hash, std::equal_to<>> own;
		std::string_view                                              rules;
		Field                                                         field;
		std::size_t                                                   at = 0;
		while ( at < model.size() )
		{
			if ( !readField( model, at, field ) )
			{
				return false;
			}
			if ( field.number == 1 )
			{
				// A piece: its text, its score, and what kind it is (1, or left out: an ordinary one).
				std::string_view text;
				float            score = 0.0F;
				std::uint64_t    kind  = 1;
				Field            part;
				for ( std::size_t in = 0; in < field.bytes.size(); )
				{
					if ( !readField( field.bytes, in, part ) )
					{
						return false;
					}
					if ( part.number == 1 )
					{
						text = part.bytes;
					}
					else if ( part.number == 2 )
					{
						score = std::bit_cast<float>( static_cast<std::uint32_t>( part.value ) );
					}
					else if ( part.number == 3 )
					{
						kind = part.value;
					}
				}
				if ( kind == 1 && !text.empty() )
				{
					const auto known = cut_.find( text );
					own.try_emplace( std::string( text ), Piece{ .id = known != cut_.end() ? known->second.id : unknown_, .score = score } );
				}
			}
			else if ( field.number == 3 )
			{
				// How the text is normalised: the rules compiled into a trie, as bytes.
				Field part;
				for ( std::size_t in = 0; in < field.bytes.size(); )
				{
					if ( !readField( field.bytes, in, part ) )
					{
						return false;
					}
					if ( part.number == 2 )
					{
						rules = part.bytes;
					}
				}
			}
		}
		if ( own.empty() )
		{
			return false;
		}
		cut_    = std::move( own );
		source_ = true;
		// The trie's size in bytes, the trie (32-bit units), then the replacements.
		if ( rules.size() >= 4 )
		{
			const std::size_t size = littleEndian( rules );
			if ( size % 4 != 0 || size > rules.size() - 4 )
			{
				return false;
			}
			rules_.reserve( size / 4 );
			for ( std::size_t unit = 0; unit < size; unit += 4 )
			{
				rules_.push_back( littleEndian( rules.substr( 4 + unit, 4 ) ) );
			}
			replacements_.assign( rules.substr( 4 + size ) );
		}
		return true;
	}

	std::string Tokenizer::normalized( std::string_view text ) const
	{
		std::string out;
		out.reserve( text.size() );
		if ( rules_.empty() )
		{
			// Full-width letters, digits and marks as ASCII, and … as three dots: tokenizer.json has no rule for them, and
			// Japanese ends its questions with ？.
			for ( std::size_t at = 0; at < text.size(); )
			{
				const std::size_t from = at;
				const char32_t    c    = utf8::decode( text, at );
				if ( c >= 0xFF01 && c <= 0xFF5E )
				{
					out.push_back( static_cast<char>( c - 0xFEE0 ) );
				}
				else if ( c == 0x2026 )
				{
					out.append( "..." );
				}
				else
				{
					out.append( text.substr( from, at - from ) );
				}
			}
			return out;
		}
		// SentencePiece's double array: a unit holds the byte it is reached by, where its children are and whether a
		// rule ends there; the unit after a rule's end holds where its replacement begins.
		const auto offset = []( std::uint32_t unit ) { return static_cast<std::size_t>( unit >> 10U ) << ( ( unit & ( 1U << 9U ) ) >> 6U ); };
		for ( std::size_t at = 0; at < text.size(); )
		{
			// The longest rule the text begins with here.
			std::size_t length      = 0;
			std::size_t replacement = 0;
			std::size_t node        = offset( rules_.front() );
			for ( std::size_t i = at; i < text.size(); ++i )
			{
				const auto byte = static_cast<unsigned char>( text[i] );
				node ^= byte;
				if ( byte == 0 || node >= rules_.size() || ( rules_[node] & ( ( 1U << 31U ) | 0xFFU ) ) != byte )
				{
					break;
				}
				const std::uint32_t unit = rules_[node];
				node ^= offset( unit );
				if ( ( ( unit >> 8U ) & 1U ) != 0 && node < rules_.size() )
				{
					length      = i + 1 - at;
					replacement = rules_[node] & ( ( 1U << 31U ) - 1U );
				}
			}
			if ( length > 0 && replacement < replacements_.size() )
			{
				out.append( replacements_.c_str() + replacement );
				at += length;
				continue;
			}
			const std::size_t from = at;
			( void )utf8::decode( text, at );
			out.append( text.substr( from, at - from ) );
		}
		return out;
	}

	std::vector<std::int64_t> Tokenizer::encode( std::string_view text ) const
	{
		const std::string         normal = normalized( text );
		std::vector<std::int64_t> ids;
		std::string               word;
		std::size_t               at = 0;
		while ( at < normal.size() )
		{
			std::size_t next = at;
			if ( isWhitespace( utf8::decode( normal, next ) ) )
			{
				at = next;
				continue;
			}
			std::size_t end = at;
			for ( std::size_t probe = at; probe < normal.size() && !isWhitespace( utf8::decode( normal, probe ) ); )
			{
				end = probe;
			}
			word.assign( word_mark ).append( std::string_view( normal ).substr( at, end - at ) );
			encodeWord( word, ids );
			at = end;
		}
		ids.push_back( eos_ );
		return ids;
	}

	void Tokenizer::encodeWord( std::string_view word, std::vector<std::int64_t>& out ) const
	{
		// Viterbi over the character boundaries: the best score of a cut up to each, and the piece it ends with.
		const std::size_t         n = word.size();
		std::vector<float>        best( n + 1, -std::numeric_limits<float>::infinity() );
		std::vector<std::int64_t> piece( n + 1, -1 );
		std::vector<std::size_t>  from( n + 1, 0 );
		best[0] = 0.0F;
		for ( std::size_t i = 0; i < n; )
		{
			std::size_t character = i;
			( void )utf8::decode( word, character );
			if ( best[i] == -std::numeric_limits<float>::infinity() )
			{
				i = character;
				continue;
			}
			bool covered = false;
			for ( std::size_t j = i; j < n && j - i < longest_; )
			{
				( void )utf8::decode( word, j );
				if ( const auto it = cut_.find( word.substr( i, j - i ) ); it != cut_.end() )
				{
					const float score = best[i] + it->second.score;
					if ( score > best[j] )
					{
						best[j]  = score;
						piece[j] = it->second.id;
						from[j]  = i;
					}
					covered = covered || j == character;
				}
			}
			// A character no piece covers on its own is unknown.
			if ( !covered && best[i] + unknown_score_ > best[character] )
			{
				best[character]  = best[i] + unknown_score_;
				piece[character] = no_piece;
				from[character]  = i;
			}
			i = character;
		}

		std::vector<std::int64_t> reversed;
		for ( std::size_t at = n; at > 0; )
		{
			std::size_t begin = from[at];
			if ( piece[at] != no_piece )
			{
				reversed.push_back( piece[at] );
				at = begin;
				continue;
			}
			// Unknown characters in a row are one unknown piece.
			while ( begin > 0 && piece[begin] == no_piece )
			{
				begin = from[begin];
			}
			reversed.push_back( unknownPiece( word.substr( begin, at - begin ) ) );
			at = begin;
		}
		out.insert( out.end(), reversed.rbegin(), reversed.rend() );
	}

	std::int64_t Tokenizer::unknownPiece( std::string_view run ) const
	{
		// Hugging Face looks up what the source model does not know in the whole vocabulary, where the language written
		// may have it: an emoji, a letter of another script. The model was trained on those ids.
		const auto it = source_ ? std::ranges::find( pieces_, run ) : pieces_.end();
		return it == pieces_.end() || special_[static_cast<std::size_t>( it - pieces_.begin() )] ? unknown_ : it - pieces_.begin();
	}

	std::string Tokenizer::decode( std::span<const std::int64_t> ids ) const
	{
		std::string text;
		for ( const std::int64_t id : ids )
		{
			if ( id < 0 || std::cmp_greater_equal( id, pieces_.size() ) || special_[static_cast<std::size_t>( id )] || id == unknown_ || id == eos_ )
			{
				continue;
			}
			text.append( pieces_[static_cast<std::size_t>( id )] );
		}
		replaceAll( text, word_mark, " " );
		// English spacing, as Hugging Face's clean_up_tokenization_spaces leaves it.
		static constexpr std::array<std::pair<std::string_view, std::string_view>, 10> cleanups{
			{ { " .", "." }, { " ?", "?" }, { " !", "!" }, { " ,", "," }, { " ' ", "'" }, { " n't", "n't" }, { " 'm", "'m" }, { " 's", "'s" }, { " 've", "'ve" }, { " 're", "'re" } }
		};
		for ( const auto& [from, to] : cleanups )
		{
			replaceAll( text, from, to );
		}
		const auto first = text.find_first_not_of( ' ' );
		const auto last  = text.find_last_not_of( ' ' );
		return first == std::string::npos ? std::string() : text.substr( first, last - first + 1 );
	}

} // namespace lexiglance::translate
