#pragma once

#ifdef CPL_MANIFEST_TOOLS
namespace utils::tool_manifest { struct file; }

namespace utils::manifest_archive
{
	// A completed download whose contents do not match the manifest or archive policy.
	struct validation_error : std::runtime_error
	{
		using std::runtime_error::runtime_error;
	};

	struct member
	{
		std::string name;
		std::filesystem::path staged;
		std::string crc32, sha256;
	};

	// Decode once even when a solid archive contains multiple packages.
	std::vector<member> stage_packages(const std::filesystem::path& source, const std::filesystem::path& directory,
		const std::string& label, const std::function<bool(float)>& progress,
		bool include_loose = false, bool verify_only = false);
	// Returns the number of unsafe extra files omitted from this package.
	size_t select_package(const std::vector<member>& entries, const std::vector<tool_manifest::file>& expected,
		const std::function<void(const tool_manifest::file&, const std::filesystem::path&)>& stage);
	const member& select_loose(const std::vector<member>& entries, const tool_manifest::file& expected);
}
#endif
