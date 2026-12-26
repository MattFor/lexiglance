#ifndef LEXIGLANCE_GUI_OCRINSTALL_H
#define LEXIGLANCE_GUI_OCRINSTALL_H

#include <lexiglance/language/Language.h>

#include <QByteArray>
#include <QString>
#include <QUrl>
#include <QWidget>

#include <span>
#include <utility>
#include <vector>

namespace lexiglance::gui::ocr_install
{

	// PaddleOCR model files for the languages (detector, default recogniser when needed, per-language recognisers).
	[[nodiscard]] std::vector<std::pair<QUrl, QString>> paddleFiles( std::span<const lang::Language* const> languages );

	[[nodiscard]] bool paddleInstalled( std::span<const lang::Language* const> languages );

	// Drops files that are already on disk, or returns the full list when nothing is missing (re-download).
	[[nodiscard]] std::vector<std::pair<QUrl, QString>> toDownload( std::vector<std::pair<QUrl, QString>> files );

	// Drops files that are already on disk. An empty result means nothing to fetch.
	[[nodiscard]] std::vector<std::pair<QUrl, QString>> missingOnly( std::vector<std::pair<QUrl, QString>> files );

	// ONNX Runtime release archive name for this machine (without extension), or empty.
	[[nodiscard]] QString runtimeArchive();

	[[nodiscard]] QString runtimeLibraryName();

	[[nodiscard]] QString ocrPath( const char* name );

	// The SHA-256 (hex) a download must have, by the file name in its address; empty for files Lexiglance knows none of
	// (dictionaries, a language file's own models).
	[[nodiscard]] QByteArray checksum( const QString& name );

	// Checks a downloaded ONNX Runtime archive and unpacks it into `directory`; empty on success, otherwise an error message.
	[[nodiscard]] QString unpackRuntime( const QString& directory, const QString& archive );

	// Whether one of `languages` is still read by a model that a better one replaces.
	[[nodiscard]] bool paddleOutdated( std::span<const lang::Language* const> languages );

	// Whether the user has put a recognition model of their own in place.
	[[nodiscard]] bool ownModelInstalled();

	// Copies a recognition model of the user's own, and the character list (.txt) of the same name beside it if there is
	// one, to where the daemon takes it from; empty on success, otherwise an error message.
	[[nodiscard]] QString installOwnModel( const QString& model );

	// Deletes that copy, so the downloaded model reads again; empty on success, otherwise an error message.
	[[nodiscard]] QString removeOwnModel();

	// Asks whether to fetch the Visual C++ redistributable; returns where to put it, or empty.
	[[nodiscard]] QString askVcRedist( QWidget* parent );

	// Adds ONNX Runtime (and optionally the VC++ redistributable path via `redist_out`) to `files` for a PaddleOCR install.
	// When `prompt_redist` is false, a missing redistributable is included without asking (first-run setup).
	// When `force` is true, the runtime archive is queued even if the library is already on disk (re-download / unpack).
	void appendRuntime( std::vector<std::pair<QUrl, QString>>& files, QString* redist_out, QWidget* ask_parent, bool prompt_redist = true, bool force = false );

	// Where the ONNX Runtime release archive is written (empty when this machine has no matching build).
	[[nodiscard]] QString runtimePackedPath();

} // namespace lexiglance::gui::ocr_install

#endif // LEXIGLANCE_GUI_OCRINSTALL_H
