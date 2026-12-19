#ifndef LEXIGLANCE_PLATFORM_LINUX_PORTAL_PORTALKEYS_H
#define LEXIGLANCE_PLATFORM_LINUX_PORTAL_PORTALKEYS_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace lexiglance::platform
{

	// Whether one portal shortcut's keys are held, from its Activated and Deactivated signals and from the X11 releases of
	// the key the compositor keeps. GNOME sends Deactivated only for a chord that ends in an ordinary key. Over an X11
	// window XI2 still brings that key's release (never its press); over a native window nothing does, so there a press
	// switches the shortcut on and the next press off (`toggles`), or is over at once. Times are milliseconds since
	// boot, the clock of both the portal and the X server; they put a release that overtook its press in its place.
	// Each call returns the states to go through, in order: {true, false} is a whole press.
	class PortalKey
	{
	public:
		explicit PortalKey( bool toggles ) :
			toggles_( toggles )
		{
		}

		// Activated. `x11`: an X11 window has the keyboard, so the release comes from XI2. `released`: the portal sends
		// Deactivated for this shortcut, and repeats Activated while it is held.
		std::vector<bool> press( std::uint32_t time, bool x11, bool released )
		{
			// Releases of presses before this one are of no use any more.
			while ( !early_.empty() && !after( early_.front(), time ) )
			{
				early_.pop_front();
			}
			if ( released && held_ )
			{
				return {};
			}
			if ( !early_.empty() )
			{
				early_.pop_front();
				return { true, false };
			}
			if ( x11 || released )
			{
				const bool again = held_;
				held_            = true;
				hold_            = true;
				xi2_             = !released;
				since_           = time;
				return again ? std::vector<bool>{ false, true } : std::vector<bool>{ true };
			}
			if ( held_ )
			{
				held_ = false;
				return { false };
			}
			if ( !toggles_ )
			{
				return { true, false };
			}
			held_ = true;
			hold_ = false;
			return { true };
		}

		// Deactivated.
		std::vector<bool> deactivate()
		{
			if ( !held_ )
			{
				return {};
			}
			held_ = false;
			return { false };
		}

		// XI2 release of the key the compositor keeps from X11 clients.
		std::vector<bool> keyReleased( std::uint32_t time )
		{
			if ( held_ && hold_ && after( time, since_ ) )
			{
				held_ = false;
				return { false };
			}
			if ( !held_ )
			{
				if ( early_.size() >= max_early )
				{
					early_.pop_front();
				}
				early_.push_back( time );
			}
			return {};
		}

		// A native window took the keyboard: XI2 brings no release any more, so a press that waits for one ends here.
		std::vector<bool> keyboardLeft()
		{
			if ( !held_ || !hold_ || !xi2_ )
			{
				return {};
			}
			held_ = false;
			return { false };
		}

		// Forgets everything, as when the shortcut is bound anew.
		void reset()
		{
			held_ = false;
			hold_ = false;
			xi2_  = false;
			early_.clear();
		}

		[[nodiscard]] bool held() const noexcept
		{
			return held_;
		}

	private:
		// `a` is not before `b`; the X server's 32-bit time wraps.
		[[nodiscard]] static bool after( std::uint32_t a, std::uint32_t b ) noexcept
		{
			return static_cast<std::int32_t>( a - b ) >= 0;
		}

		bool toggles_;
		bool held_ = false;
		// The press ends with a release (XI2 or Deactivated), not with the next press.
		bool hold_ = false;
		// That release comes from XI2 only, not as Deactivated.
		bool          xi2_   = false;
		std::uint32_t since_ = 0;
		// XI2 releases that came before the Activated of their presses, oldest first.
		static constexpr std::size_t max_early = 32;
		std::deque<std::uint32_t>    early_;
	};

} // namespace lexiglance::platform

#endif // LEXIGLANCE_PLATFORM_LINUX_PORTAL_PORTALKEYS_H
