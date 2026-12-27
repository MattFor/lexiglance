#ifndef LEXIGLANCE_CORE_ZIP_H
#define LEXIGLANCE_CORE_ZIP_H

#include <lexiglance/core/Error.h>
#include <lexiglance/core/MappedFile.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lexiglance
{

	// Memory mapped ZIP reader (stored and deflate entries, ZIP64). `read` is const and safe to call concurrently.
	class ZipArchive
	{
	public:
		struct Entry
		{
			std::string   name;
			std::uint64_t compressed_size = 0;
			std::uint64_t size            = 0;
			std::uint64_t header_offset   = 0;
			std::uint32_t crc32           = 0;
			std::uint16_t method          = 0;
			std::uint16_t flags           = 0;
		};

		[[nodiscard]] static Result<ZipArchive> open( const std::filesystem::path& path );
		// One in memory, which must outlive it; `name` is for errors.
		[[nodiscard]] static Result<ZipArchive> of( std::string_view data, std::string_view name );

		[[nodiscard]] std::span<const Entry> entries() const noexcept
		{
			return entries_;
		}

		[[nodiscard]] const Entry* find( std::string_view name ) const noexcept;

		[[nodiscard]] Result<std::string> read( const Entry& entry ) const;

		// Writes the entry to `path` piece by piece, for one too large to hold in memory (a model). What is there after a
		// failure is not the entry.
		[[nodiscard]] Result<> extract( const Entry& entry, const std::filesystem::path& path ) const;

	private:
		// The entry's bytes as they are packed, once its header and sizes make sense.
		[[nodiscard]] Result<std::string_view> packed( const Entry& entry ) const;

		MappedFile         file_;
		std::string_view   data_;
		std::vector<Entry> entries_;
	};

	// Writes a ZIP with stored (uncompressed) entries, straight to disk. Enough for bug-report bundles and language
	// add-ons; not a general archiver (4 GiB at most). close() puts the file in place, whole; without it nothing is left.
	class ZipWriter
	{
	public:
		explicit ZipWriter( std::filesystem::path path );
		~ZipWriter();

		ZipWriter( const ZipWriter& )            = delete;
		ZipWriter& operator=( const ZipWriter& ) = delete;

		[[nodiscard]] Result<> add( std::string_view name, std::span<const std::byte> data );
		[[nodiscard]] Result<> addFile( std::string_view name, const std::filesystem::path& file );
		[[nodiscard]] Result<> close();

	private:
		struct Item
		{
			std::string   name;
			std::uint32_t crc32               = 0;
			std::uint32_t size                = 0;
			std::uint32_t local_header_offset = 0;
		};

		// Writes the header of the entry whose `size` bytes come next.
		[[nodiscard]] Result<> begin( std::string_view name, std::uint32_t crc32, std::uint64_t size );

		std::filesystem::path path_;
		std::filesystem::path partial_;
		std::ofstream         out_;
		std::uint64_t         written_ = 0;
		std::vector<Item>     items_;
		bool                  closed_ = false;
	};

} // namespace lexiglance

#endif // LEXIGLANCE_CORE_ZIP_H
