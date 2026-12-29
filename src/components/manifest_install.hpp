#pragma once

#ifdef CPL_MANIFEST_TOOLS
#include <utils/tool_manifest.hpp>
#include <ui/overlay.hpp>

namespace tools::manifest_install
{
	// A transaction can use the current scan only while it still owns an
	// open read handle that excludes writes and deletion of that file.
	struct file_check
	{
		std::string crc32, sha256;
		std::shared_ptr<void> guard;

		static file_check read(const std::filesystem::path& path, bool protect, const overlay::progress* progress = nullptr);
		bool matches(const utils::tool_manifest::file& item) const;
		bool protects(const std::filesystem::path& path) const;
	};

	struct plan
	{
		std::vector<utils::tool_manifest::file> remove;
		std::vector<utils::tool_manifest::file> install;
		std::vector<std::filesystem::path> repair;
		// Local sources and damaged originals are observed on disk, never supplied by B2.
		std::map<std::filesystem::path, utils::tool_manifest::file, utils::tool_manifest::path_less> relocate;
		std::vector<utils::tool_manifest::file> preserve;
	};

	struct package_output
	{
		std::vector<utils::tool_manifest::file> assets;
		std::unordered_set<std::filesystem::path> filtered;
		std::map<std::filesystem::path, file_check, utils::tool_manifest::path_less> unchanged;
	};

	// Only the explicitly selected repair may overwrite unrecognized bytes.
	void apply(const plan& changes, const std::filesystem::path& root, const std::filesystem::path& cache,
		bool online, const overlay::progress& progress, const std::function<void()>& commit,
		package_output* output = nullptr, std::map<std::filesystem::path, file_check, utils::tool_manifest::path_less> guarded = {});
	bool prepared(const utils::tool_manifest::file& item, const std::filesystem::path& cache);
	void release_packages(const utils::tool_manifest::catalog& completed, const utils::tool_manifest::catalog& projects,
		const std::filesystem::path& cache);
	// Called with tool-files.lock held. Never touches rollback data or live prefetch workers.
	void cleanup_interrupted(const std::filesystem::path& root, const std::filesystem::path& cache);
	void prune_cache(const utils::tool_manifest::catalog& projects, const std::filesystem::path& cache);
	void prefetch(const std::vector<utils::tool_manifest::file>& files, const std::filesystem::path& cache,
		const overlay::progress& progress);
	void wait_for_commit();
}
#endif
