#ifndef LEXIGLANCE_PLATFORM_LINUX_ATSPICAPTURE_H
#define LEXIGLANCE_PLATFORM_LINUX_ATSPICAPTURE_H

#include <lexiglance/platform/Platform.h>

namespace lexiglance::platform
{

	// Text under the pointer through the accessibility bus (GTK, Qt, Firefox, Chromium, LibreOffice, ...).
	// `x11_windows_only`: where no window is known (a native window under GNOME, which tells nobody where it is), the
	// places its application gives can't be put on the screen, so OCR reads it.
	[[nodiscard]] std::unique_ptr<TextCapture> createAtspiCapture( bool enable_accessibility, bool x11_windows_only = false );

} // namespace lexiglance::platform

#endif // LEXIGLANCE_PLATFORM_LINUX_ATSPICAPTURE_H
