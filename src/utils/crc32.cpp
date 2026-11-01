#include <std_include.hpp>

#include "crc32.hpp"

namespace utils::crc32
{
	namespace
	{
		constexpr auto table = []
		{
			std::array<std::uint32_t, 256> result{};

			for (std::uint32_t i = 0; i < result.size(); ++i)
			{
				auto crc = i;

				for (auto bit = 0; bit < 8; ++bit)
				{
					crc = (crc & 1) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
				}

				result[i] = crc;
			}

			return result;
		}();
	}

	std::uint32_t from_data(const void* data, const std::size_t size, const std::uint32_t crc)
	{
		const auto* bytes = static_cast<const std::uint8_t*>(data);
		auto value = ~crc;

		for (std::size_t i = 0; i < size; ++i)
		{
			value = table[(value ^ bytes[i]) & 0xFF] ^ (value >> 8);
		}

		return ~value;
	}

	std::optional<std::uint32_t> from_file(const std::filesystem::path& path)
	{
		std::ifstream file(path, std::ios::binary);
		if (!file)
		{
			return std::nullopt;
		}

		std::vector<char> buffer(64 * 1024);
		std::uint32_t crc = 0;

		while (file)
		{
			file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
			crc = from_data(buffer.data(), static_cast<std::size_t>(file.gcount()), crc);
		}

		if (file.bad())
		{
			return std::nullopt;
		}

		return crc;
	}

	std::string to_readable_string(const std::uint32_t crc)
	{
		return std::format("0x{:08X}", crc);
	}
}
