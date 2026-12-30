#pragma once

#ifdef CPL_MANIFEST_TOOLS
#include <components/localization.hpp>
#include <optional>
#include <span>

namespace utils::tool_manifest
{
	enum class script_tree { raw, legacy };
	std::filesystem::path gsc_folder(const std::string& game, script_tree tree);

	enum class install_kind { gsc, map_gsc, plugin, mod, usermap };
	bool safe_name(const std::string& name);
	bool package_asset(const std::filesystem::path& filename);
	bool safe_package_path(const std::filesystem::path& relative);

	struct file
	{
		std::filesystem::path path;
		std::string url, crc32, sha256, release;
		bool archive = false;
		bool entry = false;
		install_kind kind{};
		std::filesystem::path package;
		bool supplemental = false; // Unlisted archive member, never a required payload.

		bool operator==(const file&) const = default;
		bool packaged() const { return kind == install_kind::mod || kind == install_kind::usermap; }
		bool script() const { return kind == install_kind::gsc || kind == install_kind::map_gsc; }

		const std::string& digest() const { return sha256.empty() ? crc32 : sha256; }
	};

	struct group
	{
		std::string id, name;
		size_t order = SIZE_MAX;
	};

	// Resolve cached validation messages in the current UI language.
	struct validation_message
	{
		localization::entry key;
		std::string field;

		std::string text() const;
	};

	struct project
	{
		std::string id, game_id, name, description, version, version_id, docs_url, addon_for;
		std::optional<std::chrono::sys_seconds> released_at;
		group category;
		bool mandatory = false;
		std::string variant_id, variant_name;
		// Each choice contains the shared files followed by just its own files.
		size_t shared_count = 0;
		std::vector<file> files;
		std::vector<std::string> dependencies, conflicts;
		std::optional<validation_message> unavailable;
		// The validated version is retained for profile switches and renamed/retired files.
		std::string json;

		// Loose scripts/plugins load with the game. A package is selected in-game
		// unless the catalog marks it as required for competitive play.
		bool affects_launch() const
		{
			return mandatory || std::ranges::any_of(files, [](const file& f) { return !f.packaged(); });
		}

		std::span<const file> own_files() const
		{
			return std::span(files).subspan(shared_count);
		}

		std::string selection_key() const
		{
			return "v2:" + id + (variant_id.empty() ? "" : ":" + variant_id);
		}
	};

	using catalog = std::vector<std::shared_ptr<const project>>;
	struct update
	{
		project installed;
		std::string target, version_id;
		bool available;
		std::vector<file> remove;
	};

	catalog parse(const std::string& response, const std::string& game, std::vector<group>* groups_out = nullptr);
	catalog parse_cached_project(const std::string& json, const std::string& game, std::span<const group> groups);
	enum class recognition { installed, unknown };
	using checksum_results = std::unordered_map<std::string, recognition>;
	std::vector<update> parse_updates(const std::string& response, const std::string& game, checksum_results* checksums = nullptr);
	// Package files must be identified by their locally observed location as well as digest.
	using observed_file = std::pair<std::string, std::string>;
	std::string package_request(const std::string& game, std::span<const observed_file> files);
	std::string update_request(const std::string& game, const std::vector<std::string>& checksums);
	struct path_less
	{
		bool operator()(const std::filesystem::path& a, const std::filesystem::path& b) const
		{
			return _wcsicmp(a.c_str(), b.c_str()) < 0;
		}
	};
	bool same_path(const std::filesystem::path& a, const std::filesystem::path& b);
	bool conflicts(const project& a, const project& b);
	catalog resolve(const catalog& all, const project& requested, const catalog& selected = {});
	std::filesystem::path destination(const std::filesystem::path& root, const file& item);
	std::string sha256_bytes(std::span<const uint8_t> bytes);
	// Hash the same bytes as they arrive from a file or an archive reader.
	class file_hasher
	{
		void* hash_ = nullptr;
	public:
		file_hasher();
		~file_hasher();
		file_hasher(const file_hasher&) = delete;
		file_hasher& operator=(const file_hasher&) = delete;
		bool append(std::span<const uint8_t> bytes, std::uint32_t* crc);
		std::string finish();
	};

	// Compute both updater digests in one pass during an installed-file check.
	// If requested, return the same read handle only if writers and deletion were excluded.
	std::string sha256(const std::filesystem::path& path, std::uint32_t* crc = nullptr,
		std::shared_ptr<void>* guard = nullptr, const std::function<bool()>& cancelled = {});
	bool matches(const std::filesystem::path& path, const file& item);
}
#endif
