#include <std_include.hpp>

#ifndef CPL_MANIFEST_TOOLS

#include "ui/overlay.hpp"
#include "tools.hpp"
#include "profiles.hpp"
#include "updater.hpp"

#include <utils/b2.hpp>
#include <utils/zip.hpp>
#include <utils/http.hpp>
#include <utils/finally.hpp>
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
				.description = localization::entry::tools_desc_mandatory_every_category,
				.mandatory = true
			},

			// t5
			{
				.id = "t5_ct5",
				.game_id = "t5",
				.name = "Competitive T5 Plugin",
				.hash = "0x171C983A",
				.install_path = "plugins\\ct5.dll",
				.description = localization::entry::tools_desc_qol_plugin
			},

			// t6 high rounds
			{
				.id = "t6_b2op",
				.game_id = "t6",
				.name = "B2OP",
				.hash = "0x012C7252",
				.install_path = "storage\\t6\\raw\\scripts\\zm\\b2op-plutonium.gsc",
				.description = localization::entry::tools_desc_mandatory_high_round,
				.mandatory = true,
				.group = "t6_scripts"
			},
			{
				.id = "t6_b2fr_hud",
				.game_id = "t6",
				.name = "B2FR (HUD)",
				.hash = "0x719331B2",
				.install_path = "storage\\t6\\raw\\scripts\\zm\\b2fr_hud.gsc",
				.description = localization::entry::tools_desc_mandatory_first_rooms,
				.mandatory = true,
				.group = "t6_scripts"
			},
			{
				.id = "t6_b2fr_nohud",
				.game_id = "t6",
				.name = "B2FR (No HUD)",
				.hash = "0x2EDFFA96",
				.install_path = "storage\\t6\\raw\\scripts\\zm\\b2fr_nohud.gsc",
				.description = localization::entry::tools_desc_mandatory_first_rooms,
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
				.description = localization::entry::tools_desc_ee_speedrun_timer,
				.group = "t6_scripts"
			},
			{
				.id = "t6_ee_plugin",
				.game_id = "t6",
				.name = "T6-EE-Timer Plugin",
				.hash = "0xF0CF6860",
				.install_path = "plugins\\T6EE_Plugin.dll",
				.description = localization::entry::tools_desc_livesplit_plugin,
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
				.description = localization::entry::tools_desc_song_speedrun_timer,
				.group = "t6_scripts"
			}
		};

		std::mutex& get_files_mutex()
		{
			static std::mutex mutex;
			return mutex;
		}

		bool reconcile_pending = false;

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

		std::vector<std::string>& selected_ids(config::tool_selections& selection, const std::string& game_id)
		{
			const auto game = std::ranges::find(selection, game_id, &config::tool_selection::game_id);
			return game == selection.end() ? selection.emplace_back(config::tool_selection{ game_id, {} }).ids
				: game->ids;
		}

		std::vector<const tool*> desired_tools(const config::tool_selections& selection)
		{
			std::vector<const tool*> result;
			const auto add = [&](const tool& candidate)
			{
				if (std::ranges::find(result, &candidate) == result.end()
					&& std::ranges::none_of(result, [&](const auto* other) { return conflicts(candidate, *other); }))
				{
					result.push_back(&candidate);
				}
			};

			for (const auto& t : registered_tools)
			{
				const auto game = std::ranges::find(selection, t.game_id, &config::tool_selection::game_id);
				if (game != selection.end() && std::ranges::find(game->ids, t.id) != game->ids.end())
				{
					add(t);
				}
			}
			return result;
		}

		std::filesystem::path get_manifest_path(const tool& t, const std::filesystem::path& root)
		{
			auto path = root / t.install_path;
			path += ".manifest";
			return path;
		}

		bool is_safe_relative(const std::filesystem::path& path)
		{
			if (path.empty() || path.has_root_path() || path.native().find(L':') != std::wstring::npos
				|| path.native().find(L'\0') != std::wstring::npos)
			{
				return false;
			}

			return std::ranges::none_of(path, [](const auto& part)
			{
				return part == ".." || part == "." || part.empty();
			});
		}

		void write_manifest(
			const tool& t,
			const std::filesystem::path& root,
			const std::vector<std::filesystem::path>& files)
		{
			std::string contents;

			for (const auto& file : files)
			{
				contents += file.generic_string();
				contents += '\n';
			}

			if (!utils::io::write_file_atomically(get_manifest_path(t, root), contents))
			{
				throw std::runtime_error(localization::c_str(localization::entry::tools_err_write_manifest));
			}
		}

		std::vector<std::filesystem::path> read_manifest(const tool& t, const std::filesystem::path& root)
		{
			std::vector<std::filesystem::path> files;
			const auto manifest = get_manifest_path(t, root);
			std::string contents;
			if (!utils::io::read_file(manifest, &contents) && std::filesystem::exists(manifest))
			{
				throw std::runtime_error(localization::c_str(localization::entry::tools_err_read_archive_manifest));
			}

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

		bool is_installed(const tool& t, const std::filesystem::path& root)
		{
			if (!utils::io::file_exists(root / t.install_path))
			{
				return false;
			}
			if (!is_archive(t))
			{
				return true;
			}

			try
			{
				const auto files = read_manifest(t, root);
				return !files.empty() && std::ranges::all_of(files, [&](const auto& rel)
				{
					return utils::io::file_exists(root / t.extract_path / rel);
				});
			}
			catch (const std::exception&)
			{
				return false;
			}
		}

		void remove_file(const std::filesystem::path& path)
		{
			const auto attributes = GetFileAttributesW(path.c_str());
			if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
			{
				throw std::runtime_error(localization::c_str(localization::entry::tools_err_dir_occupies_path));
			}
			std::filesystem::remove(path);
		}

		void remove_tool(const tool& t, const std::filesystem::path& root)
		{
			if (is_archive(t))
			{
				for (const auto& rel : read_manifest(t, root))
				{
					remove_file(root / t.extract_path / rel);
				}
				remove_file(get_manifest_path(t, root));
			}
			remove_file(root / t.install_path);
		}

		std::string get_checksum(const std::filesystem::path& path)
		{
			const auto checksum = utils::crc32::from_file(path);

			return checksum
				? utils::crc32::to_readable_string(*checksum)
				: std::string{};
		}

		void gather_locals(const std::filesystem::path& root, const std::string& game_id,
			std::vector<local_tool>& locals,
			std::vector<std::string>& wanted)
		{
			for (const auto& t : registered_tools)
			{
				if (!game_id.empty() && t.game_id != game_id)
				{
					continue;
				}

				const bool installed = is_installed(t, root);
				std::string hash;

				if (installed)
				{
					hash = utils::b2::normalize_hash(
						get_checksum(root / t.install_path));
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

		const std::filesystem::path& cache_directory()
		{
			static const auto path = profiles::data_directory() / "tool-cache";
			return path;
		}

		std::unique_ptr<utils::io::file_lock> lock_tool_changes(const overlay::progress& progress)
		{
			// a Steam shortcut start or another launcher window can be applying its profile's tools
			return std::make_unique<utils::io::file_lock>(profiles::data_directory() / "tool-files.lock",
				localization::get(localization::entry::tools_lock_name), [&]
			{
				return progress(localization::c_str(localization::entry::tools_status_waiting_other_launcher), -1.0f);
			});
		}

		bool valid_hash(const std::string& hash)
		{
			return hash.size() == 10 && hash.starts_with("0x")
				&& hash.find_first_not_of("0123456789ABCDEF", 2) == std::string::npos;
		}

		std::filesystem::path cached_file(const std::string& hash)
		{
			if (!valid_hash(hash))
			{
				return {};
			}
			const auto path = cache_directory() / hash;
			std::error_code ec;
			if (!std::filesystem::is_regular_file(path, ec) || get_checksum(path) != hash)
			{
				return {};
			}

			std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now(), ec);
			return path;
		}

		constexpr auto cache_limit = 128ull * 1024 * 1024;

		void trim_cache()
		{
			std::vector<std::filesystem::directory_entry> files;
			std::uintmax_t total = 0;
			for (const auto& file : std::filesystem::directory_iterator(cache_directory()))
			{
				if (file.is_regular_file() && valid_hash(file.path().filename().string()))
				{
					total += file.file_size();
					files.push_back(file);
				}
			}
			std::ranges::sort(files, {}, [](const auto& file) { return file.last_write_time(); });
			for (const auto& file : files)
			{
				if (total <= cache_limit)
				{
					break;
				}
				const auto size = file.file_size();
				if (std::filesystem::remove(file.path()))
				{
					total -= size;
				}
			}
		}

		std::filesystem::path remembered_hash_path(const tool& t)
		{
			return cache_directory() / (t.id + ".hash");
		}

		void remember_download(const tool& t, const std::string& hash, const std::filesystem::path& file)
		{
			try
			{
				if (std::filesystem::file_size(file) > cache_limit)
				{
					return;
				}
				std::filesystem::create_directories(cache_directory());
				std::filesystem::copy_file(file, cache_directory() / hash,
					std::filesystem::copy_options::overwrite_existing);
				utils::io::write_file_atomically(remembered_hash_path(t), hash);
				trim_cache();
			}
			catch (const std::exception& e)
			{
				printf("Could not cache %s: %s\n", t.name.c_str(), e.what());
			}
		}

		// A tool file that a profile switch removes but no download can bring back (edited by the
		// player, an older release, or not from b2) is moved here and restored when it's wanted again.
		// Profiles can use different install folders, so each folder keeps its own copy.
		std::filesystem::path kept_file_path(const tool& t, const std::filesystem::path& root)
		{
			std::error_code ec;
			auto folder = std::filesystem::weakly_canonical(root, ec).native();
			if (ec)
			{
				folder = root.native();
			}
			std::ranges::transform(folder, folder.begin(), [](const wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
			// a defined hash, so the folder name stays the same across launcher builds
			const auto utf8 = utils::string::to_utf8(folder);
			const auto key = std::format("{:08x}", utils::crc32::from_data(utf8.data(), utf8.size()));
			return profiles::data_directory() / "kept-tools" / key / t.id;
		}

		bool has_kept_file(const tool& t, const std::filesystem::path& root)
		{
			std::error_code ec;
			return !is_archive(t) && std::filesystem::is_regular_file(kept_file_path(t, root), ec);
		}

		void keep_file(const tool& t, const std::filesystem::path& root)
		{
			const auto file = root / t.install_path;
			const auto kept = kept_file_path(t, root);
			std::error_code ec;
			if (std::filesystem::exists(kept, ec))
			{
				// never replace an edited copy kept earlier, the tool stays installed instead
				throw std::runtime_error(localization::format(localization::entry::tools_err_edited_copy_kept,
					utils::io::path_to_utf8(kept.parent_path())));
			}
			std::filesystem::create_directories(kept.parent_path());
			if (!MoveFileExW(file.c_str(), kept.c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH))
			{
				throw std::system_error(GetLastError(), std::system_category(),
					localization::c_str(localization::entry::tools_err_keep_file));
			}
		}

		bool restore_kept_file(const tool& t, const std::filesystem::path& root)
		{
			if (!has_kept_file(t, root))
			{
				return false;
			}
			const auto kept = kept_file_path(t, root);

			const auto destination = root / t.install_path;
			std::filesystem::create_directories(destination.parent_path());
			if (!MoveFileExW(kept.c_str(), destination.c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH))
			{
				throw std::system_error(GetLastError(), std::system_category(),
					localization::c_str(localization::entry::tools_err_restore_file));
			}
			return true;
		}

		// cached downloads that can stand in for a tool offline, best first
		std::array<std::string, 2> cache_candidates(const tool& t)
		{
			return { utils::io::read_file(remembered_hash_path(t)), t.hash };
		}

		// Whether obtain() has a cached download to fall back on. Existence only, obtain() verifies it.
		bool has_cached_copy(const tool& t)
		{
			return std::ranges::any_of(cache_candidates(t), [](const std::string& hash)
			{
				std::error_code ec;
				return valid_hash(hash) && std::filesystem::is_regular_file(cache_directory() / hash, ec);
			});
		}

		std::filesystem::path offline_file(const tool& t)
		{
			for (const auto& hash : cache_candidates(t))
			{
				if (auto file = cached_file(hash); !file.empty())
				{
					return file;
				}
			}
			return {};
		}

		void obtain(const tool& t, const std::optional<remote_info>& remote,
			const std::filesystem::path& temp, const overlay::progress& progress, const bool allow_offline)
		{
			if (remote && valid_hash(remote->checksum))
			{
				try
				{
					const auto cached = cached_file(remote->checksum);
					if (!cached.empty())
					{
						std::filesystem::copy_file(cached, temp);
						return;
					}

					const auto status = localization::format(localization::entry::tools_status_downloading, t.name);
					utils::http::download_file(remote->download_url, temp,
						[&](uint64_t now, uint64_t total)
					{
						return progress(status, total ? static_cast<float>(now) / static_cast<float>(total) : -1.0f);
					});
					if (progress.cancelled())
					{
						return;
					}
					if (!utils::b2::verify_file(temp, remote->checksum))
					{
						throw std::runtime_error(localization::c_str(localization::entry::tools_err_hash_verification));
					}

					remember_download(t, remote->checksum, temp);
					return;
				}
				catch (...)
				{
					if (!allow_offline || progress.cancelled())
					{
						throw;
					}
					const auto cached = offline_file(t);
					if (cached.empty())
					{
						throw;
					}
					std::filesystem::copy_file(cached, temp, std::filesystem::copy_options::overwrite_existing);
					return;
				}
			}

			const auto cached = allow_offline ? offline_file(t) : std::filesystem::path{};
			if (cached.empty())
			{
				throw std::runtime_error(localization::c_str(localization::entry::tools_err_no_download_or_cache));
			}
			std::filesystem::copy_file(cached, temp);
		}

		void replace_file(const std::filesystem::path& source, const std::filesystem::path& destination)
		{
			if (!MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
			{
				throw std::system_error(GetLastError(), std::system_category(),
					localization::c_str(localization::entry::tools_err_replace_file));
			}
		}

		void install(const tool& t, const std::filesystem::path& root,
			const std::optional<remote_info>& remote, const overlay::progress& progress, const bool allow_offline)
		{
			const auto destination = root / t.install_path;
			GUID id;
			wchar_t suffix[39];
			if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, suffix, ARRAYSIZE(suffix)))
			{
				throw std::runtime_error(localization::c_str(localization::entry::tools_err_allocate_staging));
			}
			auto temp = destination;
			temp += suffix;
			temp += L".download";
			std::filesystem::create_directories(destination.parent_path());
			const auto cleanup = utils::finally([&]
			{
				std::error_code ec;
				std::filesystem::remove(temp, ec);
			});

			obtain(t, remote, temp, progress, allow_offline);
			if (progress.cancelled())
			{
				return;
			}

			if (is_archive(t))
			{
				auto staging = temp;
				staging += ".extract";
				std::filesystem::create_directory(staging);
				const auto cleanup_staging = utils::finally([&]
				{
					std::error_code ec;
					std::filesystem::remove_all(staging, ec);
				});

				const auto status = localization::format(localization::entry::tools_status_extracting, t.name);
				const auto extracted = utils::zip::extract(temp, staging, [&](size_t now, size_t total)
				{
					return progress(status, total ? static_cast<float>(now) / static_cast<float>(total) : -1.0f);
				});
				if (progress.cancelled())
				{
					return;
				}
				if (extracted.empty() || !std::ranges::all_of(extracted, is_safe_relative))
				{
					throw std::runtime_error(localization::c_str(localization::entry::tools_err_archive_no_files));
				}

				const std::lock_guard files_lock(get_files_mutex());
				const auto target = root / t.extract_path;
				auto owned = read_manifest(t, root);
				const auto old = owned;
				const auto contains_path = [](const auto& paths, const auto& path)
				{
					return std::ranges::any_of(paths, [&](const auto& other)
					{
						const auto a = path.lexically_normal().make_preferred();
						const auto b = other.lexically_normal().make_preferred();
						return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
					});
				};
				for (const auto& rel : extracted)
				{
					if (!contains_path(owned, rel))
					{
						if (std::filesystem::exists(target / rel))
						{
							throw std::runtime_error(localization::c_str(localization::entry::tools_err_file_occupies_archive));
						}
						owned.push_back(rel);
					}
				}

				// Keep ownership of any files already copied if an archive operation fails.
				remove_file(destination);
				write_manifest(t, root, owned);
				for (const auto& rel : extracted)
				{
					std::filesystem::create_directories((target / rel).parent_path());
					replace_file(staging / rel, target / rel);
				}
				for (const auto& rel : old)
				{
					if (!contains_path(extracted, rel))
					{
						remove_file(target / rel);
					}
				}
				write_manifest(t, root, extracted);
				replace_file(temp, destination);
				return;
			}

			const std::lock_guard files_lock(get_files_mutex());
			replace_file(temp, destination);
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
				localization::c_str(localization::entry::tools_task_checking_updates),
				[this, hashes](const overlay::progress& progress)
			{
				progress(localization::c_str(localization::entry::tools_status_getting_metadata), -1.0f);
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

	bool migrate_selection(config::user_config& settings)
	{
		if (settings.wanted_tools || utils::plutonium::install_path_error(settings))
		{
			return false;
		}

		const auto root = utils::plutonium::get_install_path(settings);
		config::tool_selections selection;
		for (const auto& t : registered_tools)
		{
			// Older launchers considered an archive installed if its manifest existed.
			if (utils::io::file_exists(root / t.install_path)
				&& (!is_archive(t) || utils::io::file_exists(get_manifest_path(t, root))))
			{
				selected_ids(selection, t.game_id).push_back(t.id);
			}
		}
		settings.wanted_tools = std::move(selection);
		return true;
	}

	namespace
	{
		bool tasks_busy()
		{
			return overlay::busy() || overlay::busy(overlay::task_slot::background);
		}

		// Whether the tool files in the install folder differ from the profile's selection.
		bool changes_needed(const config::user_config& settings)
		{
			if (!settings.wanted_tools)
			{
				return true;
			}

			try
			{
				const std::lock_guard files_lock(get_files_mutex());
				const auto root = utils::plutonium::get_install_path(settings);
				const auto desired = desired_tools(*settings.wanted_tools);
				return std::ranges::any_of(registered_tools, [&](const tool& t)
				{
					std::error_code ec;
					if (std::ranges::find(desired, &t) != desired.end())
					{
						return !is_installed(t, root);
					}
					// anything the removal pass would delete, the archive's extracted files included
					return std::filesystem::exists(root / t.install_path, ec)
						|| (is_archive(t) && std::filesystem::exists(get_manifest_path(t, root), ec));
				});
			}
			catch (const std::exception&)
			{
				return true;
			}
		}

		std::string reconcile_tools(const config::user_config& settings, const bool online,
			const overlay::progress& progress, const std::string& update_game, const tool* refresh = nullptr)
		{
			std::string warnings;
			const auto warn = [&](const std::string& status, const std::string& detail)
			{
				if (!progress.cancelled())
				{
					const auto line = std::format("{} ({}).", status, detail);
					printf("%s\n", line.c_str());
					if (!warnings.empty())
					{
						warnings += '\n';
					}
					warnings += line;
					if (!launcher::get()->headless_)
					{
						progress(status, -1.0f);
						progress.wait(4.0f);
					}
				}
			};

			try
			{
				if (const auto* error = utils::plutonium::install_path_error(settings))
				{
					throw std::runtime_error(error);
				}
				if (!settings.wanted_tools)
				{
					throw std::runtime_error(localization::c_str(localization::entry::tools_err_save_profile_tools));
				}

				progress(localization::c_str(localization::entry::tools_status_checking_profile_tools), -1.0f);
				const auto lock = lock_tool_changes(progress);
				const auto root = utils::plutonium::get_install_path(settings);
				const auto desired = desired_tools(*settings.wanted_tools);

				// Before removing tools, learn which of their files a download can bring back.
				// The rest (edited by the player, or not from b2) are kept aside instead.
				if (online)
				{
					std::vector<std::string> unchecked;
					for (const auto& t : registered_tools)
					{
						std::error_code ec;
						const auto path = root / t.install_path;
						if (std::ranges::find(desired, &t) != desired.end() || !std::filesystem::exists(path, ec))
						{
							continue;
						}
						const auto hash = get_checksum(path);
						if (valid_hash(hash) && hash != t.hash && !get_remote_storage().get(hash))
						{
							unchecked.push_back(hash);
						}
					}
					if (!unchecked.empty())
					{
						progress(localization::c_str(localization::entry::tools_status_getting_metadata), -1.0f);
						try
						{
							get_remote_storage().check(make_request(unchecked));
						}
						catch (...)
						{
							// unknown files are kept aside, so a failed check only costs an offline copy
						}
					}
				}

				std::vector<const tool*> failed_removals;
				for (const auto& t : registered_tools)
				{
					if (progress.cancelled())
					{
						return warnings;
					}
					if (std::ranges::find(desired, &t) != desired.end())
					{
						continue;
					}

					try
					{
						const std::lock_guard files_lock(get_files_mutex());
						const auto path = root / t.install_path;
						if (std::filesystem::exists(path) || (is_archive(t)
							&& std::filesystem::exists(get_manifest_path(t, root))))
						{
							const auto hash = get_checksum(path);
							// the remote cache also stores an empty answer for hashes b2 doesn't know
							const auto check = get_remote_storage().get(hash);
							const auto known = hash == t.hash || (check && check->latest());
							if (!is_archive(t) && std::filesystem::is_regular_file(path) && !known)
							{
								keep_file(t, root);
							}
							else if (known && cached_file(hash).empty())
							{
								remember_download(t, hash, path);
							}
							remove_tool(t, root);
						}
					}
					catch (const std::exception& e)
					{
						failed_removals.push_back(&t);
						warn(localization::format(localization::entry::tools_err_could_not_remove, t.name), e.what());
					}
				}

				const bool missing = std::ranges::any_of(desired, [&](const auto* t)
				{
					return !is_installed(*t, root);
				});
				const bool check_updates = std::ranges::any_of(desired, [&](const auto* t)
				{
					return t->game_id == update_game;
				});
				if (online && (missing || check_updates || refresh) && !progress.cancelled())
				{
					progress(localization::c_str(localization::entry::tools_status_getting_metadata), -1.0f);
					std::vector<local_tool> locals;
					std::vector<std::string> hashes;
					gather_locals(root, update_game, locals, hashes);
					try
					{
						get_remote_storage().check(make_request(hashes));
					}
					catch (...)
					{
						// A failed refresh still allows a previously verified cache entry.
					}
				}

				for (const auto* t : desired)
				{
					if (progress.cancelled())
					{
						break;
					}
					if (std::ranges::any_of(failed_removals, [&](const auto* other) { return conflicts(*t, *other); }))
					{
						warn(localization::format(localization::entry::tools_err_could_not_apply, t->name),
							std::string(localization::get(localization::entry::tools_err_conflicting_tool)));
						continue;
					}

					auto installed = is_installed(*t, root);
					if (!installed)
					{
						try
						{
							const std::lock_guard files_lock(get_files_mutex());
							installed = restore_kept_file(*t, root);
						}
						catch (const std::exception& e)
						{
							// a download would replace the player's kept file, so leave the tool missing
							warn(localization::format(localization::entry::tools_err_could_not_restore, t->name), e.what());
							continue;
						}
					}
					const auto remote = online ? get_latest(*t) : std::nullopt;
					bool update = false;
					if (installed && online && remote && t->game_id == update_game)
					{
						const auto hash = get_checksum(root / t->install_path);
						const auto check = get_remote_storage().get(hash);
						update = hash != remote->checksum && check && check->new_file.has_value();
					}
					if (installed && t != refresh && !update)
					{
						continue;
					}
					try
					{
						install(*t, root, remote, progress, !installed);
					}
					catch (const std::exception& e)
					{
						warn(localization::format(installed
							? localization::entry::tools_err_could_not_update
							: localization::entry::tools_err_could_not_install, t->name), e.what());
					}
				}
			}
			catch (const std::exception& e)
			{
				warn(std::string(localization::get(localization::entry::tools_err_could_not_apply_profile)), e.what());
			}
			return warnings;
		}
	}

	std::string reconcile(const config::user_config& settings, const bool online, const overlay::progress& progress,
		const std::string& update_game)
	{
		return reconcile_tools(settings, online, progress, update_game);
	}

	void queue_reconcile()
	{
		reconcile_pending = true;
	}

	void run_queued()
	{
		if (!reconcile_pending || tasks_busy())
		{
			return;
		}
		reconcile_pending = false;
		if (utils::plutonium::install_path_error() || updater::pluto::needs_recovery())
		{
			return;
		}

		if (migrate_selection(config::info) && !config::save())
		{
			config::info.wanted_tools.reset();
		}
		if (!changes_needed(config::info))
		{
			return;
		}
		const auto online = launcher::get()->online_;
		overlay::run_task(localization::c_str(localization::entry::tools_task_applying),
			[settings = config::info, online](const overlay::progress& progress)
		{
			reconcile_tools(settings, online, progress, {});
		});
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

		const auto root = utils::plutonium::get_install_path();
		gather_locals(root, game_id, locals, wanted);
		const auto desired = config::info.wanted_tools
			? desired_tools(*config::info.wanted_tools) : std::vector<const tool*>{};
		if (launcher::get()->online_ && !tasks_busy())
		{
			get_remote_storage().refresh(wanted);
		}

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
					.installed = local.installed,
					.wanted = std::ranges::find(desired, local.def) != desired.end()
				});

				continue;
			}

			auto status = state::unavailable;

			if (!local.installed)
			{
				if (latest || has_kept_file(*local.def, root) || has_cached_copy(*local.def))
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
				.installed = local.installed,
				.wanted = std::ranges::find(desired, local.def) != desired.end()
			});
		}

		return result;
	}

	void set_wanted(const tool& t, const bool wanted)
	{
		if (tasks_busy() || updater::pluto::needs_recovery() || utils::plutonium::install_path_error()
			|| !config::info.wanted_tools)
		{
			return;
		}

		auto& selection = *config::info.wanted_tools;
		const auto previous = selection;
		const auto desired = desired_tools(selection);
		const auto selected = wanted && std::ranges::find(desired, &t) != desired.end();
		// RETRY on a missing tool installs it normally, so a kept file is restored first
		const auto refresh = selected && is_installed(t, utils::plutonium::get_install_path()) ? &t : nullptr;
		if (wanted && !selected)
		{
			for (const auto& other : registered_tools)
			{
				if (conflicts(t, other))
				{
					const auto game = std::ranges::find(selection, other.game_id, &config::tool_selection::game_id);
					if (game != selection.end())
					{
						std::erase(game->ids, other.id);
					}
				}
			}
			selected_ids(selection, t.game_id).push_back(t.id);
		}
		else if (!wanted)
		{
			std::erase(selected_ids(selection, t.game_id), t.id);
		}

		const auto saved = selection == previous || config::save();
		if (!saved)
		{
			selection = previous;
		}
		const auto online = launcher::get()->online_;
		overlay::run_task(localization::c_str(localization::entry::tools_task_applying),
			[saved, error = config::save_error(), settings = config::info, online, refresh](
				const overlay::progress& progress)
		{
			if (!saved)
			{
				progress(localization::format(localization::entry::tools_err_save_profile_tools_detail, error), -1.0f);
				progress.wait(5.0f);
				return;
			}
			reconcile_tools(settings, online, progress, {}, refresh);
		});
	}
}
#endif
