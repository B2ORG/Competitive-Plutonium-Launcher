#include <std_include.hpp>

#include "zip.hpp"
#include "crc32.hpp"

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
}
