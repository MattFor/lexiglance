#ifndef LEXIGLANCE_TRANSLATE_TOKENIZER_H
#define LEXIGLANCE_TRANSLATE_TOKENIZER_H

#include <lexiglance/core/Error.h>

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lexiglance::translate
{

	// SentencePiece's unigram model as a Hugging Face tokenizer.json describes it (OPUS-MT's): the text is split at
	// whitespace, each word gets ▁ in front and is cut into the pieces whose scores add up highest. Ids are the model's.
	//
	// tokenizer.json lists the pieces of the language read and of the one written as one vocabulary, and leaves out
	// how the text is normalised. With the source language's own SentencePiece model (source.spm) the text is cut as
	// the translation model was trained on it: with that language's pieces only, after its normalisation (？ is ?).
	class Tokenizer
	{
	public:
		// From the text of a tokenizer.json and, when there is one, the bytes of the source.spm beside it.
		[[nodiscard]] static Result<Tokenizer> parse( std::string json, std::string_view source_model = {} );

		// The ids of the text's pieces, the end of the sequence after them.
		[[nodiscard]] std::vector<std::int64_t> encode( std::string_view text ) const;

		// The text of generated ids, without the special ones (end of sequence, padding, unknown).
		[[nodiscard]] std::string decode( std::span<const std::int64_t> ids ) const;

		[[nodiscard]] std::int64_t endOfSequence() const noexcept
		{
			return eos_;
		}

		[[nodiscard]] std::size_t size() const noexcept
		{
			return pieces_.size();
		}

	private:
		struct Hash
		{
			using is_transparent = void;

			[[nodiscard]] std::size_t operator()( std::string_view text ) const noexcept
			{
				return std::hash<std::string_view>{}( text );
			}
		};

		// A piece the text is cut into: the model's id for it, and what it adds to a cut's score.
		struct Piece
		{
			std::int64_t id    = 0;
			float        score = 0.0F;
		};

		// The ids of one word (▁ and its letters), by the best-scoring cut.
		void encodeWord( std::string_view word, std::vector<std::int64_t>& out ) const;
		// The id of a run of characters no piece covers.
		[[nodiscard]] std::int64_t unknownPiece( std::string_view run ) const;
		// The source model's pieces and its normalisation; false when its bytes are not a SentencePiece model.
		[[nodiscard]] bool readSourceModel( std::string_view model );
		// The text as the pieces were made from it: by the source model's rules, or with full-width forms as ASCII.
		[[nodiscard]] std::string normalized( std::string_view text ) const;

		std::vector<std::string>                                      pieces_;
		std::vector<bool>                                             special_;
		std::unordered_map<std::string, Piece, Hash, std::equal_to<>> cut_;
		// The source model's normalisation: a trie of what to replace (a double array, as SentencePiece compiles it) and
		// the replacements, each ending with a NUL. Empty without a source model.
		std::vector<std::uint32_t> rules_;
		std::string                replacements_;
		// The pieces are the source model's own.
		bool source_ = false;
		// The longest piece in bytes: no cut needs to look further.
		std::size_t  longest_ = 0;
		std::int64_t unknown_ = 0;
		std::int64_t eos_     = 0;
		// What a character no piece covers costs, below every piece (as SentencePiece does it).
		float unknown_score_ = -100.0F;
	};

} // namespace lexiglance::translate

#endif // LEXIGLANCE_TRANSLATE_TOKENIZER_H
