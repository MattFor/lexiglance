#ifndef LEXIGLANCE_CONFIG_CONFIG_H
#define LEXIGLANCE_CONFIG_CONFIG_H

#include <lexiglance/core/Error.h>
#include <lexiglance/language/Language.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace lexiglance::json
{
	class Value;
}

namespace lexiglance::config
{

	enum class SelectionMode : std::uint8_t
	{
		Off,
		Always,
		WithTrigger
	};

	enum class OcrMode : std::uint8_t
	{
		Off,
		Fallback,
		Always
	};

	enum class OcrEngine : std::uint8_t
	{
		Auto,
		Paddle,
		Tesseract
	};

	enum class Theme : std::uint8_t
	{
		Auto,
		Dark,
		Light
	};

	// Translucent overlays and rounded corners need a compositor; Auto follows whether one is running.
	enum class Compositor : std::uint8_t
	{
		Auto,
		On,
		Off,
	};

	enum class HighlightStyle : std::uint8_t
	{
		Underline,
		Outline,
		Fill,
		DoubleUnderline,
		DottedUnderline,
		WavyUnderline,
		Brackets
	};

	// The popup's layout: large furigana and plain words (Friendly), Yomitan's look (Classic), or dense (Compact).
	enum class PopupDesign : std::uint8_t
	{
		Friendly,
		Classic,
		Compact
	};

	// Colour schemes; each has a dark and a light variant, chosen by the theme.
	enum class ColorScheme : std::uint8_t
	{
		Default,
		Paper,
		Nord,
		Sakura,
		Matcha,
		Midnight,
		Contrast
	};

	// Where the popup opens: below the text (above it when there is no room there), or the other way round.
	enum class PopupPlacement : std::uint8_t
	{
		BelowText,
		AboveText
	};

	enum class MouseButton : std::uint8_t
	{
		Right,
		Middle
	};

	struct ScanSettings
	{
		std::vector<std::string> trigger{ "Super", "Alt_L" };
		int                      max_length        = 16;
		int                      delay_ms          = 20;
		int                      move_threshold    = 3;
		bool                     hide_on_no_result = false;
		bool                     search_kanji      = true;
		bool                     highlight         = true;
		bool                     accessibility     = true;
		SelectionMode            selection         = SelectionMode::Off;
		std::vector<std::string> ignored_windows;
		OcrMode                  ocr          = OcrMode::Fallback;
		bool                     ocr_vertical = false;
		std::string              ocr_model    = "fast";
		// PaddleOCR when its models are installed, Tesseract otherwise.
		OcrEngine ocr_engine = OcrEngine::Auto;
		// Only text starting in the script of a supported language is looked up (no popups for English interface text).
		bool known_languages_only = true;
		// While the trigger is held over a popup the wheel changes the looked-up length (instead of scrolling).
		bool wheel_length = true;
		// While the wheel changes the length, keep it from the window under the pointer as well. Asked for, not assumed:
		// Windows has only the low-level mouse hook that anticheat.md warns about, macOS needs the Accessibility
		// permission, native windows on GNOME Wayland need a window of ours over them, and X11 (which grabs the two wheel
		// buttons regardless) makes the pointer leave and enter the window underneath, a best effort against programs that
		// read smooth scrolling.
		bool wheel_lock = false;
		// While the trigger is held these keys make the looked-up text one character longer or shorter, as the wheel does
		// (empty: none). Only watched, so the window underneath gets them too: keys that type nothing and that games
		// leave unbound.
		std::string              longer_key  = "Shift_R";
		std::string              shorter_key = "Control_R";
		std::vector<std::string> ocr_windows{ "steam_app_*", "*.exe*" };
		// KDE Plasma on Wayland: how long the screen cast stays open after a lookup, so that quick presses find it open.
		// 0 closes it with the trigger, and every press then waits for the cast to start.
		int cast_linger_ms = 2000;
	};

	// One colour of the popup's palette by its name ("muted", "tag_name", ...), set by a theme.
	struct NamedColor
	{
		std::string name;
		std::string value;
	};

	// The smallest popup scale (PopupSettings::scale, where 0 follows the desktop) still readable.
	inline constexpr double min_popup_scale = 0.5;

	struct PopupSettings
	{
		int         width      = 400;
		int         max_height = 250;
		int         font_size  = 14;
		std::string font_family;
		double      scale       = 0.0;
		Theme       theme       = Theme::Auto;
		int         offset_x    = 0;
		int         offset_y    = 10;
		int         max_results = 32;
		// Term dictionaries shown: the first this many with a match, in priority order (0 for all).
		int         max_dictionaries = 0;
		bool        show_frequencies = true;
		bool        show_pitch       = true;
		bool        show_tags        = true;
		bool        show_furigana    = true;
		std::string highlight_color  = "#5aa0ff59";
		// Fill tints the matched text with the colour (its alpha is the strength); the others draw lines in it.
		HighlightStyle highlight_style     = HighlightStyle::Underline;
		Compositor     compositor          = Compositor::Auto;
		int            highlight_thickness = 2;
		// Pick the colour from the background under the text (the configured colour's opacity still applies).
		bool highlight_auto = false;
		// Dragging with this button selects popup text; releasing copies it.
		MouseButton select_button = MouseButton::Right;
		// Rounding of the highlight's corners (px), and the room it leaves around the text, sideways and above and
		// below. The room may be negative: some applications report a box taller or wider than the text looks, and
		// pulling the mark in makes it sit on the word again.
		int highlight_radius    = 3;
		int highlight_padding_x = 2;
		int highlight_padding_y = 2;

		PopupDesign    design    = PopupDesign::Friendly;
		ColorScheme    scheme    = ColorScheme::Default;
		PopupPlacement placement = PopupPlacement::BelowText;
		// Colours replacing the scheme's (#rrggbb); empty keeps the scheme's.
		std::string background_color;
		std::string text_color;
		std::string accent_color;
		std::string border_color;
		// Any other colour of the palette, applied last (themes written by hand can set every one).
		std::vector<NamedColor> colors;
		// The window: corner rounding (with a compositor), border and inner margin in px, background opacity in percent
		// (with a compositor).
		int corner_radius = 10;
		int border_width  = 1;
		int padding       = 12;
		int opacity       = 100;
		// Headword and furigana sizes in px; 0 follows the design (relative to the font size).
		int headword_size = 0;
		int furigana_size = 0;
		// What entries show besides their definitions.
		bool show_reading    = false; // the full reading next to the headword (with or without furigana)
		bool show_inflection = true;  // how a conjugated word was formed
		bool show_dictionary = true;  // the names of the dictionaries
		bool show_buttons    = true;  // audio and Anki buttons
		bool show_kanji      = true;  // kanji entries when no word matches
		int  max_senses      = 0;     // definitions per dictionary of an entry; 0 shows all
		// The audio and Anki buttons' size in px; 0 follows the headword (about the same height).
		int button_size = 0;
	};

	// Which weights one language's model is loaded from, when both are downloaded (the Translation page).
	struct LanguageModel
	{
		// The language's code ("ja").
		std::string language;
		// "compact" or "full".
		std::string model;

		[[nodiscard]] bool operator==( const LanguageModel& ) const = default;
	};

	// A server that translates: any that speaks OpenAI's chat completions (Ollama, LM Studio, llama.cpp, a service).
	struct TranslationServer
	{
		std::string url;
		std::string model;
		// Sent as a bearer token; empty when the server wants none.
		std::string key;

		[[nodiscard]] bool operator==( const TranslationServer& ) const = default;
	};

	// Sentences translated into English: by a small model per language (downloaded on the Translation page), or by a
	// language model of the user's choice.
	struct TranslationSettings
	{
		bool enabled = true;
		// What translates: "models" (one per language), "file" (a language model in a GGUF file, run on this computer) or
		// "server". The first one steps in when the others cannot translate.
		std::string engine = "models";
		// The GGUF file: a full path, or the name of one Lexiglance downloaded.
		std::string       file;
		TranslationServer server;
		// What a language model is told, with {language} and {text}. Empty: what suits the model.
		std::string prompt;
		// Selected text longer than any word found in it is translated as well as looked up.
		bool selections = true;
		// Held with the trigger, the whole sentence under the pointer is translated. Empty: no such key.
		std::string sentence_key = "Shift_L";
		// Languages (codes) whose text is not translated (the Translation page's ticks).
		std::vector<std::string> disabled_languages;
		// The models' weights for a language that has not been given its own: "compact" (quantized, a quarter of the
		// download) or "full" (faster on most processors and a little more accurate, but about twice the memory).
		std::string model = "compact";
		// The languages that have: each may have both precisions downloaded and use either.
		std::vector<LanguageModel> models;

		[[nodiscard]] bool translates( std::string_view language ) const
		{
			return std::ranges::find( disabled_languages, language ) == disabled_languages.end();
		}

		// Which weights `language` is translated with: its own choice, else the one every other language uses.
		[[nodiscard]] std::string_view modelFor( std::string_view language ) const
		{
			const auto it = std::ranges::find( models, language, &LanguageModel::language );
			return it != models.end() ? std::string_view( it->model ) : std::string_view( model );
		}

		// Remembers that `language` is translated with `precision` ("compact" or "full").
		void setModelFor( std::string_view language, std::string_view precision )
		{
			if ( const auto it = std::ranges::find( models, language, &LanguageModel::language ); it != models.end() )
			{
				it->model = precision;
				return;
			}
			models.push_back( { .language = std::string( language ), .model = std::string( precision ) } );
		}
	};

	struct AudioSettings
	{
		bool enabled  = true;
		bool autoplay = false;
		// Tried in order: "jpod101" (JapanesePod101, Japanese words), "commons" (Wikimedia Commons, many languages) or
		// URL templates with {term}, {reading} and {language}. Words no source applies to try Wikimedia Commons.
		std::vector<std::string> sources{ "jpod101", "commons" };
	};

	// {markers} available in Anki field templates.
	inline constexpr std::array<std::string_view, 17> anki_markers{
		"expression",
		"reading",
		"furigana",
		"furigana-plain",
		"glossary",
		"glossary-first",
		"sentence",
		"cloze-prefix",
		"cloze-body",
		"cloze-suffix",
		"audio",
		"frequencies",
		"pitch-accents",
		"pitch-accent-positions",
		"part-of-speech",
		"dictionary",
		"tags",
	};

	struct AnkiField
	{
		std::string name;
		std::string value;
	};

	struct AnkiSettings
	{
		bool                     enabled = false;
		std::string              url     = "http://127.0.0.1:8765";
		std::string              key;
		std::string              deck;
		std::string              model;
		std::vector<AnkiField>   fields;
		std::vector<std::string> tags{ "lexiglance" };
		bool                     allow_duplicates = false;
	};

	struct DictionaryPreference
	{
		std::string title;
		bool        enabled = true;
	};

	struct Config
	{
		// Text is looked up in the language of its script; this one wins when several languages share a script (or when
		// the text matches none of theirs). Must be one of the enabled languages; the Scanning page keeps it so.
		std::string language = "ja";
		// The language the interface is shown in (text::resolve): "" follows the system, else "en" or the code of a
		// translation.
		std::string interface_language;
		// Languages not looked up (codes), so text is only told apart among the others and OCR only reads those. The file
		// names the ones that are off until chosen (German, Polish) when they are on, so an update that brings one
		// switches nothing on.
		std::vector<std::string> disabled_languages = lang::languagesOffUntilChosen();
		std::string              log_level          = "info";
		bool                     paused             = false;
		// Whether the daemon counts what it looks up, and the translations it shows, for the Statistics page. The tally
		// never leaves this computer.
		bool                              statistics              = true;
		bool                              statistics_translations = true;
		ScanSettings                      scan;
		PopupSettings                     popup;
		AudioSettings                     audio;
		AnkiSettings                      anki;
		TranslationSettings               translation;
		std::vector<DictionaryPreference> dictionaries;
		// Developer mode: the settings application's Developer page (About -> the version, or lexiglance --developer).
		bool developer = false;

		// Missing or malformed fields keep their defaults; an invalid trigger is an error.
		[[nodiscard]] static Result<Config> fromJson( const json::Value& root );
		[[nodiscard]] static Result<Config> parse( std::string_view text );

		// A missing file yields the defaults.
		[[nodiscard]] static Result<Config> load( const std::filesystem::path& path );

		// Atomic replace, so readers never observe a partially written file.
		[[nodiscard]] Result<> save( const std::filesystem::path& path ) const;

		[[nodiscard]] std::string toJson( bool pretty = true ) const;

		[[nodiscard]] const DictionaryPreference* dictionary( std::string_view title ) const noexcept;
	};

	// A setting two configurations disagree on: its name in the file ("popup.theme") and its value in each, as JSON
	// (empty where one has none).
	struct Change
	{
		std::string setting;
		std::string before;
		std::string after;
	};

	// What changes from `from` to `to`, in the order of the file; a list is one setting.
	[[nodiscard]] std::vector<Change> changes( const Config& from, const Config& to );

} // namespace lexiglance::config

#endif // LEXIGLANCE_CONFIG_CONFIG_H
