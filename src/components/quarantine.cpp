#include <std_include.hpp>

#ifdef CPL_MANIFEST_TOOLS
#include "quarantine.hpp"
#include "profiles.hpp"
#include "updater.hpp"
#include <utils/sha1.hpp>
#include <utils/plutonium.hpp>

namespace quarantine
{
	namespace fs = std::filesystem;
	namespace manifest = utils::tool_manifest;
	using manifest::script_tree;

	namespace
	{
		std::shared_ptr<const updater::pluto::verified_install> verified_client(const fs::path& root)
		{
			auto client = updater::pluto::verified_client();
			if (!client || client->root != root || !client->manifest.revision || client->manifest.files.empty()) return {};
			return client;
		}

		bool vendor_script(const updater::pluto::verified_install& client, const fs::path& path)
		{
			const auto relative = utils::io::path_to_utf8(path.lexically_relative(client.root), true);
			for (const auto& file : client.manifest.files)
			{
				if (_stricmp(relative.c_str(), file.name.c_str()) == 0)
					return SHA1::from_file(path) == file.hash;
			}
			return false;
		}

		bool script_extension(const fs::path& path, const script_tree tree)
		{
			const auto ext = path.extension();
			return _wcsicmp(ext.c_str(), L".gsc") == 0 || (tree == script_tree::raw && _wcsicmp(ext.c_str(), L".lua") == 0);
		}

		fs::path raw_folder(const std::string& game)
		{
			if (game != "t4" && game != "t5" && game != "t6")
			{
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_unsupported_game));
			}
			return fs::path("storage") / game / "raw";
		}

		// An update installed after the background scan can introduce new, already verified files.
		bool offered(const manifest::catalog& projects, const std::string& game, const std::string& crc, const std::string& sha)
		{
			return std::ranges::any_of(projects, [&](const auto& project)
			{
				return project->game_id == game && std::ranges::any_of(project->files, [&](const auto& file)
				{
					return file.kind == manifest::install_kind::gsc && !file.digest().empty()
						&& (file.crc32.empty() || file.crc32 == crc) && (file.sha256.empty() || file.sha256 == sha);
				});
			});
		}
	}

	static bool scan_tree(const fs::path& root, const std::string& game, const script_tree tree,
		const overlay::progress& progress,
		const std::function<void(const fs::path&)>& visit)
	{
		bool complete = true;
		try
		{
			const auto folder = tree == script_tree::legacy ? manifest::gsc_folder(game, tree) : raw_folder(game);
			const auto base = manifest::destination(root, { folder });
			if (!fs::exists(base)) return true;
			for (fs::recursive_directory_iterator it(base), end; it != end; ++it)
			{
				if (progress.cancelled()) return false;
				const auto& path = it->path();
				// Windows junctions aren't necessarily reported as symlinks.
				const auto attributes = GetFileAttributesW(path.c_str());
				if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
				{
					it.disable_recursion_pending();
					complete = false;
					continue;
				}
				if (script_extension(path, tree) && it->is_regular_file())
				{
					visit(path);
				}
			}
		}
		catch (const std::exception& e)
		{
			printf("Script scan (%s): %s\n", game.c_str(), e.what());
			return false;
		}
		return complete;
	}

	bool scan(const fs::path& root, const std::string& game, const script_tree tree,
		const overlay::progress& progress, const std::function<void(const fs::path&)>& visit)
	{
		const auto client = verified_client(root);
		return scan_tree(root, game, tree, progress, [&](const fs::path& path)
		{
			if (!client || !vendor_script(*client, path)) visit(path);
		});
	}

	bool apply(const config::user_config& settings, const std::string& game, const overlay::progress& progress,
		const manifest::checksum_results& checksums, const manifest::catalog& projects)
	{
		if (!settings.quarantine_unknown_scripts || game.empty()) return true;
		if (progress.cancelled() || utils::plutonium::install_path_error(settings)) return false;
		const auto root = utils::plutonium::get_install_path(settings);
		// Client verification can finish after the B2 scan. Use the installed
		// revision at launch even if B2 already classified these bytes as unknown.
		const auto client = verified_client(root);
		bool complete = true;
		const auto move_unknown = [&](const bool legacy, fs::path& session, const fs::path& path)
		{
			if (client && vendor_script(*client, path)) return;
			if (checksums.empty())
			{
				complete = false;
				return;
			}
			// Classify the bytes still on disk, never a filename or a stale scan result for this path.
			std::uint32_t crc = 0;
			const auto sha = manifest::sha256(path, &crc);
			if (sha.empty())
			{
				complete = false;
				return;
			}
			const auto hash = utils::crc32::to_readable_string(crc);
			const auto a = checksums.find(hash), b = checksums.find(sha);
			if ((a != checksums.end() && a->second == manifest::recognition::installed)
				|| (b != checksums.end() && b->second == manifest::recognition::installed)
				|| offered(projects, game, hash, sha)) return;

			if (!client || a == checksums.end() || b == checksums.end() || progress.cancelled())
			{
				complete = false;
				return;
			}

			// Don't compete with another launcher's file transaction or wait for network I/O.
			const utils::io::file_lock lock(profiles::data_directory() / "tool-files.lock",
				localization::c_str(localization::entry::tools_lock_name), [] { return false; });
			const auto launch_lock = utils::plutonium::lock_game_files();
			if (utils::plutonium::recovery_pending(root) || utils::plutonium::game_running(root))
			{
				complete = false;
				return;
			}
			if (session.empty())
			{
				// Separate fast retries even when the system clock hasn't ticked.
				static std::atomic_uint sequence{};
				const auto stamp = std::format(L"{:%Y-%m-%d_%H-%M-%S}-{}-{}-{}",
					std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()), GetCurrentProcessId(), GetTickCount64(), ++sequence);
				session = fs::path("quarantine") / game / (legacy ? stamp + L"-legacy" : stamp);
				const auto folder = manifest::destination(root, { session });
				fs::create_directories(folder.parent_path());
				if (!fs::create_directory(folder)) throw std::runtime_error(localization::c_str(localization::entry::patches_err_staging_exists));
			}
			const auto raw = raw_folder(game);
			const auto relative = path.lexically_relative(root / (legacy ? raw.parent_path() : raw));
			const auto target = manifest::destination(root, { session / relative });
			fs::create_directories(target.parent_path());
			const auto source = manifest::destination(root, { path.lexically_relative(root) });
			if (progress.cancelled() || manifest::sha256(source) != sha || !MoveFileW(source.c_str(), target.c_str()))
			{
				printf("Could not quarantine %ls\n", source.c_str());
				complete = false;
				return;
			}
			printf("Quarantined %ls -> %ls\n", source.c_str(), target.c_str());
		};
		for (const auto tree : { script_tree::raw, script_tree::legacy })
		{
			fs::path session;
			if (!scan_tree(root, game, tree, progress, [&](const fs::path& path)
			{
				move_unknown(tree == script_tree::legacy, session, path);
			}))
				complete = false;
		}
		return complete;
	}
}
#endif
