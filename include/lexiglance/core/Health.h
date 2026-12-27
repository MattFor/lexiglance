#ifndef LEXIGLANCE_CORE_HEALTH_H
#define LEXIGLANCE_CORE_HEALTH_H

#include <lexiglance/core/Json.h>
#include <lexiglance/core/Text.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The daemon's self-checks: each says whether one part works, why not, and what fixes it. Shown by the settings
// application ("Check health") and by `lexiglancectl health`.
namespace lexiglance::health
{

	enum class Severity : std::uint8_t
	{
		Ok,
		Info,
		Warning,
		Error
	};

	struct Check
	{
		std::string id;
		text::Both  title;
		Severity    status = Severity::Ok;
		text::Both  detail;
		// The action that fixes it, understood by the settings application: "restart", "resume", "quit-others", "enable-ocr",
		// "enable-accessibility", "install-vcredist" (Windows), "run-as-administrator" (Windows, which asks first, so only
		// its own button does it), "open-dictionaries", "open-scanning", "open-anki", "open-privacy-accessibility",
		// "open-privacy-input-monitoring", "open-privacy-screen-recording" (macOS: that pane of System Settings);
		// empty when there is none. All but the "open-" ones are carried out by its Fix issues button.
		std::string fix;
		// Made up by developer mode (debug.simulate): shown as it is, never taken for the real state.
		bool simulated = false;
	};

	[[nodiscard]] std::string_view statusName( Severity status ) noexcept;

	[[nodiscard]] Severity parseStatus( std::string_view name ) noexcept;

	// {"checks": [{id, title, shown_title?, status, detail, shown_detail?, fix, simulated?}], "errors": n, "warnings": n}
	void write( json::Writer& out, const std::vector<Check>& checks );

	// The checks of a written report.
	[[nodiscard]] std::vector<Check> read( const json::Value& report );

} // namespace lexiglance::health

#endif // LEXIGLANCE_CORE_HEALTH_H
