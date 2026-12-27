#include <lexiglance/core/Process.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#include <windows.h>
	// After windows.h, which it needs.
	#include <tlhelp32.h>
#else
	#include <csignal>
	#include <fcntl.h>
	#include <sys/file.h>
	#include <sys/resource.h>
	#include <sys/stat.h>
	#include <sys/wait.h>
	#include <unistd.h>
#endif
#ifdef __linux__
	#include <sys/prctl.h>
#endif
#ifdef __APPLE__
	#include <libproc.h>
	#include <mach-o/dyld.h>
	#include <sys/proc.h>
	#include <sys/proc_info.h>

	#include <cstring>
	#include <optional>

// Declared by no header there.
extern char** environ;
#endif

namespace lexiglance::process
{

	namespace fs = std::filesystem;

	namespace
	{

		std::string readFile( const fs::path& path )
		{
			const std::ifstream in( path, std::ios::binary );
			std::ostringstream  text;
			text << in.rdbuf();
			return text.str();
		}

		template <typename T = int>
		T parseInt( std::string_view text )
		{
			T value = 0;
			while ( !text.empty() && ( text.front() == ' ' || text.front() == '\n' ) )
			{
				text.remove_prefix( 1 );
			}
			( void )std::from_chars( text.data(), text.data() + text.size(), value );
			return value;
		}

		template <typename Predicate>
		[[maybe_unused]] bool waitFor( Predicate done, std::chrono::milliseconds timeout )
		{
			const auto until = std::chrono::steady_clock::now() + timeout;
			while ( !done() )
			{
				if ( std::chrono::steady_clock::now() >= until )
				{
					return false;
				}
				std::this_thread::sleep_for( std::chrono::milliseconds( 25 ) );
			}
			return true;
		}

		bool is_guarded = false;

	} // namespace

	void guard( bool on )
	{
		is_guarded = on;
#ifdef _WIN32
		if ( on )
		{
			SetDefaultDllDirectories( LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32 );
		}
#endif
	}

	bool guarded() noexcept
	{
		return is_guarded;
	}

	InstanceLock::InstanceLock( fs::path file, bool temporary ) :
		file_( std::move( file ) ),
		temporary_( temporary )
	{
		retry();
	}

	InstanceLock::~InstanceLock()
	{
		release();
	}

	InstanceLock::InstanceLock( InstanceLock&& other ) noexcept :
		file_( std::move( other.file_ ) ),
		fd_( std::exchange( other.fd_, -1 ) ),
		held_( std::exchange( other.held_, false ) ),
		temporary_( other.temporary_ )
	{
	}

	InstanceLock& InstanceLock::operator=( InstanceLock&& other ) noexcept
	{
		if ( this != &other )
		{
			release();
			file_      = std::move( other.file_ );
			fd_        = std::exchange( other.fd_, -1 );
			held_      = std::exchange( other.held_, false );
			temporary_ = other.temporary_;
		}
		return *this;
	}

	int InstanceLock::holder() const
	{
		return parseInt( readFile( file_ ) );
	}

#ifdef _WIN32

	namespace
	{

		HANDLE handleOf( int fd ) noexcept
		{
			return reinterpret_cast<HANDLE>( static_cast<std::intptr_t>( fd ) );
		}

		// 64-bit Windows keeps handles in their low 32 bits (sign-extended), so a handle fits the descriptor.
		int descriptorOf( HANDLE handle ) noexcept
		{
			return static_cast<int>( reinterpret_cast<std::intptr_t>( handle ) );
		}

		class Handle
		{
		public:
			explicit Handle( HANDLE handle ) noexcept :
				handle_( handle == INVALID_HANDLE_VALUE ? nullptr : handle )
			{
			}

			~Handle()
			{
				if ( handle_ != nullptr )
				{
					CloseHandle( handle_ );
				}
			}

			Handle( const Handle& )            = delete;
			Handle& operator=( const Handle& ) = delete;
			Handle( Handle&& )                 = delete;
			Handle& operator=( Handle&& )      = delete;

			[[nodiscard]] HANDLE get() const noexcept
			{
				return handle_;
			}

			explicit operator bool() const noexcept
			{
				return handle_ != nullptr;
			}

		private:
			HANDLE handle_;
		};

		// The account a process runs as: its token's user SID (empty when that cannot be told).
		std::vector<unsigned char> userOf( HANDLE process )
		{
			HANDLE token = nullptr;
			if ( OpenProcessToken( process, TOKEN_QUERY, &token ) == FALSE )
			{
				return {};
			}
			const Handle owner( token );
			DWORD        size = 0;
			GetTokenInformation( token, TokenUser, nullptr, 0, &size );
			std::vector<unsigned char> buffer( size );
			if ( size == 0 || GetTokenInformation( token, TokenUser, buffer.data(), size, &size ) == FALSE )
			{
				return {};
			}
			const auto* user = reinterpret_cast<const TOKEN_USER*>( buffer.data() );
			const auto* sid  = static_cast<const unsigned char*>( user->User.Sid );
			return { sid, sid + GetLengthSid( user->User.Sid ) };
		}

		// Whether an executable's path or file name is `name` (without ".exe", in any case).
		bool matches( std::wstring_view image, std::string_view name )
		{
			if ( const auto slash = image.find_last_of( L"\\/" ); slash != std::wstring_view::npos )
			{
				image.remove_prefix( slash + 1 );
			}
			const auto lower = []( wchar_t c ) { return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>( c - L'A' + L'a' ) : c; };
			if ( image.size() > 4 && lower( image[image.size() - 4] ) == L'.' && lower( image[image.size() - 3] ) == L'e' && lower( image[image.size() - 2] ) == L'x' &&
			     lower( image[image.size() - 1] ) == L'e' )
			{
				image.remove_suffix( 4 );
			}
			return image.size() == name.size() && std::ranges::equal( image, name, {}, lower, [&]( char c ) { return lower( static_cast<wchar_t>( static_cast<unsigned char>( c ) ) ); } );
		}

	} // namespace

	void InstanceLock::release() noexcept
	{
		if ( fd_ != -1 )
		{
			if ( held_ )
			{
				// Removed while still locked, as on other systems.
				if ( temporary_ )
				{
					DeleteFileW( file_.c_str() );
				}
				OVERLAPPED at{};
				at.OffsetHigh = 1;
				UnlockFileEx( handleOf( fd_ ), 0, 1, 0, &at );
			}
			CloseHandle( handleOf( fd_ ) );
			fd_ = -1;
		}
		held_ = false;
	}

	bool InstanceLock::retry()
	{
		if ( held_ )
		{
			return true;
		}
		// A byte far past the pid is locked, so the pid itself stays readable for whoever asks who holds the lock.
		OVERLAPPED at{};
		at.OffsetHigh = 1;
		for ( int attempt = 0;; ++attempt )
		{
			if ( fd_ == -1 )
			{
				// Not inherited (no security attributes): a program the daemon starts never keeps the lock.
				HANDLE file = CreateFileW( file_.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
				if ( file == INVALID_HANDLE_VALUE )
				{
					return false;
				}
				fd_ = descriptorOf( file );
			}
			if ( LockFileEx( handleOf( fd_ ), LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &at ) == FALSE )
			{
				return false;
			}
			// Locked after its holder removed it (a temporary lock): the path names another file now, or none.
			const Handle               named( CreateFileW( file_.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr ) );
			BY_HANDLE_FILE_INFORMATION mine{};
			BY_HANDLE_FILE_INFORMATION theirs{};
			if ( named && GetFileInformationByHandle( handleOf( fd_ ), &mine ) != FALSE && GetFileInformationByHandle( named.get(), &theirs ) != FALSE &&
			     mine.dwVolumeSerialNumber == theirs.dwVolumeSerialNumber && mine.nFileIndexHigh == theirs.nFileIndexHigh && mine.nFileIndexLow == theirs.nFileIndexLow )
			{
				break;
			}
			UnlockFileEx( handleOf( fd_ ), 0, 1, 0, &at );
			CloseHandle( handleOf( fd_ ) );
			fd_ = -1;
			if ( attempt == 2 )
			{
				return false;
			}
		}
		held_                   = true;
		const std::string   pid = std::to_string( GetCurrentProcessId() ) + "\n";
		const LARGE_INTEGER start{};
		DWORD               written = 0;
		if ( SetFilePointerEx( handleOf( fd_ ), start, nullptr, FILE_BEGIN ) != FALSE && SetEndOfFile( handleOf( fd_ ) ) != FALSE )
		{
			WriteFile( handleOf( fd_ ), pid.data(), static_cast<DWORD>( pid.size() ), &written, nullptr );
		}
		return true;
	}

	bool sameUser( int pid )
	{
		if ( pid <= 0 )
		{
			return false;
		}
		const Handle process( OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>( pid ) ) );
		if ( !process )
		{
			return false;
		}
		static const auto current = userOf( GetCurrentProcess() );
		const auto        user    = userOf( process.get() );
		return !user.empty() && user == current;
	}

	bool elevated( int pid )
	{
		const Handle process( OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>( pid ) ) );
		if ( !process )
		{
			return GetLastError() == ERROR_ACCESS_DENIED;
		}
		HANDLE token = nullptr;
		if ( OpenProcessToken( process.get(), TOKEN_QUERY, &token ) == FALSE )
		{
			return GetLastError() == ERROR_ACCESS_DENIED;
		}
		const Handle                                                                       owner( token );
		std::array<unsigned char, sizeof( TOKEN_MANDATORY_LABEL ) + SECURITY_MAX_SID_SIZE> buffer{};
		DWORD                                                                              size = 0;
		if ( GetTokenInformation( token, TokenIntegrityLevel, buffer.data(), static_cast<DWORD>( buffer.size() ), &size ) == FALSE )
		{
			return false;
		}
		PSID level = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>( buffer.data() )->Label.Sid;
		return *GetSidSubAuthority( level, static_cast<DWORD>( *GetSidSubAuthorityCount( level ) - 1 ) ) >= SECURITY_MANDATORY_HIGH_RID;
	}

	bool isRunning( int pid, std::string_view name )
	{
		if ( pid <= 0 )
		{
			return false;
		}
		const Handle process( OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>( pid ) ) );
		DWORD        code = 0;
		if ( !process || GetExitCodeProcess( process.get(), &code ) == FALSE || code != STILL_ACTIVE )
		{
			return false;
		}
		std::wstring image( 32768, L'\0' );
		auto         size = static_cast<DWORD>( image.size() );
		if ( QueryFullProcessImageNameW( process.get(), 0, image.data(), &size ) == FALSE )
		{
			return false;
		}
		image.resize( size );
		return matches( image, name ) && sameUser( pid );
	}

	std::vector<int> othersNamed( std::string_view name )
	{
		std::vector<int> found;
		const Handle     snapshot( CreateToolhelp32Snapshot( TH32CS_SNAPPROCESS, 0 ) );
		if ( !snapshot )
		{
			return found;
		}
		PROCESSENTRY32W entry{};
		entry.dwSize = sizeof( entry );
		for ( BOOL more = Process32FirstW( snapshot.get(), &entry ); more != FALSE; more = Process32NextW( snapshot.get(), &entry ) )
		{
			const auto pid = static_cast<int>( entry.th32ProcessID );
			if ( entry.th32ProcessID != GetCurrentProcessId() && matches( entry.szExeFile, name ) && isRunning( pid, name ) )
			{
				found.push_back( pid );
			}
		}
		return found;
	}

	bool terminate( int pid, std::string_view name, std::chrono::milliseconds grace )
	{
		if ( !isRunning( pid, name ) )
		{
			return true;
		}
		const Handle process( OpenProcess( PROCESS_TERMINATE | SYNCHRONIZE, FALSE, static_cast<DWORD>( pid ) ) );
		if ( !process )
		{
			return false;
		}
		// Windows has no SIGTERM. A daemon whose pipe is unknown here ends as it does when the user logs off.
		( void )EnumWindows(
				[]( HWND window, LPARAM wanted ) -> BOOL {
					DWORD owner = 0;
					( void )GetWindowThreadProcessId( window, &owner );
					if ( owner == static_cast<DWORD>( wanted ) )
					{
						( void )PostMessageW( window, WM_ENDSESSION, TRUE, 0 );
					}
					return TRUE;
				},
				static_cast<LPARAM>( pid )
		);
		if ( WaitForSingleObject( process.get(), static_cast<DWORD>( std::max<long long>( 0, grace.count() ) ) ) == WAIT_OBJECT_0 )
		{
			return true;
		}
		TerminateProcess( process.get(), 1 );
		return WaitForSingleObject( process.get(), 2000 ) == WAIT_OBJECT_0;
	}

	fs::path executable()
	{
		std::wstring path( MAX_PATH, L'\0' );
		while ( true )
		{
			const DWORD length = GetModuleFileNameW( nullptr, path.data(), static_cast<DWORD>( path.size() ) );
			if ( length == 0 )
			{
				return {};
			}
			if ( length < path.size() )
			{
				path.resize( length );
				return path;
			}
			path.resize( path.size() * 2 );
		}
	}

	bool executableReplaced()
	{
		FILETIME                  created{};
		FILETIME                  exited{};
		FILETIME                  kernel{};
		FILETIME                  user{};
		WIN32_FILE_ATTRIBUTE_DATA file{};
		if ( GetProcessTimes( GetCurrentProcess(), &created, &exited, &kernel, &user ) == FALSE || GetFileAttributesExW( executable().c_str(), GetFileExInfoStandard, &file ) == FALSE )
		{
			return false;
		}
		const auto ticks = []( const FILETIME& time ) { return ( static_cast<unsigned long long>( time.dwHighDateTime ) << 32U ) | time.dwLowDateTime; };
		// A second of slack; FILETIME counts 100 ns.
		return ticks( file.ftLastWriteTime ) > ticks( created ) + 10'000'000ULL;
	}

#else

	namespace
	{

	#ifdef __APPLE__
		std::optional<proc_bsdinfo> bsdInfo( int pid )
		{
			proc_bsdinfo info{};
			if ( ::proc_pidinfo( pid, PROC_PIDTBSDINFO, 0, &info, sizeof( info ) ) != static_cast<int>( sizeof( info ) ) )
			{
				return std::nullopt;
			}
			return info;
		}
	#else
		// The fields of /proc/<pid>/stat after the command name, which may itself contain spaces and parentheses.
		std::vector<std::string> statFields( int pid )
		{
			const std::string stat  = readFile( fs::path( "/proc" ) / std::to_string( pid ) / "stat" );
			const auto        close = stat.rfind( ')' );
			if ( close == std::string::npos )
			{
				return {};
			}
			std::vector<std::string> fields;
			std::istringstream       rest( stat.substr( close + 1 ) );
			for ( std::string field; rest >> field; )
			{
				fields.push_back( std::move( field ) );
			}
			return fields;
		}
	#endif

	} // namespace

	void InstanceLock::release() noexcept
	{
		if ( fd_ >= 0 )
		{
			// Removed while still locked: whoever opened it meanwhile and locks it next sees that it is gone (retry()).
			if ( held_ && temporary_ )
			{
				::unlink( file_.c_str() );
			}
			// Closing the descriptor releases the lock; a lasting lock's file stays so the next holder reuses it.
			::close( fd_ );
			fd_ = -1;
		}
		held_ = false;
	}

	bool InstanceLock::retry()
	{
		if ( held_ )
		{
			return true;
		}
		for ( int attempt = 0;; ++attempt )
		{
			if ( fd_ < 0 )
			{
				// Close-on-exec: an audio player started by the daemon must never keep holding the lock after it.
				fd_ = ::open( file_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600 ); // NOLINT(cppcoreguidelines-pro-type-vararg): open(2) takes the mode as a variadic argument
				if ( fd_ < 0 )
				{
					return false;
				}
			}
			if ( ::flock( fd_, LOCK_EX | LOCK_NB ) != 0 )
			{
				return false;
			}
			// Locked after its holder removed it (a temporary lock): the path names another file now, or none.
			struct stat mine{};
			struct stat theirs{};
			if ( ::fstat( fd_, &mine ) == 0 && ::lstat( file_.c_str(), &theirs ) == 0 && mine.st_dev == theirs.st_dev && mine.st_ino == theirs.st_ino )
			{
				break;
			}
			::close( fd_ );
			fd_ = -1;
			if ( attempt == 2 )
			{
				return false;
			}
		}
		held_                   = true;
		const std::string pid   = std::to_string( ::getpid() ) + "\n";
		const bool        wrote = ::ftruncate( fd_, 0 ) == 0 && ::pwrite( fd_, pid.data(), pid.size(), 0 ) == static_cast<ssize_t>( pid.size() );
		( void )wrote;
		return true;
	}

	#ifdef __APPLE__
	bool sameUser( int pid )
	{
		const auto info = pid > 0 ? bsdInfo( pid ) : std::nullopt;
		return info && info->pbi_uid == ::getuid();
	}

	bool isRunning( int pid, std::string_view name )
	{
		const auto info = pid > 0 ? bsdInfo( pid ) : std::nullopt;
		if ( !info || info->pbi_uid != ::getuid() || info->pbi_status == SZOMB )
		{
			return false;
		}
		// The kernel's name for a process is cut to 16 characters; its executable's file name is not.
		std::array<char, PROC_PIDPATHINFO_MAXSIZE> path{};
		return ::proc_pidpath( pid, path.data(), static_cast<std::uint32_t>( path.size() ) ) > 0 && fs::path( path.data() ).filename() == name;
	}

	std::vector<int> othersNamed( std::string_view name )
	{
		std::vector<int> pids( static_cast<std::size_t>( std::max( 0, ::proc_listallpids( nullptr, 0 ) ) ) + 64 );
		const int        count = ::proc_listallpids( pids.data(), static_cast<int>( pids.size() * sizeof( int ) ) );
		pids.resize( static_cast<std::size_t>( std::clamp( count, 0, static_cast<int>( pids.size() ) ) ) );
		std::erase_if( pids, [&]( int pid ) { return pid == ::getpid() || !isRunning( pid, name ); } );
		return pids;
	}
	#else
	bool sameUser( int pid )
	{
		if ( pid <= 0 )
		{
			return false;
		}
		struct stat info{};
		if ( ::stat( ( fs::path( "/proc" ) / std::to_string( pid ) ).c_str(), &info ) == 0 )
		{
			return info.st_uid == ::getuid();
		}
		// Without /proc (macOS, BSD) a process one may signal is one's own.
		std::error_code ec;
		return !fs::exists( "/proc/self", ec ) && ::kill( pid, 0 ) == 0;
	}

	bool isRunning( int pid, std::string_view name )
	{
		if ( pid <= 0 || !sameUser( pid ) )
		{
			return false;
		}
		const fs::path dir  = fs::path( "/proc" ) / std::to_string( pid );
		std::string    comm = readFile( dir / "comm" );
		while ( !comm.empty() && ( comm.back() == '\n' || comm.back() == ' ' ) )
		{
			comm.pop_back();
		}
		// The kernel keeps at most 15 characters of the name. Builds before 1.3.0 renamed their main thread, and so the
		// process ("daemon", "settings"): their executable tells them apart then (one replaced since has " (deleted)").
		if ( comm != name.substr( 0, 15 ) )
		{
			std::error_code ec;
			std::string     program = fs::read_symlink( dir / "exe", ec ).filename().string();
			if ( constexpr std::string_view deleted = " (deleted)"; program.ends_with( deleted ) )
			{
				program.resize( program.size() - deleted.size() );
			}
			if ( ec || program != name )
			{
				return false;
			}
		}
		const auto fields = statFields( pid );
		return !fields.empty() && fields.front() != "Z" && fields.front() != "X";
	}

	std::vector<int> othersNamed( std::string_view name )
	{
		std::vector<int> found;
		std::error_code  ec;
		for ( const auto& entry : fs::directory_iterator( "/proc", ec ) )
		{
			const std::string entry_name = entry.path().filename().string();
			int               pid        = 0;
			const auto [end, error]      = std::from_chars( entry_name.data(), entry_name.data() + entry_name.size(), pid );
			if ( error != std::errc() || end != entry_name.data() + entry_name.size() || pid == ::getpid() )
			{
				continue;
			}
			if ( isRunning( pid, name ) )
			{
				found.push_back( pid );
			}
		}
		return found;
	}
	#endif

	bool terminate( int pid, std::string_view name, std::chrono::milliseconds grace )
	{
		const auto gone = [&] { return !isRunning( pid, name ); };
		if ( gone() )
		{
			return true;
		}
		( void )::kill( pid, SIGTERM );
		// A stopped process only acts on SIGTERM once it runs again.
		( void )::kill( pid, SIGCONT );
		if ( waitFor( gone, grace ) )
		{
			return true;
		}
		( void )::kill( pid, SIGKILL );
		return waitFor( gone, std::chrono::seconds( 2 ) );
	}

	#ifdef __APPLE__
	fs::path executable()
	{
		std::uint32_t size = 0;
		( void )::_NSGetExecutablePath( nullptr, &size );
		std::string path( size, '\0' );
		if ( ::_NSGetExecutablePath( path.data(), &size ) != 0 )
		{
			return {};
		}
		path.resize( std::strlen( path.c_str() ) );
		std::error_code ec;
		auto            canonical = fs::canonical( path, ec );
		return ec ? fs::path( path ) : canonical;
	}

	bool executableReplaced()
	{
		struct stat info{};
		const auto  self = bsdInfo( ::getpid() );
		if ( !self || ::stat( programFile().c_str(), &info ) != 0 )
		{
			return false;
		}
		// Its change time too: a file moved into place keeps when it was written, not when it was moved.
		return std::max( info.st_mtimespec.tv_sec, info.st_ctimespec.tv_sec ) > static_cast<long long>( self->pbi_start_tvsec ) + 1;
	}
	#else
	fs::path executable()
	{
		std::error_code            ec;
		auto                       path    = fs::read_symlink( "/proc/self/exe", ec );
		std::string                native  = path.string();
		constexpr std::string_view deleted = " (deleted)";
		if ( native.ends_with( deleted ) )
		{
			native.resize( native.size() - deleted.size() );
			path = native;
		}
		return path;
	}

	bool executableReplaced()
	{
		// From an AppImage the executable is in its mount, which never changes: the AppImage file is what gets replaced.
		const fs::path  program = programFile();
		std::error_code ec;
		// A new file written in place of the old one leaves the running image unlinked.
		if ( program == executable() && fs::read_symlink( "/proc/self/exe", ec ).string().ends_with( " (deleted)" ) )
		{
			return true;
		}
		// Otherwise compare the file's modification time with when this process started.
		const auto         fields = statFields( ::getpid() );
		std::istringstream boot_info( readFile( "/proc/stat" ) );
		long long          boot_time = 0;
		for ( std::string line; std::getline( boot_info, line ); )
		{
			if ( line.starts_with( "btime " ) )
			{
				boot_time = parseInt<long long>( std::string_view( line ).substr( 6 ) );
			}
		}
		// Field 22 of stat (the 20th after the name and state) is the start time in clock ticks after boot.
		if ( fields.size() < 20 || boot_time == 0 )
		{
			return false;
		}
		const auto      ticks   = parseInt<long long>( fields[19] );
		const long long started = boot_time + ( ticks / std::max( 1L, ::sysconf( _SC_CLK_TCK ) ) );
		struct stat     info{};
		if ( ::stat( program.c_str(), &info ) != 0 )
		{
			return false;
		}
		// And its change time: a file moved into place keeps when it was written, not when it was moved.
		return std::max( info.st_mtim.tv_sec, info.st_ctim.tv_sec ) > started + 1;
	}
	#endif
#endif

#ifdef _WIN32
	std::wstring commandLine( const fs::path& program, std::span<const std::string> arguments )
	{
		const auto quoted = []( const std::wstring& argument ) {
			std::wstring out         = L"\"";
			std::size_t  backslashes = 0;
			for ( const wchar_t c : argument )
			{
				if ( c == L'\\' )
				{
					++backslashes;
					continue;
				}
				out.append( c == L'"' ? ( backslashes * 2 ) + 1 : backslashes, L'\\' );
				backslashes = 0;
				out.push_back( c );
			}
			out.append( backslashes * 2, L'\\' );
			out.push_back( L'"' );
			return out;
		};
		std::wstring line = quoted( program.wstring() );
		for ( const std::string& argument : arguments )
		{
			line.append( L" " ).append( quoted( fs::path( std::u8string( argument.begin(), argument.end() ) ).wstring() ) );
		}
		return line;
	}

	bool startDetached( const fs::path& program, std::span<const std::string> arguments )
	{
		if ( guarded() )
		{
			return false;
		}
		std::wstring        line = commandLine( program, arguments );
		STARTUPINFOW        startup{ .cb = sizeof( STARTUPINFOW ) };
		PROCESS_INFORMATION started{};
		if ( CreateProcessW( program.c_str(), line.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &startup, &started ) == FALSE )
		{
			return false;
		}
		CloseHandle( started.hThread );
		CloseHandle( started.hProcess );
		return true;
	}

	Child::Child( const fs::path& program, std::span<const std::string> arguments, std::span<const std::string> environment )
	{
		if ( guarded() )
		{
			return;
		}
		std::wstring              line = commandLine( program, arguments );
		std::vector<std::wstring> added;
		std::ranges::transform( environment, std::back_inserter( added ), []( const std::string& variable ) { return fs::path( std::u8string( variable.begin(), variable.end() ) ).wstring(); } );
		// The added variables ("NAME=value", each ended by a null), then this process's own but for those, and another null.
		std::wstring block;
		for ( const std::wstring& variable : added )
		{
			block.append( variable ).push_back( L'\0' );
		}
		if ( wchar_t* const all = GetEnvironmentStringsW(); all != nullptr )
		{
			for ( const wchar_t* own = all; *own != L'\0'; own += std::wcslen( own ) + 1 )
			{
				if ( std::ranges::none_of( added, [&]( const std::wstring& variable ) { return _wcsnicmp( own, variable.c_str(), variable.find( L'=' ) + 1 ) == 0; } ) )
				{
					block.append( own ).push_back( L'\0' );
				}
			}
			FreeEnvironmentStringsW( all );
		}
		block.push_back( L'\0' );

		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
		limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		job_                                    = CreateJobObjectW( nullptr, nullptr );
		STARTUPINFOW        startup{ .cb = sizeof( STARTUPINFOW ) };
		PROCESS_INFORMATION started{};
		// Suspended until it is in the job, which ends it when the last handle to the job closes.
		if ( job_ == nullptr || SetInformationJobObject( job_, JobObjectExtendedLimitInformation, &limits, sizeof( limits ) ) == FALSE ||
		     CreateProcessW( program.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | BELOW_NORMAL_PRIORITY_CLASS, block.data(), nullptr, &startup, &started ) == FALSE )
		{
			end();
			return;
		}
		process_ = started.hProcess;
		pid_     = static_cast<int>( started.dwProcessId );
		if ( AssignProcessToJobObject( job_, process_ ) == FALSE )
		{
			end();
		}
		else
		{
			ResumeThread( started.hThread );
		}
		CloseHandle( started.hThread );
	}

	bool Child::running() noexcept
	{
		return process_ != nullptr && WaitForSingleObject( process_, 0 ) == WAIT_TIMEOUT;
	}

	void Child::end() noexcept
	{
		if ( process_ != nullptr )
		{
			TerminateProcess( process_, 1 );
			CloseHandle( process_ );
		}
		if ( job_ != nullptr )
		{
			CloseHandle( job_ );
		}
		process_ = nullptr;
		job_     = nullptr;
		pid_     = 0;
	}

	fs::path findProgram( std::string_view name )
	{
		const std::wstring wide = fs::path( std::u8string( name.begin(), name.end() ) ).wstring();
		std::wstring       found( MAX_PATH, L'\0' );
		const DWORD        length = SearchPathW( nullptr, wide.c_str(), L".exe", static_cast<DWORD>( found.size() ), found.data(), nullptr );
		if ( length == 0 || length >= found.size() )
		{
			return {};
		}
		found.resize( length );
		return found;
	}

	int run( const fs::path& program, std::span<const std::string> arguments, bool quiet )
	{
		if ( guarded() )
		{
			return -1;
		}
		std::wstring        line = commandLine( program, arguments );
		STARTUPINFOW        startup{ .cb = sizeof( STARTUPINFOW ) };
		PROCESS_INFORMATION started{};
		if ( CreateProcessW( program.c_str(), line.data(), nullptr, nullptr, FALSE, quiet ? CREATE_NO_WINDOW : 0, nullptr, nullptr, &startup, &started ) == FALSE )
		{
			return -1;
		}
		CloseHandle( started.hThread );
		const Handle process( started.hProcess );
		DWORD        code = 0;
		if ( WaitForSingleObject( process.get(), INFINITE ) != WAIT_OBJECT_0 || GetExitCodeProcess( process.get(), &code ) == FALSE )
		{
			return -1;
		}
		return static_cast<int>( code );
	}
#else
	namespace
	{

		// argv for exec: pointers into `owned`, which has to outlive it.
		std::vector<char*> argumentVector( const std::string& path, std::vector<std::string>& owned )
		{
			std::vector<char*> argv{ const_cast<char*>( path.c_str() ) };
			for ( std::string& argument : owned )
			{
				argv.push_back( argument.data() );
			}
			argv.push_back( nullptr );
			return argv;
		}

		void discardOutput() noexcept
		{
			const int null = ::open( "/dev/null", O_RDWR ); // NOLINT(cppcoreguidelines-pro-type-vararg): open(2) is variadic
			if ( null >= 0 )
			{
				::dup2( null, 0 );
				::dup2( null, 1 );
				::dup2( null, 2 );
			}
		}

	} // namespace

	Child::Child( const fs::path& program, std::span<const std::string> arguments, std::span<const std::string> environment )
	{
		if ( guarded() )
		{
			return;
		}
		// Everything the child needs is made before fork: only async-signal-safe calls come between it and exec.
		const std::string        path = program.string();
		std::vector<std::string> owned( arguments.begin(), arguments.end() );
		std::vector<char*>       argv = argumentVector( path, owned );
		std::vector<std::string> added( environment.begin(), environment.end() );
		std::vector<char*>       variables;
		// The first of two with the same name counts.
		const auto replaced = [&]( std::string_view own ) { return std::ranges::any_of( added, [&]( std::string_view variable ) { return own.starts_with( variable.substr( 0, variable.find( '=' ) + 1 ) ); } ); };
		for ( char** own = environ; own != nullptr && *own != nullptr; ++own )
		{
			if ( !replaced( *own ) )
			{
				variables.push_back( *own );
			}
		}
		for ( std::string& variable : added )
		{
			variables.push_back( variable.data() );
		}
		variables.push_back( nullptr );
		sigset_t none{};
		sigemptyset( &none );
		const pid_t parent = ::getpid();
		const pid_t child  = ::fork();
		if ( child == 0 )
		{
			::sigprocmask( SIG_SETMASK, &none, nullptr );
			( void )::signal( SIGPIPE, SIG_DFL );
	#ifdef __linux__
			// shortcut: on macOS a crash of this process leaves it running; there it goes with the session.
			( void )::prctl( PR_SET_PDEATHSIG, SIGKILL ); // NOLINT(cppcoreguidelines-pro-type-vararg): prctl(2) is variadic
	#endif
			if ( ::getppid() != parent )
			{
				::_exit( 1 );
			}
			// Behind whatever is on screen.
			( void )::setpriority( PRIO_PROCESS, 0, 5 );
			discardOutput();
			for ( int fd = 3; fd < 1024; ++fd )
			{
				::close( fd );
			}
			::execve( argv[0], argv.data(), variables.data() );
			::_exit( 127 );
		}
		pid_ = child > 0 ? child : 0;
	}

	bool Child::running() noexcept
	{
		if ( pid_ <= 0 )
		{
			return false;
		}
		int status = 0;
		if ( ::waitpid( pid_, &status, WNOHANG ) == 0 )
		{
			return true;
		}
		pid_ = 0;
		return false;
	}

	void Child::end() noexcept
	{
		if ( pid_ > 0 )
		{
			::kill( pid_, SIGKILL );
			while ( ::waitpid( pid_, nullptr, 0 ) < 0 && errno == EINTR )
			{
			}
		}
		pid_ = 0;
	}

	fs::path findProgram( std::string_view name )
	{
		const char*      path        = std::getenv( "PATH" );
		std::string_view directories = path != nullptr ? path : "/usr/local/bin:/usr/bin:/bin";
		while ( !directories.empty() )
		{
			const auto     colon     = directories.find( ':' );
			const fs::path directory = directories.substr( 0, colon );
			directories              = colon == std::string_view::npos ? std::string_view() : directories.substr( colon + 1 );
			const fs::path candidate = directory / name;
			if ( !directory.empty() && ::access( candidate.c_str(), X_OK ) == 0 )
			{
				if ( std::error_code ec; fs::is_regular_file( candidate, ec ) )
				{
					return candidate;
				}
			}
		}
		return {};
	}

	int run( const fs::path& program, std::span<const std::string> arguments, bool quiet )
	{
		if ( guarded() )
		{
			return -1;
		}
		// Everything the child needs is made before fork: only async-signal-safe calls come between it and exec.
		const std::string        path = program.string();
		std::vector<std::string> owned( arguments.begin(), arguments.end() );
		std::vector<char*>       argv  = argumentVector( path, owned );
		const pid_t              child = ::fork();
		if ( child < 0 )
		{
			return -1;
		}
		if ( child == 0 )
		{
			if ( quiet )
			{
				discardOutput();
			}
			::execv( argv[0], argv.data() );
			::_exit( 127 );
		}
		int status = 0;
		while ( ::waitpid( child, &status, 0 ) < 0 )
		{
			if ( errno != EINTR )
			{
				return -1;
			}
		}
		return WIFEXITED( status ) ? WEXITSTATUS( status ) : -1;
	}

	bool startDetached( const fs::path& program, std::span<const std::string> arguments )
	{
		if ( guarded() )
		{
			return false;
		}
		// Everything the child needs is made before fork: only async-signal-safe calls come between it and exec.
		const std::string        path = program.string();
		std::vector<std::string> owned( arguments.begin(), arguments.end() );
		std::vector<char*>       argv = argumentVector( path, owned );
		sigset_t                 none{};
		sigemptyset( &none );
		// A pipe the AppImage's runtime leaves open to its programs keeps the mount. A new copy has a mount of its own,
		// and with that pipe it would keep this one, and the replaced file, until it ends.
		const char* appimage = std::getenv( "APPIMAGE" );
		const bool  own_copy = appimage != nullptr && path == appimage;
		// Forked twice: the grandchild belongs to init, so it is reaped by it and not left a zombie here.
		const pid_t child = ::fork();
		if ( child < 0 )
		{
			return false;
		}
		if ( child == 0 )
		{
			::setsid();
			const pid_t grandchild = ::fork();
			if ( grandchild == 0 )
			{
				// The daemon blocks its termination signals and ignores SIGPIPE; the program must not inherit that.
				::sigprocmask( SIG_SETMASK, &none, nullptr );
				( void )::signal( SIGPIPE, SIG_DFL );
				discardOutput();
				for ( int fd = 3; own_copy && fd < 1024; ++fd )
				{
					::close( fd );
				}
				::execv( argv[0], argv.data() );
				::_exit( 127 );
			}
			::_exit( grandchild < 0 ? 1 : 0 );
		}
		int status = 0;
		while ( ::waitpid( child, &status, 0 ) < 0 && errno == EINTR )
		{
		}
		return WIFEXITED( status ) && WEXITSTATUS( status ) == 0 && ::access( path.c_str(), X_OK ) == 0;
	}
#endif

	fs::path programFile()
	{
		const char* appimage = std::getenv( "APPIMAGE" );
		return appimage != nullptr && *appimage != '\0' ? fs::path( appimage ) : executable();
	}

	void forgetForeignAppImage()
	{
#ifdef __linux__
		const char*     dir = std::getenv( "APPDIR" );
		std::error_code ec;
		// /proc/self/exe is canonical; APPDIR is "$TMPDIR/.mount_X" as given.
		const fs::path root   = dir != nullptr && *dir != '\0' ? fs::weakly_canonical( dir, ec ) : fs::path();
		const fs::path inside = root.empty() || ec ? fs::path() : executable().lexically_relative( root );
		if ( inside.empty() || *inside.begin() == ".." )
		{
			::unsetenv( "APPIMAGE" );
			::unsetenv( "APPDIR" );
			::unsetenv( "ARGV0" );
		}
#endif
	}

	bool replacementReady( std::optional<fs::file_time_type>& seen )
	{
		if ( !executableReplaced() )
		{
			seen.reset();
			return false;
		}
		std::error_code ec;
		const fs::path  program    = programFile();
		const auto      written    = fs::last_write_time( program, ec );
		const bool      executable = !ec && ( fs::status( program, ec ).permissions() & fs::perms::owner_exec ) != fs::perms::none;
		const bool      settled    = seen == written;
		seen                       = written;
		return settled && executable && !ec;
	}

	Child::~Child()
	{
		end();
	}

	Child::Child( Child&& other ) noexcept :
		pid_( std::exchange( other.pid_, 0 ) ),
		process_( std::exchange( other.process_, nullptr ) ),
		job_( std::exchange( other.job_, nullptr ) )
	{
	}

	Child& Child::operator=( Child&& other ) noexcept
	{
		if ( this != &other )
		{
			end();
			pid_     = std::exchange( other.pid_, 0 );
			process_ = std::exchange( other.process_, nullptr );
			job_     = std::exchange( other.job_, nullptr );
		}
		return *this;
	}

	fs::path sibling( std::string_view name )
	{
#ifdef _WIN32
		const std::string file = std::string( name ) + ".exe";
#else
		const std::string file( name );
#endif
		const fs::path here = executable().parent_path();
		std::string    folder( name.starts_with( "lexiglance" ) ? name.substr( 10 ) : name );
		if ( folder.empty() )
		{
			folder = "gui";
		}
		else if ( folder == "d" )
		{
			folder = "daemon";
		}
		const std::vector<fs::path> candidates{
			here / file,
			here.parent_path() / folder / file,
#ifdef __APPLE__
			// In Lexiglance.app the daemon is an app of its own, Contents/Helpers/lexiglanced.app, so that opening Lexiglance
			// starts the settings application even while the daemon runs: from there, and back.
			here.parent_path() / "Helpers" / ( file + ".app" ) / "Contents" / "MacOS" / file,
			here.parent_path().parent_path().parent_path().parent_path() / "MacOS" / file,
#endif
		};
		for ( const fs::path& candidate : candidates )
		{
			if ( std::error_code ec; fs::is_regular_file( candidate, ec ) )
			{
				return candidate;
			}
		}
		return {};
	}

} // namespace lexiglance::process
