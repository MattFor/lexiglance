#ifndef LEXIGLANCE_PLATFORM_LINUX_ASKAGAIN_H
#define LEXIGLANCE_PLATFORM_LINUX_ASKAGAIN_H

#include <chrono>
#include <thread>

namespace lexiglance::platform
{

	// Asks an application every 10 ms until its answer is a real one, or time is up; the last answer it gave.
	template <typename Ask, typename Real>
	[[nodiscard]] auto askAgain( const Ask& ask, const Real& real, std::chrono::steady_clock::time_point until )
	{
		auto answer = ask();
		while ( !real( answer ) && std::chrono::steady_clock::now() < until )
		{
			std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
			answer = ask();
		}
		return answer;
	}

} // namespace lexiglance::platform

#endif // LEXIGLANCE_PLATFORM_LINUX_ASKAGAIN_H
