#ifndef LEXIGLANCE_PLATFORM_LINUX_WAYLAND_WLRSCREEN_H
#define LEXIGLANCE_PLATFORM_LINUX_WAYLAND_WLRSCREEN_H

#include "../../ocr/OcrCapture.h"

namespace lexiglance::platform
{

	// The screen's pixels through wlr-screencopy, on a Wayland connection of its own, in logical pixels times `factor`:
	// a monitor at another scale is read at its full size and resampled.
	[[nodiscard]] Result<std::unique_ptr<ScreenReader>> createWlrScreen( double factor = 1.0 );

	// A logical rectangle in the pixels of a screen read with `factor`, covering it whole.
	[[nodiscard]] Rect devicePixels( const Rect& rect, double factor );

	// The factor OCR reads the screen at: the monitors' scale when they all have the same one, else 1. Nullopt when
	// Hyprland doesn't list them.
	[[nodiscard]] std::optional<double> screenFactor();

	// OCR on a screen read with `factor`, taking and giving logical positions; made again with `make` when the factor
	// changes.
	[[nodiscard]] std::unique_ptr<TextCapture> scaledCapture( std::unique_ptr<TextCapture> ocr, double factor, std::function<Result<std::unique_ptr<TextCapture>>( double )> make );

} // namespace lexiglance::platform

#endif // LEXIGLANCE_PLATFORM_LINUX_WAYLAND_WLRSCREEN_H
