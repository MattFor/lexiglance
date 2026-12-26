#ifndef LEXIGLANCE_CORE_PROCESS_H
#define LEXIGLANCE_CORE_PROCESS_H

#include <chrono>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Processes of the current user: keeping the daemon to a single instance, and finding or ending stray ones.
namespace lexiglance::process
{

	// An exclusive per-user lock held for the life of a process: flock() on a file that records the holder's pid. Two
	// daemons starting at the same moment can never both run, and the kernel releases the lock however the holder ends.
	class InstanceLock
	{
	public:
		InstanceLock() = default;
		// Tries to take the lock at once. A `temporary` lock's file goes when the lock is released (an import's, while the
		// daemon's stays for the next one).
		explicit InstanceLock( std::filesystem::path file, bool temporary = false );
		~InstanceLock();

		InstanceLock( const InstanceLock& )            = delete;
		InstanceLock& operator=( const InstanceLock& ) = delete;
		InstanceLock( InstanceLock&& other ) noexcept;
		InstanceLock& operator=( InstanceLock&& other ) noexcept;

		[[nodiscard]] bool held() const noexcept
		{
			return held_;
		}

		// The pid the holding process recorded (0 when unknown); meaningful while the lock is not held.
		[[nodiscard]] int holder() const;

		// Tries again, e.g. after the holder was asked to exit.
		bool retry();

	private:
		void release() noexcept;

		std::filesystem::path file_;
		int                   fd_        = -1;
		bool                  held_      = false;
		bool                  temporary_ = false;
	};

	// Whether `pid` is a live (not zombie) process of this user running the executable `name` (on Windows without
	// ".exe").
	[[nodiscard]] bool isRunning( int pid, std::string_view name );

	// Whether a process runs as the current user (a daemon to end, the other end of a pipe).
	[[nodiscard]] bool sameUser( int pid );

	// The other live processes of this user running `name`; empty where that cannot be told (no /proc).
	[[nodiscard]] std::vector<int> othersNamed( std::string_view name );

	// Asks a process running `name` to end (SIGTERM) and kills it (SIGKILL) if it is still there after `grace`.
	// True once it is gone.
	bool terminate( int pid, std::string_view name, std::chrono::milliseconds grace );

	// This process is the daemon of Run as administrator (Windows; apps/daemon/Elevation.h), which every program of the
	// user can send requests to: from now on it loads libraries only from its own folder and Windows', and starts no
	// program, as others can change those. Before any other thread.
	void guard( bool on = true );

	[[nodiscard]] bool guarded() noexcept;

#ifdef _WIN32
	// Whether Windows keeps a process's keys and text from programs without administrator rights: it has them (high
	// integrity), or does not let this one ask.
	[[nodiscard]] bool elevated( int pid );

	// One command line, each argument quoted as CommandLineToArgvW reads it back.
	[[nodiscard]] std::wstring commandLine( const std::filesystem::path& program, std::span<const std::string> arguments );
#endif

	// The executable of this process.
	[[nodiscard]] std::filesystem::path executable();

	// The file this copy of Lexiglance runs from: the AppImage it came in ($APPIMAGE), else the executable.
	[[nodiscard]] std::filesystem::path programFile();

	// Unsets APPIMAGE, APPDIR and ARGV0 unless this process runs inside $APPDIR (another AppImage's shell passes them on).
	void forgetForeignAppImage();

	// Whether programFile() was replaced (rebuilt or updated) after this process started.
	[[nodiscard]] bool executableReplaced();

	// For a look now and then: true once a newer copy put in place of programFile() is whole, that is executable and
	// last written at `seen`, what the look before found (not a download, copy or link still being written). Sets `seen`.
	[[nodiscard]] bool replacementReady( std::optional<std::filesystem::file_time_type>& seen );

	// Starts `program` with `arguments` on its own: it is not waited for and outlives this process (no zombie is left
	// behind either). False when it cannot be started, and always when guarded().
	bool startDetached( const std::filesystem::path& program, std::span<const std::string> arguments );

	// A program that belongs to this one: its input and output are discarded, and it is killed with this object. When
	// this process crashes it goes too (Linux and Windows), so it is started from a thread that lasts as long as it.
	class Child
	{
	public:
		Child() = default;
		// `environment` ("NAME=value") is added to this process's own.
		Child( const std::filesystem::path& program, std::span<const std::string> arguments, std::span<const std::string> environment );
		~Child();

		Child( const Child& )            = delete;
		Child& operator=( const Child& ) = delete;
		Child( Child&& other ) noexcept;
		Child& operator=( Child&& other ) noexcept;

		// Whether it started and has not ended.
		[[nodiscard]] bool running() noexcept;

	private:
		void end() noexcept;

		int pid_ = 0;
		// Windows: the process, and the job that ends it with this one.
		void* process_ = nullptr;
		void* job_     = nullptr;
	};

	// The program `name` on PATH (on Windows with ".exe" added); empty when there is none.
	[[nodiscard]] std::filesystem::path findProgram( std::string_view name );

	// Runs `program` with `arguments` and waits for it to end: on this process's terminal, or with its input and output
	// discarded when `quiet`. Its exit code; -1 when it cannot be started or did not exit by itself.
	int run( const std::filesystem::path& program, std::span<const std::string> arguments, bool quiet );

	// Another program of Lexiglance's beside this one (`name` without ".exe"): in the same directory, in a build tree
	// in apps/<name without "lexiglance">/, or in Lexiglance.app the daemon's helper app and the programs around it; empty
	// when there is none.
	[[nodiscard]] std::filesystem::path sibling( std::string_view name );

} // namespace lexiglance::process

#endif // LEXIGLANCE_CORE_PROCESS_H
