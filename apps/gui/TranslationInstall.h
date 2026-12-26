#ifndef LEXIGLANCE_GUI_TRANSLATIONINSTALL_H
#define LEXIGLANCE_GUI_TRANSLATIONINSTALL_H

#include "Downloader.h"

#include <lexiglance/config/Config.h>
#include <lexiglance/language/Language.h>
#include <lexiglance/translate/Model.h>

#include <QObject>
#include <QString>
#include <QUrl>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace lexiglance::gui
{
	class DaemonClient;
}

// The offline translation models: which are downloaded, and downloading them (for the Translation page, the health
// check's fix and the first-run setup).
namespace lexiglance::gui::translation_install
{

	// A language's model in one of its two precisions: what is downloaded, removed or used.
	struct Wanted
	{
		const lang::Language* language  = nullptr;
		translate::Precision  precision = translate::Precision::Compact;
	};

	// Whether `language` has a model and all its files of that precision are there: those of the model it names, which a
	// download gets, not of one it replaces.
	[[nodiscard]] bool installed( const lang::Language& language, translate::Precision precision );

	// The model `language` translates with: its own, or while that is not downloaded the one it replaces that is.
	[[nodiscard]] const lang::TranslationModel& inUse( const lang::Language& language );

	// The weights `language` is translated with: the choice made for it, else those already downloaded (a model that is
	// here is not doubled by the other kind), else the one every other language uses; compact for a model that has no
	// other.
	[[nodiscard]] translate::Precision precisionFor( const lang::Language& language, const config::TranslationSettings& settings );

	// Each of `languages` with the weights the settings give it, but those translating with a model theirs replaces: a
	// fix or the first-run setup does not download hundreds of megabytes the user did not ask for.
	[[nodiscard]] std::vector<Wanted> wanted( std::span<const lang::Language* const> languages, const config::TranslationSettings& settings );

	// The SHA-256 the file downloaded to `target` must have; empty when its model's definition gives none.
	[[nodiscard]] QByteArray checksum( const QString& target );

	// The ones wanted() leaves out: those of `languages` that are translated, by a model theirs replaces.
	[[nodiscard]] std::vector<Wanted> outdated( std::span<const lang::Language* const> languages, const config::TranslationSettings& settings );

	// Those of `models` that have a model, each model and precision once (languages may share a model).
	[[nodiscard]] std::vector<Wanted> distinct( std::span<const Wanted> models );

	// Which precision of the model it translates with is here: `wanted` when both are, none when neither is.
	[[nodiscard]] std::optional<translate::Precision> present( const lang::Language& language, translate::Precision wanted );

	// Those of `languages` that have a model, each model once (languages may share one).
	[[nodiscard]] std::vector<const lang::Language*> withModel( std::span<const lang::Language* const> languages );

	// The files to download for `models`: those missing, or with `again` all of them.
	[[nodiscard]] std::vector<std::pair<QUrl, QString>> files( std::span<const Wanted> models, bool again = false );

	// Whether the model works without the file at `target` (source.spm): its download failing is no fault, and a
	// repository need not have it.
	[[nodiscard]] bool optional( const QString& target );

	// The source.spm that models of `languages` installed before it came with them lack, as files(): each from where
	// that model came, a model it replaces included.
	[[nodiscard]] std::vector<std::pair<QUrl, QString>> missingVocabularies( std::span<const lang::Language* const> languages );

	// How much that is, in bytes, as the language files give it (ONNX Runtime not counted).
	[[nodiscard]] std::uint64_t bytes( std::span<const Wanted> models, bool again = false );

	// The size of one model in that precision.
	[[nodiscard]] std::uint64_t size( const lang::TranslationModel& model, translate::Precision precision );

	// "120 MB".
	[[nodiscard]] QString megabytes( std::uint64_t bytes );

	// Where the model `language` translates with is kept.
	[[nodiscard]] QString folder( const lang::Language& language );

	// Deletes the model `language` translates with (and so of every language sharing it), or with `precision` only those
	// weights, leaving the other precision able to translate; an error message, or empty.
	[[nodiscard]] QString remove( const lang::Language& language, std::optional<translate::Precision> precision = std::nullopt );

	// Deletes the models newer ones replace, once those are downloaded and no language translates with them any more.
	void removeReplaced();

	// Downloads models (and ONNX Runtime, unless OCR brought it already, and on Windows Microsoft's runtime it needs),
	// then has the daemon use them; a precision already here stays, so either can be chosen. One download at a time.
	class Installer : public QObject
	{
	public:
		using Progress = std::function<void( qint64 received, qint64 total )>;
		// An error message, or empty.
		using Done = std::function<void( const QString& error )>;

		// `owner` asks nothing, but owns Microsoft's installer while it runs (Windows).
		Installer( DaemonClient* client, QWidget* owner );

		void install( std::vector<Wanted> models, bool again, const Progress& progress, Done done );

		[[nodiscard]] bool busy() const noexcept
		{
			return busy_;
		}

		// Fetches missingVocabularies() quietly, beside any download: a failure is only logged. The daemon takes up what
		// arrived as it does new models.
		void fetchVocabularies( std::span<const lang::Language* const> languages );

	private:
		void finish( const QString& error );

		DaemonClient* client_;
		QWidget*      owner_;
		Downloader*   downloader_;
		bool          busy_     = false;
		bool          fetching_ = false;
		Done          done_;
	};

} // namespace lexiglance::gui::translation_install

#endif // LEXIGLANCE_GUI_TRANSLATIONINSTALL_H
