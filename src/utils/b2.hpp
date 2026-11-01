#pragma once

namespace utils::b2
{
	struct file
	{
		std::string checksum;
		std::string version;
		std::string download_url;
	};

	struct check_result
	{
		std::optional<file> old_file;
		std::optional<file> new_file;

		const file* latest() const
		{
			if (new_file)
			{
				return &*new_file;
			}

			return old_file ? &*old_file : nullptr;
		}
	};

	std::string normalize_hash(std::string hash);
	std::unordered_map<std::string, check_result> check(const std::vector<std::string>& hashes);
	bool verify_file(const std::filesystem::path& path, const std::string& expected_hash);
}
