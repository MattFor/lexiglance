#ifndef LEXIGLANCE_PLATFORM_LINUX_PORTAL_PORTAL_H
#define LEXIGLANCE_PLATFORM_LINUX_PORTAL_PORTAL_H

#include "PipeWireStream.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace lexiglance::platform
{

	// The desktop portal (xdg-desktop-portal) on a Wayland desktop that offers no other way (GNOME): global shortcuts
	// for the trigger, and a screen cast for the pointer's position and the screen's pixels. The desktop asks the user
	// once for each; the answer is kept (the cast's in a restore token). D-Bus runs on a thread of its own.
	class Portal
	{
	public:
		// What the user and the desktop said to one of the two.
		enum class Consent : std::uint8_t
		{
			NotAsked,
			Asking,
			Given,
			Refused,
			// The desktop has no such portal, or it failed.
			Unavailable,
		};

		enum class Cast : std::uint8_t
		{
			Off,
			Opening,
			Live,
			Failed,
		};

		struct Shortcut
		{
			std::string id;
			std::string description;
			// In the portal's syntax, e.g. "LOGO+Alt_L"; the desktop may bind other keys.
			std::string trigger;
		};

		struct Bound
		{
			std::string id;
			// As the desktop words it, e.g. "Press <Super>Alt_L".
			std::string keys;
		};

		struct State
		{
			Consent            shortcuts = Consent::NotAsked;
			std::vector<Bound> bound;
			Consent            cast_consent = Consent::NotAsked;
			Cast               cast         = Cast::Off;
			// Why the last attempt at either failed.
			std::string shortcuts_problem;
			std::string cast_problem;
			// The desktop has no menu entry for the application id.
			bool unknown_app = false;
		};

		// Both run on the portal's or PipeWire's thread: they must only hand over to the UI thread.
		struct Callbacks
		{
			// Activated (true) or Deactivated; `time` in milliseconds since boot.
			std::function<void( const std::string& id, bool activated, std::uint64_t time )> shortcut;
			// State() or the cast's pointer changed.
			std::function<void()> changed;
		};

		virtual ~Portal() = default;

		// Thread-safe. Binds these shortcuts in place of the ones before; an empty list unbinds.
		virtual void bindShortcuts( std::vector<Shortcut> shortcuts ) = 0;

		// Thread-safe. Opens or closes the screen cast; a start already under way finishes first.
		virtual void wantCast( bool wanted ) = 0;

		[[nodiscard]] virtual State state() const = 0;

		// The live cast, or nullptr.
		[[nodiscard]] virtual std::shared_ptr<PipeWireStream> stream() const = 0;
	};

	// nullptr when there is no session bus. `token`: where the cast's restore token is kept.
	[[nodiscard]] std::unique_ptr<Portal> createPortal( std::string app_id, std::filesystem::path token, Portal::Callbacks callbacks );

} // namespace lexiglance::platform

#endif // LEXIGLANCE_PLATFORM_LINUX_PORTAL_PORTAL_H
