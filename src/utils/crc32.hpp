#pragma once

namespace utils::crc32
{
	std::uint32_t from_data(const void* data, size_t size, std::uint32_t crc = 0);
	std::optional<std::uint32_t> from_file(const std::filesystem::path& path);
	std::string to_readable_string(std::uint32_t crc);
}
