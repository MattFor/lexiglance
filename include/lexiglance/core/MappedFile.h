#ifndef LEXIGLANCE_CORE_MAPPEDFILE_H
#define LEXIGLANCE_CORE_MAPPEDFILE_H

#include <lexiglance/core/Error.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace lexiglance
{

	// Read-only mapping of a whole file. Opening is O(1) and only pages touched by lookups are ever read.
	class MappedFile
	{
	public:
		MappedFile() noexcept = default;
		~MappedFile();

		MappedFile( const MappedFile& )            = delete;
		MappedFile& operator=( const MappedFile& ) = delete;

		MappedFile( MappedFile&& other ) noexcept;
		MappedFile& operator=( MappedFile&& other ) noexcept;

		[[nodiscard]] static Result<MappedFile> open( const std::filesystem::path& path );

		[[nodiscard]] const char* data() const noexcept
		{
			return static_cast<const char*>( data_ );
		}

		[[nodiscard]] std::size_t size() const noexcept
		{
			return size_;
		}

		[[nodiscard]] std::string_view view() const noexcept
		{
			return { data(), size_ };
		}

		// Non-blocking kernel read-ahead of a byte range.
		void prefetch( std::size_t offset, std::size_t length ) const noexcept;

		void adviseRandom() const noexcept;

	private:
		void reset() noexcept;

		void*       data_ = nullptr;
		std::size_t size_ = 0;
#ifdef _WIN32
		void* mapping_ = nullptr;
#endif
	};

	// Pages of mapped files wanted next. Read by page faults, each would wait for the disk after the one before it; the
	// disk reads them at the same time when it is asked for all at once.
	class ReadAhead
	{
	public:
		template <typename T>
		void add( std::span<const T> wanted )
		{
			addPages( std::as_bytes( wanted ) );
		}

		// Asks for what was added and is not in memory; does not wait for it. Windows and macOS are left to their page
		// faults.
		void start();

	private:
		void addPages( std::span<const std::byte> wanted );

		std::vector<const std::byte*> pages_;
	};

	// Removing or replacing a file that may be mapped (a dictionary the daemon has open). Windows refuses to delete a
	// mapped file but lets it be renamed: it is moved aside under a ".removed" name and deleted once nothing maps it any
	// more, by sweepRemoved(). Elsewhere these are a plain remove and rename.
	[[nodiscard]] Result<> removeMapped( const std::filesystem::path& path );
	[[nodiscard]] Result<> replaceMapped( const std::filesystem::path& from, const std::filesystem::path& to );
	void                   sweepRemoved( const std::filesystem::path& directory );

} // namespace lexiglance

#endif // LEXIGLANCE_CORE_MAPPEDFILE_H
