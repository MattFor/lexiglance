#ifndef LEXIGLANCE_OCR_PADDLE_H
#define LEXIGLANCE_OCR_PADDLE_H

#include <lexiglance/core/Error.h>
#include <lexiglance/core/Text.h>
#include <lexiglance/language/Language.h>
#include <lexiglance/ocr/Onnx.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lexiglance::ocr
{

	// RGB pixels, row by row.
	struct Image
	{
		int                       width  = 0;
		int                       height = 0;
		std::vector<std::uint8_t> rgb;
	};

	struct Box
	{
		int   x      = 0;
		int   y      = 0;
		int   width  = 0;
		int   height = 0;
		float score  = 0.0F;
		// The detected text itself, before the margin recognition needs.
		int inner_x      = 0;
		int inner_y      = 0;
		int inner_width  = 0;
		int inner_height = 0;
	};

	// A recognised character and its extent along the line, in image coordinates.
	struct Character
	{
		std::string text;
		float       confidence = 0.0F;
		float       from       = 0.0F;
		float       to         = 0.0F;
	};

	struct TextLine
	{
		Box                    box;
		bool                   vertical = false;
		std::vector<Character> characters;
	};

	struct Decoded
	{
		std::string text;
		float       confidence = 0.0F;
		int         first      = 0;
		int         last       = 0;
	};

	// DB post-processing of a text probability map: connected regions above `threshold` whose mean probability reaches
	// `box_threshold`, enlarged by the unclip ratio. Coordinates are those of the map.
	[[nodiscard]] std::vector<Box> textBoxes( std::span<const float> map, int width, int height, float threshold = 0.3F, float box_threshold = 0.5F, double unclip = 1.6 );

	// The box grown over the small marks that follow its text: the detector passes over what has so little ink, as the
	// last two of 「うん、、、」 have.
	[[nodiscard]] Box withMarks( const Image& image, Box box );

	// CTC greedy decoding of per step class probabilities (class 0 is the blank, the last one a space).
	[[nodiscard]] std::vector<Decoded> decodeCtc( std::span<const float> probabilities, int steps, int classes, std::span<const std::string> dictionary );

	// A recogniser's characters, one to a line, as its metadata or the .txt beside it lists them.
	[[nodiscard]] std::vector<std::string> characterList( std::string_view text );

	// What a reading is worth among those of other recognisers: its letters in the scripts of `languages` (those its
	// recogniser is for), each as sure as it was read, and all its characters after that. A recogniser shown a script it
	// does not know leaves most of the line out and is sure of the little it writes (a Russian line read as « .»), or
	// spells the line in look-alikes of its own letters (Сохранить as CoxpaHuTb): the mean of its confidences rewards
	// both. Letters of the `latin` languages count too beside two that tell one of `languages`: every recogniser reads
	// them, and "Steam 또 안 되네" is not German. One may be a misreading (왜? as ΩH?).
	[[nodiscard]] std::pair<float, float> readingWorth( const TextLine& line, std::span<const lang::Language* const> languages, std::span<const lang::Language* const> latin = {} );

	// Whether a reading is sure and all in the scripts of `languages`, so that no other recogniser can read the line
	// better and none need try. Not for a letter or three, which a letter of another script can pass for (a syllable of
	// Hangul read as a kanji).
	[[nodiscard]] bool readSurely( const TextLine& line, std::span<const lang::Language* const> languages );

	// Where the message of a chat line begins, as an index into its characters, when a label of Latin letters, digits or
	// a channel's mark comes first ("[ALL] nick: "); 0 when it has none.
	[[nodiscard]] std::size_t messageStart( const TextLine& line );

	// Takes in the message of `line` (from character `first` on) as read again on its own (`again`): its words in the
	// letters of `languages` where the line had fewer of them, letter for letter (всем for Bcem, б for 6). A word only of
	// letters drawn like Latin ones (а, о, р) stays as the line had it: eco is not есо. Nothing when the two have
	// different words.
	void takeWords( TextLine& line, std::size_t first, const TextLine& again, std::span<const lang::Language* const> languages );

	// PaddleOCR (PP-OCR) text detection and recognition. Not thread-safe.
	class PaddleOcr
	{
	public:
		// `directory` holds det.onnx and rec.onnx, and the recognisers of languages rec.onnx cannot read (named by
		// lang::OcrModels::paddleFile) when they are installed; ONNX Runtime is looked for in `runtime_dir`.
		// Only what `languages` need is loaded (empty: every language); the default recogniser reads those without one of
		// their own, and anything when none of theirs is installed. The user's own det.onnx and rec.onnx in the folder
		// `custom` beside `directory` take the place of these; one that cannot be used is left out, and problem() says why.
		[[nodiscard]] static Result<std::unique_ptr<PaddleOcr>> load( const std::filesystem::path& directory, const std::filesystem::path& runtime_dir, int threads, std::span<const lang::Language* const> languages = {} );

		// The languages with a recogniser that is loaded.
		[[nodiscard]] std::vector<std::string> languages() const;

		// The languages the user's own recogniser reads, those whose letters it knows; empty without one.
		[[nodiscard]] std::vector<const lang::Language*> ownRecognizerReads() const;

		// Why a model of the user's own is not used; empty when there is none or it is.
		[[nodiscard]] const text::Both& problem() const noexcept
		{
			return problem_;
		}

		// Text boxes in image coordinates. `zoom` is the size the detector sees the image at (0.5: half), for letters
		// too large for it as they are; 0 leaves the choice to it.
		[[nodiscard]] std::vector<Box> detect( const Image& image, double zoom = 0.0 );

		// The last detection with other thresholds (fainter or sparser text, more noise), without running the model again.
		[[nodiscard]] std::vector<Box> redetect( float threshold, float box_threshold ) const;

		// Reads one box with every recogniser, keeping the most confident reading (which tells the script); boxes
		// clearly taller than wide are read as vertical text.
		[[nodiscard]] TextLine recognize( const Image& image, const Box& box, bool prefer_vertical = false );

	private:
		struct Recognizer
		{
			std::unique_ptr<OnnxModel> model;
			std::vector<std::string>   dictionary;
			std::string                file;
			// The languages it reads; none for the default recogniser.
			std::vector<std::string> languages;
			// The languages whose letters it is trusted with: the default recogniser's are those without one of their own.
			std::vector<const lang::Language*> reads;
			// Whether it is the user's own.
			bool own = false;
		};

		[[nodiscard]] static Result<Recognizer> loadRecognizer( const std::filesystem::path& file, const std::filesystem::path& runtime_dir, int threads );
		// The user's own recogniser, tried out, for those of `languages` whose letters it knows.
		[[nodiscard]] static Result<Recognizer> loadOwnRecognizer( const std::filesystem::path& file, const std::filesystem::path& runtime_dir, int threads, std::span<const lang::Language* const> languages );
		[[nodiscard]] static TextLine           read( const Recognizer& recognizer, const Image& image, const Box& box, bool prefer_vertical );
		void                                    readMessage( const Image& image, TextLine& line ) const;

		std::unique_ptr<OnnxModel> detector_;
		std::vector<Recognizer>    recognizers_;
		text::Both                 problem_;
		// The languages read that are written in Latin letters.
		std::vector<const lang::Language*> latin_;
		std::vector<float>                 map_;
		int                                map_width_    = 0;
		int                                map_height_   = 0;
		int                                image_width_  = 0;
		int                                image_height_ = 0;
	};

} // namespace lexiglance::ocr

#endif // LEXIGLANCE_OCR_PADDLE_H
