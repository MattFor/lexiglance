#include <lexiglance/core/Paths.h>

#include <lexiglance/core/Hash.h>
#include <lexiglance/core/Process.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <string_view>

#ifdef _WIN32
	#include <fstream>
	#include <iomanip>
#else
	#include <sys/stat.h>
	#include <unistd.h>
#endif

namespace lexiglance::paths
{

	namespace
	{

		namespace fs = std::filesystem;

		fs::path env( const char* name )
		{
			const char* value = std::getenv( name );
			return value != nullptr && *value != '\0' ? fs::path( value ) : fs::path();
		}

#ifndef _WIN32
		fs::path home()
		{
			return env( "HOME" );
		}
#endif

		fs::path portableRoot()
		{
			return env( "LEXIGLANCE_HOME" );
		}

		// Resolves a base directory: the portable root wins, then the platform variable, then the fallback below $HOME.
		fs::path resolve( std::string_view portable_sub, [[maybe_unused]] const char* xdg_variable, [[maybe_unused]] std::string_view xdg_fallback )
		{
			if ( const auto root = portableRoot(); !root.empty() )
			{
				return root / portable_sub;
			}

#ifdef _WIN32
			// Settings roam with the profile; dictionaries and OCR models are large and stay on this machine.
			const bool roaming = portable_sub == "config";
			return env( roaming ? "APPDATA" : "LOCALAPPDATA" ) / "Lexiglance" / portable_sub;
#elifdef __APPLE__
			if ( portable_sub == "cache" )
			{
				return home() / "Library" / "Caches" / "Lexiglance";
			}
			return home() / "Library" / "Application Support" / "Lexiglance" / portable_sub;
#else
			auto base = env( xdg_variable );
			if ( base.empty() || base.is_relative() )
			{
				base = home() / xdg_fallback;
			}
			return base / "lexiglance";
#endif
		}

#ifndef _WIN32
		// In /tmp a name may be another user's, or their symlink.
		bool ownDirectory( const fs::path& dir )
		{
			struct stat link{};
			struct stat target{};
			return ::lstat( dir.c_str(), &link ) == 0 && ::stat( dir.c_str(), &target ) == 0 && S_ISDIR( target.st_mode ) && link.st_uid == ::getuid() && target.st_uid == ::getuid();
		}
#endif

	} // namespace

	fs::path configDir()
	{
		return resolve( "config", "XDG_CONFIG_HOME", ".config" );
	}

	fs::path dataDir()
	{
		return resolve( "data", "XDG_DATA_HOME", ".local/share" );
	}

	fs::path cacheDir()
	{
		return resolve( "cache", "XDG_CACHE_HOME", ".cache" );
	}

	fs::path stateDir()
	{
		return resolve( "state", "XDG_STATE_HOME", ".local/state" );
	}

	fs::path runtimeDir()
	{
		if ( const auto root = portableRoot(); !root.empty() )
		{
			return root / "run";
		}
#ifdef _WIN32
		return cacheDir() / "run";
#elifdef __APPLE__
		// Not in $TMPDIR, which macOS clears of files older than three days every night, a running daemon's socket included.
		return home() / "Library" / "Application Support" / "Lexiglance" / "run";
#else
		if ( auto runtime = env( "XDG_RUNTIME_DIR" ); !runtime.empty() )
		{
			return runtime / "lexiglance";
		}
		auto            shared = fs::temp_directory_path() / ( "lexiglance-" + std::to_string( ::getuid() ) );
		std::error_code ec;
		// Another account that takes the name first must not keep the daemon from starting.
		return fs::exists( fs::symlink_status( shared, ec ) ) && !ownDirectory( shared ) ? stateDir() / "run" : shared;
#endif
	}

	fs::path configFile()
	{
		return configDir() / "config.json";
	}

	fs::path dictionariesDir()
	{
		return dataDir() / "dictionaries";
	}

	fs::path ocrDir()
	{
		return dataDir() / "ocr";
	}

	fs::path onnxRuntimeDir()
	{
		return ( process::guarded() ? process::executable().parent_path() : ocrDir() ) / "runtime";
	}

	fs::path downloadsDir()
	{
		return cacheDir() / "downloads";
	}

	fs::path addonDictionariesDir()
	{
		return dataDir() / "language-addon-dictionaries";
	}

	bool isDownload( const fs::path& file )
	{
		std::error_code ec;
		const fs::path  parent = fs::canonical( file, ec ).parent_path();
		return !parent.empty() && ( parent == fs::canonical( downloadsDir(), ec ) || parent == fs::canonical( addonDictionariesDir(), ec ) );
	}

	fs::path translationDir()
	{
		return dataDir() / "translation";
	}

#ifdef _WIN32
	fs::path endpointFile()
	{
		return runtimeDir() / "endpoint";
	}

	std::string usualEndpoint()
	{
		const auto user = env( "USERNAME" );
		// A home of its own (LEXIGLANCE_HOME) has a daemon of its own, as its socket below that home does elsewhere.
		// Hashed the way Windows compares paths: C:\x, c:\X\ and C:/x are one home and one daemon.
		std::string root = portableRoot().lexically_normal().generic_string();
		while ( root.size() > 3 && root.ends_with( '/' ) )
		{
			root.pop_back();
		}
		std::ranges::transform( root, root.begin(), []( unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
		return "\\\\.\\pipe\\lexiglance-" + user.string() + ( root.empty() ? std::string() : std::format( "-{:08x}", static_cast<std::uint32_t>( hash64( root ) ) ) );
	}
#endif

	std::string ipcEndpoint()
	{
#ifdef _WIN32
		// Digits and nothing else: programs of the user can write the file, and one that runs as administrator reads it.
		std::string   digits;
		std::ifstream file( endpointFile() );
		file >> std::setw( 17 ) >> digits;
		const bool moved = digits.size() == 16 && std::ranges::all_of( digits, []( unsigned char c ) { return std::isxdigit( c ) != 0; } );
		return usualEndpoint() + ( moved ? "-" + digits : std::string() );
#else
		// sockaddr_un holds at most 107 bytes; deep runtime directories fall back to a short, stable temp path.
		auto socket = runtimeDir() / "daemon.sock";
		if ( socket.native().size() >= 100 )
		{
			const auto id = static_cast<std::uint32_t>( hash64( runtimeDir().native() ) );
			socket        = fs::temp_directory_path() / std::format( "lexiglance-{}-{:08x}", ::getuid(), id ) / "daemon.sock";
		}
		return socket.string();
#endif
	}

	namespace
	{

		std::string lowerName( const fs::path& path )
		{
			std::string name = path.filename().string();
			std::ranges::transform( name, name.begin(), []( unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
			return name;
		}

		bool appImageFolderName( const fs::path& folder )
		{
			const auto name = lowerName( folder );
			return name == "applications" || name == "appimages";
		}

		// What a folder holds besides Lexiglance's own files (the AppImage, an update downloading beside it).
		std::ptrdiff_t othersIn( const fs::path& folder )
		{
			std::error_code ec;
			return std::ranges::count_if( fs::directory_iterator( folder, ec ), []( const fs::directory_entry& entry ) { return !lowerName( entry.path() ).starts_with( "lexiglance" ); } );
		}

	} // namespace

	fs::path appImageFolder( const fs::path& home )
	{
		fs::path        best = home / "Applications";
		std::ptrdiff_t  most = -1;
		std::error_code ec;
		for ( const auto& entry : fs::directory_iterator( home, ec ) )
		{
			if ( !entry.is_directory( ec ) || !appImageFolderName( entry.path() ) )
			{
				continue;
			}
			if ( const auto others = othersIn( entry.path() ); others > most )
			{
				most = others;
				best = entry.path();
			}
		}
		return best;
	}

	fs::path appImageDestination( const fs::path& appimage, const fs::path& home )
	{
		std::error_code ec;
		const fs::path  from   = appimage.parent_path();
		const fs::path  folder = appImageFolder( home );
		if ( fs::weakly_canonical( from.parent_path(), ec ) != fs::weakly_canonical( home, ec ) || !appImageFolderName( from ) || othersIn( from ) > 0 || othersIn( folder ) == 0 || fs::exists( folder / appimage.filename(), ec ) )
		{
			return {};
		}
		return folder / appimage.filename();
	}

	Result<> ensureDirectory( const fs::path& dir, bool owner_only )
	{
		std::error_code ec;
		fs::create_directories( dir, ec );
		if ( ec )
		{
			return fail( "cannot create {}: {}", dir.string(), ec.message() );
		}
		if ( owner_only )
		{
#ifndef _WIN32
			if ( !ownDirectory( dir ) )
			{
				return fail( "{} is not a directory of this user", dir.string() );
			}
#endif
			fs::permissions( dir, fs::perms::owner_all, fs::perm_options::replace, ec );
			if ( ec )
			{
				return fail( "cannot restrict {}: {}", dir.string(), ec.message() );
			}
		}
		return {};
	}

	void keepPrivate()
	{
		for ( const auto& dir : { configDir(), stateDir() } )
		{
			// Fails for a folder of another account, whose mode is not for this one to change.
			( void )ensureDirectory( dir, true );
		}
	}

} // namespace lexiglance::paths
