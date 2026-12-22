#include <std_include.hpp>

#include "zip.hpp"
#include "crc32.hpp"
#include "finally.hpp"

namespace utils::zip
{
	namespace
	{
		constexpr uint32_t eocd_signature = 0x06054b50;
		constexpr uint32_t central_signature = 0x02014b50;
		constexpr uint32_t local_signature = 0x04034b50;

		constexpr size_t eocd_size = 22;
		constexpr size_t central_size = 46;
		constexpr size_t local_size = 30;

		constexpr uint16_t flag_encrypted = 0x1;

		constexpr uint32_t max_entry_size = 1024u * 1024u * 1024u;

		constexpr uint16_t flag_utf8 = 0x800;
		constexpr uint16_t version_needed = 20;
		constexpr uint16_t method_deflate = 8;
		constexpr uint32_t directory_attribute = 0x10;

		constexpr size_t chunk_size = 256 * 1024;

		// little endian record
		class record
		{
		public:
			record& u16(const uint32_t value)
			{
				data_.push_back(static_cast<char>(value));
				data_.push_back(static_cast<char>(value >> 8));
				return *this;
			}

			record& u32(const uint32_t value)
			{
				return u16(value & 0xFFFF).u16(value >> 16);
			}

			const std::string& data() const
			{
				return data_;
			}

		private:
			std::string data_;
		};

		uint32_t to_u32(const uint64_t value)
		{
			// the maximum value is reserved for zip64
			if (value >= 0xFFFFFFFF)
			{
				throw std::runtime_error("The zip archive is over 4 GB");
			}
			return static_cast<uint32_t>(value);
		}

		// DOS date in the high half, DOS time in the low half
		uint32_t to_dos_time(const FILETIME& time)
		{
			// FileTimeToLocalFileTime would apply today's daylight saving offset to every date
			SYSTEMTIME utc{}, local_time{};
			FILETIME local{};
			WORD date = 0, clock = 0;
			if (!FileTimeToSystemTime(&time, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local_time)
				|| !SystemTimeToFileTime(&local_time, &local) || !FileTimeToDosDateTime(&local, &date, &clock))
			{
				return (1 << 21) | (1 << 16); // 1980-01-01
			}
			return (static_cast<uint32_t>(date) << 16) | clock;
		}

		uint32_t dos_time_now()
		{
			FILETIME now{};
			GetSystemTimeAsFileTime(&now);
			return to_dos_time(now);
		}

		struct entry
		{
			std::string name;
			uint16_t flags;
			uint16_t method;
			uint32_t crc;
			uint32_t compressed_size;
			uint32_t size;
			uint32_t local_offset;
		};

		class reader
		{
		public:
			explicit reader(const std::vector<uint8_t>& data) : data_(data)
			{
			}

			uint16_t u16(const size_t offset) const
			{
				check(offset, 2);
				return static_cast<uint16_t>(data_[offset] | (data_[offset + 1] << 8));
			}

			uint32_t u32(const size_t offset) const
			{
				check(offset, 4);
				return static_cast<uint32_t>(data_[offset])
					| (static_cast<uint32_t>(data_[offset + 1]) << 8)
					| (static_cast<uint32_t>(data_[offset + 2]) << 16)
					| (static_cast<uint32_t>(data_[offset + 3]) << 24);
			}

			const uint8_t* at(const size_t offset, const size_t length) const
			{
				check(offset, length);
				return data_.data() + offset;
			}

			size_t size() const
			{
				return data_.size();
			}

		private:
			void check(const size_t offset, const size_t length) const
			{
				if (offset > data_.size() || length > data_.size() - offset)
				{
					throw std::runtime_error("Corrupt zip archive");
				}
			}

			const std::vector<uint8_t>& data_;
		};

		std::vector<uint8_t> read_all(const std::filesystem::path& path)
		{
			std::ifstream stream(path, std::ios::binary | std::ios::ate);
			if (!stream)
			{
				throw std::runtime_error("Could not open archive");
			}

			const auto size = static_cast<size_t>(stream.tellg());
			stream.seekg(0);

			std::vector<uint8_t> data(size);
			if (size && !stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size)))
			{
				throw std::runtime_error("Could not read archive");
			}

			return data;
		}

		std::vector<entry> read_directory(const reader& zip)
		{
			if (zip.size() < eocd_size)
			{
				throw std::runtime_error("Invalid zip archive");
			}

			// the record sits at the end, followed only by an optional comment (max 64 KiB)
			const auto lowest = zip.size() > eocd_size + 0xFFFF ? zip.size() - eocd_size - 0xFFFF : 0;

			size_t eocd = std::string::npos;
			for (size_t i = zip.size() - eocd_size + 1; i-- > lowest;)
			{
				if (zip.u32(i) == eocd_signature)
				{
					eocd = i;
					break;
				}
			}

			if (eocd == std::string::npos)
			{
				throw std::runtime_error("Invalid zip archive");
			}

			const auto count = zip.u16(eocd + 10);
			const auto offset = zip.u32(eocd + 16);

			if (count == 0xFFFF || offset == 0xFFFFFFFF)
			{
				throw std::runtime_error("Zip64 archives are not supported");
			}

			std::vector<entry> entries;
			entries.reserve(count);

			size_t position = offset;

			for (uint16_t i = 0; i < count; ++i)
			{
				if (zip.u32(position) != central_signature)
				{
					throw std::runtime_error("Corrupt zip archive");
				}

				const auto name_length = zip.u16(position + 28);
				const auto extra_length = zip.u16(position + 30);
				const auto comment_length = zip.u16(position + 32);

				const auto* name = zip.at(position + central_size, name_length);

				entries.push_back({
					std::string(reinterpret_cast<const char*>(name), name_length),
					zip.u16(position + 8),
					zip.u16(position + 10),
					zip.u32(position + 16),
					zip.u32(position + 20),
					zip.u32(position + 24),
					zip.u32(position + 42)
				});

				position += central_size + name_length + extra_length + comment_length;
			}

			return entries;
		}

		std::vector<uint8_t> read_entry(const reader& zip, const entry& item)
		{
			if (item.flags & flag_encrypted)
			{
				throw std::runtime_error("Encrypted zip entries are not supported");
			}

			if (item.size > max_entry_size)
			{
				throw std::runtime_error("Zip entry is too large");
			}

			if (zip.u32(item.local_offset) != local_signature)
			{
				throw std::runtime_error("Corrupt zip archive");
			}

			const auto name_length = zip.u16(item.local_offset + 26);
			const auto extra_length = zip.u16(item.local_offset + 28);
			const auto data_offset = static_cast<size_t>(item.local_offset) + local_size + name_length + extra_length;

			const auto* compressed = zip.at(data_offset, item.compressed_size);

			std::vector<uint8_t> output(item.size);

			if (item.method == 0)
			{
				if (item.compressed_size != item.size)
				{
					throw std::runtime_error("Corrupt zip archive");
				}

				std::copy_n(compressed, item.size, output.begin());
			}
			else if (item.method == 8)
			{
				z_stream stream{};
				stream.next_in = const_cast<Bytef*>(compressed);
				stream.avail_in = item.compressed_size;
				stream.next_out = output.data();
				stream.avail_out = item.size;

				// negative window bits = raw deflate, which is what zip stores (no zlib header)
				if (inflateInit2(&stream, -MAX_WBITS) != Z_OK)
				{
					throw std::runtime_error("Could not initialize zlib");
				}

				const auto result = item.size ? inflate(&stream, Z_FINISH) : Z_STREAM_END;
				const auto produced = stream.total_out;
				inflateEnd(&stream);

				if (result != Z_STREAM_END || produced != item.size)
				{
					throw std::runtime_error("Could not decompress zip entry");
				}
			}
			else
			{
				throw std::runtime_error("Unsupported zip compression method");
			}

			const auto crc = ::crc32(0L, output.data(), static_cast<uInt>(output.size()));
			if (crc != item.crc)
			{
				throw std::runtime_error("Zip entry failed CRC check");
			}

			return output;
		}
	}

	std::vector<std::filesystem::path> extract(const std::filesystem::path& archive,
		const std::filesystem::path& destination,
		const std::function<bool(size_t, size_t)>& progress)
	{
		const auto data = read_all(archive);
		const reader zip(data);
		const auto entries = read_directory(zip);

		std::vector<std::filesystem::path> written;

		for (size_t i = 0; i < entries.size(); ++i)
		{
			if (progress && !progress(i, entries.size()))
			{
				break;
			}

			const auto& item = entries[i];

			if (item.name.empty() || item.name.back() == '/' || item.name.back() == '\\')
			{
				continue;
			}

			const std::filesystem::path relative(std::u8string(
				reinterpret_cast<const char8_t*>(item.name.data()), item.name.size()));

			if (relative.is_absolute() || relative.has_root_name() || relative.has_root_directory() ||
				std::ranges::any_of(relative, [](const auto& part) { return part == ".."; }))
			{
				throw std::runtime_error("Zip contains an unsafe path");
			}

			const auto contents = read_entry(zip, item);

			const auto target = destination / relative;
			std::filesystem::create_directories(target.parent_path());

			std::ofstream out(target, std::ios::binary | std::ios::trunc);
			out.write(reinterpret_cast<const char*>(contents.data()), static_cast<std::streamsize>(contents.size()));
			if (!out)
			{
				throw std::runtime_error("Could not write extracted file");
			}

			written.push_back(relative);
		}

		return written;
	}

	writer::writer(const std::filesystem::path& archive)
		: stream_(archive, std::ios::binary | std::ios::trunc)
	{
		if (!stream_)
		{
			throw write_error();
		}
	}

	void writer::write(const void* data, const size_t size)
	{
		if (!stream_.write(static_cast<const char*>(data), static_cast<std::streamsize>(size)))
		{
			throw write_error();
		}
	}

	uint32_t writer::offset()
	{
		const auto position = static_cast<std::streamoff>(stream_.tellp());
		if (position < 0)
		{
			throw write_error();
		}
		return to_u32(static_cast<uint64_t>(position));
	}

	void writer::write_local_header(const written_entry& item)
	{
		const auto header = record()
			.u32(local_signature)
			.u16(version_needed).u16(flag_utf8).u16(item.attributes ? 0 : method_deflate)
			.u32(item.time).u32(item.crc).u32(item.compressed_size).u32(item.size)
			.u16(static_cast<uint32_t>(item.name.size())).u16(0).data() + item.name;
		write(header.data(), header.size());
	}

	void writer::add_directory(const std::string& name)
	{
		const written_entry item{ name + '/', dos_time_now(), 0, 0, 0, offset(), directory_attribute };
		write_local_header(item);
		entries_.push_back(item);
	}

	void writer::add(const std::string& name, const uint32_t time,
		const std::function<size_t(std::span<uint8_t>)>& read)
	{
		written_entry item{ name, time, 0, 0, 0, offset(), 0 };
		write_local_header(item);

		z_stream stream{};
		// negative window bits = raw deflate, which is what zip stores (no zlib header)
		if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
		{
			throw std::runtime_error("Could not initialize zlib");
		}
		const auto _ = finally([&] { deflateEnd(&stream); });

		std::vector<uint8_t> input(chunk_size), output(chunk_size);
		uint64_t size = 0, compressed_size = 0;
		auto result = Z_OK;
		while (result != Z_STREAM_END)
		{
			const auto count = read(input);
			size += count;
			item.crc = ::crc32(item.crc, input.data(), static_cast<uInt>(count));

			stream.next_in = input.data();
			stream.avail_in = static_cast<uInt>(count);
			do
			{
				stream.next_out = output.data();
				stream.avail_out = static_cast<uInt>(output.size());
				result = deflate(&stream, count ? Z_NO_FLUSH : Z_FINISH);
				// Z_BUF_ERROR only means there was nothing left to do
				if (result < 0 && result != Z_BUF_ERROR)
				{
					throw std::runtime_error("Could not compress a file");
				}
				const auto produced = output.size() - stream.avail_out;
				write(output.data(), produced);
				compressed_size += produced;
			}
			while (stream.avail_out == 0);
		}

		// the sizes are only known now
		item.size = to_u32(size);
		item.compressed_size = to_u32(compressed_size);
		stream_.seekp(item.offset);
		write_local_header(item);
		stream_.seekp(0, std::ios::end);
		entries_.push_back(std::move(item));
	}

	void writer::add_data(const std::string& name, std::string_view data)
	{
		add(name, dos_time_now(), [&](const std::span<uint8_t> buffer)
		{
			const auto count = data.copy(reinterpret_cast<char*>(buffer.data()), buffer.size());
			data.remove_prefix(count);
			return count;
		});
	}

	bool writer::add_file(const std::string& name, const std::filesystem::path& file, const read_callback& on_read)
	{
		// logs may still be open in a running game
		const auto handle = CreateFileW(file.c_str(), GENERIC_READ,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
			FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
		if (handle == INVALID_HANDLE_VALUE)
		{
			return false;
		}
		const auto _ = finally([&] { CloseHandle(handle); });

		FILETIME modified{};
		GetFileTime(handle, nullptr, nullptr, &modified);

		auto complete = true;
		add(name, to_dos_time(modified), [&](const std::span<uint8_t> buffer) -> size_t
		{
			DWORD count = 0;
			if (!ReadFile(handle, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr))
			{
				complete = false;
				return 0;
			}
			if (on_read)
			{
				on_read(count);
			}
			return count;
		});
		return complete;
	}

	void writer::finish()
	{
		if (entries_.size() >= 0xFFFF)
		{
			throw std::runtime_error("Too many files for a zip archive");
		}

		const auto start = offset();
		for (const auto& item : entries_)
		{
			const auto header = record()
				.u32(central_signature)
				.u16(version_needed).u16(version_needed).u16(flag_utf8).u16(item.attributes ? 0 : method_deflate)
				.u32(item.time).u32(item.crc).u32(item.compressed_size).u32(item.size)
				.u16(static_cast<uint32_t>(item.name.size())).u16(0).u16(0).u16(0).u16(0)
				.u32(item.attributes).u32(item.offset).data() + item.name;
			write(header.data(), header.size());
		}

		const auto count = static_cast<uint32_t>(entries_.size());
		const auto end = record()
			.u32(eocd_signature).u16(0).u16(0).u16(count).u16(count)
			.u32(offset() - start).u32(start).u16(0).data();
		write(end.data(), end.size());

		stream_.close();
		if (!stream_)
		{
			throw write_error();
		}
	}
}
