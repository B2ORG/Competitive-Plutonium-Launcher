#include <std_include.hpp>

#include "ui/overlay.hpp"
#include "tools.hpp"

#include <utils/b2.hpp>
#include <utils/zip.hpp>
#include <utils/http.hpp>
#include <utils/crc32.hpp>
#include <utils/plutonium.hpp>

namespace tools
{
	namespace
	{
		const std::vector<tool> registered_tools
		{
			// t4
			{
				.id = "t4_patch",
				.game_id = "t4",
				.name = "WAW Community Patch",
				.hash = "0xCE09B2AF",
				.install_path = "storage\\t4\\raw\\scripts\\sp\\waw-community-patch.gsc",
				.description = "Mandatory for every category",
				.mandatory = true
			},

			// t5
			{
				.id = "t5_ct5",
				.game_id = "t5",
				.name = "Competitive T5 Plugin",
				.hash = "0x171C983A",
				.install_path = "plugins\\ct5.dll",
				.description = "Quality of life plugin that offers in-game timers & more"
			},
			{
				.id = "t5_strat_tester",
				.game_id = "t5",
				.name = "BO1-StratTester",
				.hash = "0xCCEDD012",
				.install_path = "storage\\t5\\StratTester.zip",
				.description = "Strat testing mod by 5and5",
				.extract_path = "storage\\t5\\mods"
			},

			// t6 high rounds
			{
				.id = "t6_b2op",
				.game_id = "t6",
				.name = "B2OP",
				.hash = "0x012C7252",
				.install_path = "storage\\t6\\raw\\scripts\\zm\\b2op-plutonium.gsc",
				.description = "Mandatory for all High Round related categories",
				.mandatory = true,
				.group = "t6_scripts"
			},
			{
				.id = "t6_b2fr_hud",
				.game_id = "t6",
				.name = "B2FR (HUD)",
				.hash = "0x719331B2",
				.install_path = "storage\\t6\\raw\\scripts\\zm\\b2fr_hud.gsc",
				.description = "Mandatory for First Rooms",
				.mandatory = true,
				.group = "t6_scripts"
			},
			{
				.id = "t6_b2fr_nohud",
				.game_id = "t6",
				.name = "B2FR (No HUD)",
				.hash = "0x2EDFFA96",
				.install_path = "storage\\t6\\raw\\scripts\\zm\\b2fr_nohud.gsc",
				.description = "Mandatory for First Rooms",
				.mandatory = true,
				.group = "t6_scripts"
			},

			// t6 easter eggs
			{
				.id = "t6_ee_timer",
				.game_id = "t6",
				.name = "T6-EE-Timer",
				.hash = "0x8C524A1B",
				.install_path = "storage\\t6\\raw\\scripts\\zm\\t6ee.gsc",
				.description = "Easter Egg Speedrunning timer script",
				.group = "t6_scripts"
			},
			{
				.id = "t6_ee_plugin",
				.game_id = "t6",
				.name = "T6-EE-Timer Plugin",
				.hash = "0xF0CF6860",
				.install_path = "plugins\\T6EE_Plugin.dll",
				.description = "Optional timer script plugin for LiveSplit integration",
				.group = "t6_scripts",
				.compatible_with = { "t6_ee_timer" }
			},

			// t6 songs
			{
				.id = "t6_b2song",
				.game_id = "t6",
				.name = "B2SONG",
				.hash = "0xEDA4CEC2",
				.install_path = "storage\\t6\\raw\\scripts\\zm\\b2song.gsc",
				.description = "Song Speedrunning timer script",
				.group = "t6_scripts"
			}
		};

		std::mutex& get_files_mutex()
		{
			static std::mutex mutex;
			return mutex;
		}

		std::mutex& get_download_mutex()
		{
			static std::mutex mutex;
			return mutex;
		}

		bool is_plugin(const tool& t)
		{
			return !t.install_path.empty() &&
				*t.install_path.begin() == "plugins";
		}

		bool is_archive(const tool& t)
		{
			return !t.extract_path.empty();
		}

		bool conflicts(const tool& a, const tool& b)
		{
			if (&a == &b)
			{
				return false;
			}

			// plugins should never mix at any time
			if (is_plugin(a) && is_plugin(b))
			{
				return true;
			}

			if (a.game_id != b.game_id || a.group.empty() || a.group != b.group)
			{
				return false;
			}

			const auto compatible = [](const tool& x, const tool& y)
			{
				return std::ranges::find(x.compatible_with, y.id) !=
					x.compatible_with.end();
			};

			return !compatible(a, b) && !compatible(b, a);
		}

		std::filesystem::path get_manifest_path(const tool& t)
		{
			auto path = utils::plutonium::get_install_path() / t.install_path;
			path += ".manifest";
			return path;
		}

		bool is_safe_relative(const std::filesystem::path& path)
		{
			if (path.empty() || path.is_absolute() || path.has_root_name())
			{
				return false;
			}

			return std::ranges::none_of(path, [](const auto& part)
			{
				return part == "..";
			});
		}

		void write_manifest(
			const tool& t,
			const std::vector<std::filesystem::path>& files)
		{
			std::string contents;

			for (const auto& file : files)
			{
				contents += file.generic_string();
				contents += '\n';
			}

			if (!utils::io::write_file(get_manifest_path(t), contents))
			{
				throw std::runtime_error("Could not write tool manifest");
			}
		}

		std::vector<std::filesystem::path> read_manifest(const tool& t)
		{
			std::vector<std::filesystem::path> files;
			const auto contents = utils::io::read_file(get_manifest_path(t));

			std::istringstream stream(contents);
			std::string line;

			while (std::getline(stream, line))
			{
				const std::filesystem::path path(line);

				if (is_safe_relative(path))
				{
					files.push_back(path);
				}
			}

			return files;
		}

		void remove_extracted(const tool& t)
		{
			const auto root = utils::plutonium::get_install_path() / t.extract_path;

			std::error_code ec;

			for (const auto& rel : read_manifest(t))
			{
				const auto file = root / rel;
				std::filesystem::remove(file, ec);

				for (auto dir = file.parent_path();
					dir != root && !dir.empty();
					dir = dir.parent_path())
				{
					ec.clear();

					if (!std::filesystem::remove(dir, ec) || ec)
					{
						break;
					}
				}
			}

			ec.clear();
			std::filesystem::remove(get_manifest_path(t), ec);
		}

		void merge_directory(
			const std::filesystem::path& staging,
			const std::filesystem::path& target,
			const std::vector<std::filesystem::path>& files)
		{
			for (const auto& rel : files)
			{
				const auto source = staging / rel;
				const auto destination = target / rel;

				std::filesystem::create_directories(destination.parent_path());

				std::error_code ec;
				std::filesystem::remove(destination, ec);

				ec.clear();
				std::filesystem::rename(source, destination, ec);

				if (ec)
				{
					std::filesystem::copy_file(
						source,
						destination,
						std::filesystem::copy_options::overwrite_existing);
				}
			}

			std::error_code ec;
			std::filesystem::remove_all(staging, ec);
		}

		bool is_installed(const tool& t)
		{
			const auto appdata = utils::plutonium::get_install_path();

			if (!utils::io::file_exists(appdata / t.install_path))
			{
				return false;
			}

			return !is_archive(t) ||
				utils::io::file_exists(get_manifest_path(t));
		}

		void remove_tool(const tool& t)
		{
			const auto appdata = utils::plutonium::get_install_path();

			if (is_archive(t))
			{
				remove_extracted(t);
			}

			std::error_code ec;
			std::filesystem::remove(appdata / t.install_path, ec);
		}

		void remove_conflicts(const tool& installed)
		{
			for (const auto& other : registered_tools)
			{
				if (conflicts(installed, other))
				{
					remove_tool(other);
				}
			}
		}

		std::string get_checksum(const std::filesystem::path& path)
		{
			const auto checksum = utils::crc32::from_file(path);

			return checksum
				? utils::crc32::to_readable_string(*checksum)
				: std::string{};
		}

		void gather_locals(const std::string& game_id,
			std::vector<local_tool>& locals,
			std::vector<std::string>& wanted)
		{
			const auto appdata = utils::plutonium::get_install_path();

			for (const auto& t : registered_tools)
			{
				if (t.game_id != game_id)
				{
					continue;
				}

				const bool installed = is_installed(t);
				std::string hash;

				if (installed)
				{
					hash = utils::b2::normalize_hash(
						get_checksum(appdata / t.install_path));
				}

				// b2 hash
				wanted.push_back(utils::b2::normalize_hash(t.hash));

				// hash on disk
				if (!hash.empty())
				{
					wanted.push_back(hash);
				}

				locals.push_back({
					.def = &t,
					.installed = installed,
					.hash = std::move(hash)
				});
			}
		}

		std::vector<std::string> make_request(
			const std::vector<std::string>& wanted)
		{
			std::vector<std::string> hashes;
			hashes.reserve(registered_tools.size() + wanted.size());

			for (const auto& t : registered_tools)
			{
				hashes.push_back(utils::b2::normalize_hash(t.hash));
			}

			hashes.insert(hashes.end(), wanted.begin(), wanted.end());

			std::ranges::sort(hashes);

			const auto duplicates = std::ranges::unique(hashes);
			hashes.erase(duplicates.begin(), duplicates.end());

			return hashes;
		}

		remote_storage& get_remote_storage()
		{
			static auto* instance = new remote_storage;
			return *instance;
		}

		std::optional<remote_info> get_latest(const tool& t)
		{
			const auto hash = utils::b2::normalize_hash(t.hash);
			const auto check = get_remote_storage().get(hash);

			if (!check)
			{
				return std::nullopt;
			}

			const auto* latest = check->latest();

			if (!latest ||
				latest->checksum.empty() ||
				latest->download_url.empty())
			{
				return std::nullopt;
			}

			return remote_info{
				.checksum = latest->checksum,
				.version = latest->version,
				.download_url = latest->download_url
			};
		}

		std::filesystem::path extract_to_staging(
			const tool& t,
			const std::filesystem::path& zip,
			const overlay::progress& progress)
		{
			auto staging =
				utils::plutonium::get_install_path() / t.extract_path;

			staging += ".extract";

			std::error_code ec;

			std::filesystem::remove_all(staging, ec);
			std::filesystem::create_directories(staging);

			try
			{
				const auto status = std::format("Extracting {}...", t.name);

				utils::zip::extract(zip, staging,
					[&](std::size_t now, std::size_t total)
				{
					return progress(
						status,
						total
						? static_cast<float>(now) / static_cast<float>(total)
						: -1.0f
					);
				});
			}
			catch (...)
			{
				std::filesystem::remove_all(staging, ec);
				throw;
			}

			return staging;
		}

		void install(const tool& t,
			const remote_info& remote,
			const overlay::progress& progress)
		{
			const std::lock_guard download_lock(get_download_mutex());
			utils::plutonium::require_install_path();

			const auto appdata = utils::plutonium::get_install_path();
			const auto destination = appdata / t.install_path;

			auto temp = destination;
			temp += ".download";

			auto backup = destination;
			backup += ".backup";

			std::error_code ec;

			std::filesystem::create_directories(destination.parent_path());
			std::filesystem::remove(temp, ec);

			const auto cleanup = [&]
			{
				std::error_code error;
				std::filesystem::remove(temp, error);
			};

			try
			{
				const auto status = std::format("Downloading {}...", t.name);

				utils::http::download_file(remote.download_url, temp,
					[&](size_t now, size_t total)
				{
					return progress(
						status,
						total
						? static_cast<float>(now) / static_cast<float>(total)
						: -1.0f
					);
				});

				if (progress.cancelled())
				{
					cleanup();
					return;
				}

				if (!utils::b2::verify_file(temp, remote.checksum))
				{
					throw std::runtime_error("Downloaded file failed hash verification");
				}

				utils::plutonium::require_install_path();
				std::filesystem::path staging;
				std::vector<std::filesystem::path> extracted;

				if (is_archive(t))
				{
					staging = extract_to_staging(t, temp, progress);
					extracted = utils::io::list_files(staging);

					if (progress.cancelled())
					{
						std::filesystem::remove_all(staging, ec);
						cleanup();
						return;
					}
				}

				const std::lock_guard files_lock(get_files_mutex());

				// remove extracted files before replacing the zip
				if (is_archive(t))
				{
					try
					{
						utils::plutonium::require_install_path();
						remove_extracted(t);

						merge_directory(staging,
							appdata / t.extract_path,
							extracted);

						write_manifest(t, extracted);
					}
					catch (...)
					{
						std::filesystem::remove_all(staging, ec);
						throw;
					}
				}

				const bool had_existing = utils::io::file_exists(destination);

				std::filesystem::remove(backup, ec);
				ec.clear();

				if (had_existing)
				{
					std::filesystem::rename(destination, backup);
				}

				try
				{
					std::filesystem::rename(temp, destination);
				}
				catch (...)
				{
					if (had_existing)
					{
						std::error_code restore_error;
						std::filesystem::rename(
							backup,
							destination,
							restore_error);
					}

					throw;
				}

				std::filesystem::remove(backup, ec);

				remove_conflicts(t);
			}
			catch (...)
			{
				cleanup();
				throw;
			}
		}
	}

	std::optional<utils::b2::check_result> remote_storage::get(const std::string& hash) const
	{
		const std::lock_guard lock(this->mutex_);
		const auto it = this->cache_.find(hash);

		if (it == this->cache_.end())
		{
			return std::nullopt;
		}

		return it->second;
	}

	bool remote_storage::in_flight() const
	{
		const std::lock_guard lock(this->mutex_);
		return this->in_flight_;
	}

	void remote_storage::refresh(const std::vector<std::string>& wanted)
	{
		if (wanted.empty())
		{
			return;
		}

		const auto hashes = make_request(wanted);
		bool blocking = false;

		{
			const std::lock_guard lock(mutex_);

			if (this->in_flight_)
			{
				return;
			}

			const auto now = clock::now();

			const bool missing = std::ranges::any_of(
				wanted,
				[this](const std::string& hash)
			{
				return !this->cache_.contains(hash);
			});

			const bool stale =
				this->last_success_ == clock::time_point{} ||
				now - this->last_success_ >= this->refresh_time;

			const bool cooling_down =
				this->last_failure_ != clock::time_point{} &&
				now - this->last_failure_ < this->retry_time;

			if ((!missing && !stale) || cooling_down)
			{
				return;
			}

			this->in_flight_ = true;
			blocking = missing;
		}

		if (blocking)
		{
			const bool started = overlay::run_task(
				"CHECKING FOR UPDATES",
				[this, hashes](const overlay::progress& progress)
			{
				progress("Getting tool metadata...", -1.0f);
				this->fetch(hashes);
			});

			if (started)
			{
				return;
			}
		}

		std::thread([this, hashes]
		{
			this->fetch(hashes);
		}).detach();
	}

	void remote_storage::check(const std::vector<std::string>& hashes)
	{
		{
			std::unique_lock lock(this->mutex_);

			this->condition_.wait(lock, [this]
			{
				return !this->in_flight_;
			});

			this->in_flight_ = true;
		}

		this->fetch(hashes, true);
	}

	void remote_storage::fetch(const std::vector<std::string>& hashes, bool rethrow)
	{
		try
		{
			const auto results = utils::b2::check(hashes);

			{
				const std::lock_guard lock(this->mutex_);

				for (const auto& hash : hashes)
				{
					const auto it = results.find(hash);

					this->cache_[hash] = it != results.end()
						? it->second
						: utils::b2::check_result{};
				}

				this->last_success_ = clock::now();
				this->in_flight_ = false;
			}

			this->condition_.notify_all();
		}
		catch (...)
		{
			const auto error = std::current_exception();

			{
				const std::lock_guard lock(mutex_);
				this->last_failure_ = clock::now();
				this->in_flight_ = false;
			}

			this->condition_.notify_all();

			try
			{
				std::rethrow_exception(error);
			}
			catch (const std::exception& e)
			{
				printf("Could not check b2 for tool updates: %s\n", e.what());
			}
			catch (...)
			{
				printf("Could not check b2 for tool updates\n");
			}

			if (rethrow)
			{
				std::rethrow_exception(error);
			}
		}
	}

	std::vector<tool_info> get_tools(const std::string& game_id)
	{
		const std::lock_guard files_lock(get_files_mutex());
		if (utils::plutonium::install_path_error())
		{
			return {};
		}

		std::vector<local_tool> locals;
		std::vector<std::string> wanted;

		gather_locals(game_id, locals, wanted);
		get_remote_storage().refresh(wanted);

		const auto& remote = get_remote_storage();
		const bool loading = remote.in_flight();

		std::vector<tool_info> result;
		result.reserve(locals.size());

		for (const auto& local : locals)
		{
			const auto latest = get_latest(*local.def);

			const auto installed_check = local.hash.empty()
				? std::nullopt
				: remote.get(local.hash);

			if ((!latest ||
				(local.installed && !local.hash.empty() && !installed_check)) &&
				loading)
			{
				result.push_back({
					.def = local.def,
					.status = state::loading,
					.installed = local.installed
				});

				continue;
			}

			auto status = state::unavailable;

			if (!local.installed)
			{
				if (latest)
				{
					status = state::ready;
				}
			}
			else if (!latest || local.hash.empty())
			{
				// unreadable
				status = state::ready;
			}
			else if (local.hash == utils::b2::normalize_hash(latest->checksum))
			{
				status = state::ready;
			}
			else if (!installed_check)
			{
				status = state::ready;
			}
			else if (installed_check->new_file)
			{
				status = state::update_available;
			}
			else if (installed_check->old_file)
			{
				status = state::ready;
			}
			else
			{
				// modified
				status = state::repair_available;
			}

			result.push_back({
				.def = local.def,
				.status = status,
				.version = latest ? latest->version : std::string{},
				.installed = local.installed
			});
		}

		return result;
	}

	void uninstall(const tool& t)
	{
		const std::lock_guard lock(get_files_mutex());
		if (!utils::plutonium::install_path_error())
		{
			remove_tool(t);
		}
	}

	void download(const tool& t)
	{
		const auto remote = get_latest(t);

		if (!remote)
		{
			return;
		}

		overlay::run_task(
			"DOWNLOADING TOOL",
			[definition = &t, remote = *remote](const overlay::progress& progress)
		{
			try
			{
				install(*definition, remote, progress);
			}
			catch (const std::exception& e)
			{
				if (progress.cancelled())
				{
					return;
				}

				printf("Could not download %s: %s\n",
					definition->name.c_str(), e.what());

				progress(
					std::format("Download failed: {}", e.what()),
					0.0f
				);

				progress.wait(5.0f);
			}
		});
	}

	void check_tools_for_updates(
		const std::string& game_id,
		const overlay::progress& progress)
	{
		progress("Checking installed tools for updates...", -1.0f);

		std::vector<local_tool> locals;
		std::vector<std::string> wanted;

		{
			const std::lock_guard lock(get_files_mutex());
			if (utils::plutonium::install_path_error())
			{
				return;
			}
			gather_locals(game_id, locals, wanted);
		}

		if (!wanted.empty())
		{
			try
			{
				get_remote_storage().check(make_request(wanted));
			}
			catch (...)
			{
				return;
			}
		}

		for (const auto& info : get_tools(game_id))
		{
			if (progress.cancelled())
			{
				return;
			}

			// dont mess with files that we don't know about
			if (!info.installed || info.status != state::update_available)
			{
				continue;
			}

			const auto remote = get_latest(*info.def);

			if (!remote)
			{
				continue;
			}

			try
			{
				install(*info.def, *remote, progress);
			}
			catch (const std::exception& e)
			{
				printf("Could not update %s: %s\n", info.def->name.c_str(), e.what());
			}
		}
	}
}
