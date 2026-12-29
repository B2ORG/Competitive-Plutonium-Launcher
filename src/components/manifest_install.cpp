#include <std_include.hpp>

#ifdef CPL_MANIFEST_TOOLS
#include "manifest_install.hpp"
#include "localization.hpp"
#include <utils/finally.hpp>
#include <utils/http.hpp>
#include <utils/plutonium.hpp>
#include <utils/manifest_archive.hpp>
#include <set>
#include <charconv>

namespace tools::manifest_install
{
	namespace
	{
		namespace fs = std::filesystem;
		using namespace utils::tool_manifest;

		std::mutex commit_mutex;

		bool plain(const fs::path& path, bool directory)
		{
			const auto flags = GetFileAttributesW(path.c_str());
			return flags != INVALID_FILE_ATTRIBUTES && !(flags & FILE_ATTRIBUTE_REPARSE_POINT)
				&& bool(flags & FILE_ATTRIBUTE_DIRECTORY) == directory;
		}

		bool numbered(std::wstring_view name, std::wstring_view prefix)
		{
			return name.starts_with(prefix) && name.size() > prefix.size()
				&& name.find_first_not_of(L"0123456789", prefix.size()) == name.npos;
		}

		bool guid(std::wstring_view name)
		{
			if (name.size() != 38 || name.front() != L'{' || name.back() != L'}') return false;
			GUID id;
			return SUCCEEDED(CLSIDFromString(std::wstring(name).c_str(), &id));
		}

		bool abandoned_stage(std::wstring_view name, bool install)
		{
			const std::wstring_view prefix = install ? L".cpl-" : L"prefetch-";
			if (!name.starts_with(prefix)) return false;
			name.remove_prefix(prefix.size());
			// Earlier installers used only a GUID and held tool-files.lock.
			if (install && guid(name)) return true;
			const auto dash = name.find(L'-');
			if (dash == name.npos || !numbered(name.substr(0, dash), L"")) return false;
			if (install ? !guid(name.substr(dash + 1)) : !numbered(name.substr(dash), L"-")) return false;
			const auto pid = utils::string::to_utf8(std::wstring(name.substr(0, dash)));
			DWORD owner{};
			if (std::from_chars(pid.data(), pid.data() + pid.size(), owner).ec != std::errc{} || !owner) return false;
			// Prefetch intentionally releases tool-files.lock before starting HTTP.
			const auto process = OpenProcess(SYNCHRONIZE, FALSE, owner);
			if (!process) return GetLastError() == ERROR_INVALID_PARAMETER;
			const auto finished = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
			CloseHandle(process);
			return finished;
		}

		// A crash can strand multi-GB archives or extracted files. Accept only
		// our exact staging layout. In particular old-* may be the player's only
		// remaining copy after an interrupted commit. Leave that entire tree alone.
		void clean_stage(const fs::path& stage)
		{
			if (!plain(stage, true)) return;
			std::vector<fs::path> files, folders;
			for (const auto& entry : fs::directory_iterator(stage))
			{
				const auto& path = entry.path();
				const auto name = path.filename().wstring();
				if (numbered(name, L"archive-") && plain(path, true))
				{
					for (const auto& member : fs::directory_iterator(path))
					{
						if (!numbered(member.path().filename().wstring(), L"") || !plain(member.path(), false)) return;
						files.push_back(member.path());
					}
					folders.push_back(path);
					continue;
				}
				auto base = std::wstring_view(name);
				if (base.ends_with(L".tmp") && base.size() >= 42 && guid(base.substr(base.size() - 42, 38)))
					base.remove_suffix(42);
				if (!plain(path, false) || !(base == L"payload" || numbered(base, L"download-")
					|| numbered(base, L"asset-") || numbered(base, L"new-"))) return;
				files.push_back(path);
			}
			for (const auto& path : files) DeleteFileW(path.c_str());
			for (const auto& path : folders) RemoveDirectoryW(path.c_str());
			RemoveDirectoryW(stage.c_str());
		}

		fs::path cache_stage(const fs::path& cache)
		{
			// Play and prefetch may publish different files in the same clock tick.
			static std::atomic<uint64_t> next{ GetTickCount64() << 16 };
			return cache.parent_path() / std::format("prefetch-{}-{}", GetCurrentProcessId(), ++next);
		}

		// Copy into an existing cleanup layout on the cache volume. Only a
		// completed payload may become visible to Play or another launcher.
		bool cache_copy(const fs::path& source, const fs::path& target)
		{
			std::error_code ec;
			const auto stage = cache_stage(target.parent_path());
			if (!fs::create_directories(stage, ec)) return false;
			const auto copy = stage / "payload";
			const auto cleanup = utils::finally([&] { DeleteFileW(copy.c_str()); RemoveDirectoryW(stage.c_str()); });
			return fs::copy_file(source, copy, ec) && MoveFileExW(copy.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING);
		}

		void remember(const fs::path& source, const fs::path& cache, const file& item)
		{
			std::error_code ec;
			// Offline package installs read the original archive, never its individual members.
			if (item.packaged() && item.archive)
			{
				return;
			}
			fs::create_directories(cache, ec);
			if (!cache_copy(source, cache / item.digest())) return;
			fs::last_write_time(cache / item.digest(), fs::file_time_type::clock::now(), ec);
		}

		// A package archive can change even if every listed file is unchanged. Cache
		// it per release for Play, and revalidate the selected subtree on use.
		std::string cache_key(const file& f)
		{
			if (!f.packaged() || !f.archive) return f.digest();
			const auto key = f.release + "\n" + f.url;
			const auto hash = sha256_bytes({ reinterpret_cast<const uint8_t*>(key.data()), key.size() });
			if (hash.empty()) throw std::runtime_error(localization::c_str(localization::entry::patches_err_checksum));
			return "arc-" + hash;
		}

		struct download_set
		{
			fs::path staging, cache;
			bool online;
			const overlay::progress& progress;
			std::map<std::string, fs::path> downloads;

			std::map<std::string, std::vector<utils::manifest_archive::member>> archives;
			size_t next_archive = 0;
			std::map<std::string, size_t> uses;

			const fs::path& fetch(const file& item)
			{
				const auto name = utils::io::path_to_utf8((item.packaged() && item.archive ? item.package : item.path).filename());
				if (!online)
				{
					throw std::runtime_error(localization::format(localization::entry::patches_err_offline_copy, name));
				}
				auto& source = downloads[item.url];
				if (source.empty())
				{
					source = staging / std::format("download-{}", downloads.size());
					// A slow transfer can take as long as it needs while bytes keep arriving.
					using clock = std::chrono::steady_clock;
					auto last_change = clock::now();
					uint64_t received = 0;
					bool stalled = false, checked_space = false;
					const auto status = localization::format(localization::entry::tools_status_downloading, name);
					try
					{
						const auto report = [&](uint64_t now, uint64_t total)
						{
							if (total && !checked_space)
							{
								checked_space = true;
								std::error_code ec;
								const auto free = fs::space(staging, ec).available;
								if (!ec && total > now && total - now > free)
								{
									printf("Insufficient disk space for %s\n", name.c_str());
									return false;
								}
							}
							if (now != received)
							{
								received = now;
								last_change = clock::now();
							}
							stalled = clock::now() - last_change >= 15s;
							return !stalled && progress(status,
								total ? static_cast<float>(now) / static_cast<float>(total) : -1.0f);
						};
						utils::http::download_file(item.url, source, report);
					}
					catch (const std::exception& e)
					{
						printf("Download failed for %s: %s\n", name.c_str(), e.what());
						throw std::runtime_error(localization::format(stalled
							? localization::entry::patches_err_stalled : localization::entry::patches_err_download, name));
					}
				}
				return source;
			}

			const auto& unpack(const file& first, const fs::path& source, bool loose, bool verify_only)
			{
				auto [it, inserted] = archives.try_emplace(first.url);
				if (inserted)
				{
					const auto label = utils::io::path_to_utf8((first.packaged() ? first.package : first.path).filename());
					const auto status = localization::format(localization::entry::tools_status_extracting, label);
					it->second = utils::manifest_archive::stage_packages(source,
						staging / std::format("archive-{}", ++next_archive), label,
						[&](float fraction) { return progress(status, fraction); }, loose, verify_only);
				}
				return it->second;
			}

			void packages(const std::vector<file>& requested, std::vector<file>& expanded,
				std::map<fs::path, fs::path, path_less>& staged, const bool prefetch, package_output* output = nullptr)
			{
				// One archive may supply multiple packages and loose scripts. Validate
				// all package selections before accepting an existing local download.
				using packages_by_path = std::map<fs::path, std::vector<file>, path_less>;
				std::map<std::string, packages_by_path> groups;
				std::unordered_set<std::string> loose;
				std::set<fs::path, path_less> targets;
				for (const auto& item : requested)
				{
					++uses[item.url];
					if (item.packaged() && item.archive) groups[item.url][item.package].push_back(item);
					else
					{
						if (item.archive) loose.insert(item.url);
						targets.insert(item.path);
						expanded.push_back(item);
					}
				}
				std::unordered_set<fs::path> used;
				for (const auto& [url, packages] : groups)
				{
					if (progress.cancelled()) return;
					const auto& first = packages.begin()->second.front();
					const auto cached = cache / cache_key(first);
					const bool mixed = loose.contains(url);
					bool local = fs::is_regular_file(cached);
					if (local && prefetch && (!mixed || std::ranges::all_of(expanded, [&](const file& item)
						{ return item.url != url || !item.archive || matches(cache / item.digest(), item); }))) continue;
					if (!online && !local)
						throw std::runtime_error(localization::format(localization::entry::patches_err_offline_copy, utils::io::path_to_utf8(first.package.filename())));

					std::vector<std::pair<file, fs::path>> selected;
					std::unordered_set<fs::path> filtered;
					for (;;)
					{
						const auto& source = local ? cached : fetch(first);
						try
						{
							const auto& entries = unpack(first, source, mixed, prefetch && !mixed);
							if (progress.cancelled()) return;
							for (const auto& [path, items] : packages)
							{
								const auto skipped = utils::manifest_archive::select_package(entries, items, [&](const file& asset, const fs::path& temp)
								{
									if (!prefetch) selected.emplace_back(asset, temp);
								});
								if (skipped) filtered.insert(path);
							}
							if (mixed)
								for (const auto& item : expanded)
									if (item.archive && item.url == url) utils::manifest_archive::select_loose(entries, item);
						}
						catch (const std::exception&)
						{
							if (!local || progress.cancelled()) throw;
							// Don't let an invalid cached archive suppress the next prefetch.
							std::error_code ec;
							fs::remove(cached, ec);
							if (!online) throw;
							// Stale, damaged or missing a required variant. Retry once online.
							local = false;
							archives.erase(url);
							filtered.clear();
							selected.clear();
							continue;
						}
						if (!local)
						{
							std::error_code ec;
							fs::create_directories(cache, ec);
							// The extracted files have independent numeric staging names.
							if (MoveFileExW(source.c_str(), cached.c_str(), MOVEFILE_REPLACE_EXISTING)
								|| (GetLastError() == ERROR_NOT_SAME_DEVICE && cache_copy(source, cached)))
								downloads[url] = cached;
							else printf("Could not save package archive to %ls\n", cached.c_str());
						}
						break;
					}
					if (output) output->filtered.merge(filtered);
					for (auto& [asset, temp] : selected)
					{
						if (progress.cancelled()) return;
						if (!targets.insert(asset.path).second)
							throw std::runtime_error(localization::c_str(localization::entry::patches_err_duplicate_path));
						if (!used.insert(temp).second)
						{
							const auto copy = staging / std::format("asset-{}", staged.size());
							fs::copy_file(temp, copy);
							temp = copy;
						}
						staged.emplace(asset.path, temp);
						expanded.push_back(std::move(asset));
					}
				}
			}

			void obtain(const file& item, const fs::path& target, bool prefetch = false)
			{
				const auto cached = cache / item.digest();
				if (fs::is_regular_file(cached))
				{
					if (prefetch && matches(cached, item)) return;
					if (!prefetch)
					{
						fs::copy_file(cached, target);
						if (matches(target, item))
						{
							std::error_code ec;
							fs::last_write_time(cached, fs::file_time_type::clock::now(), ec);
							return;
						}
						fs::remove(target);
					}
				}
				if (item.archive)
				{
					const auto& entries = archives.contains(item.url) ? archives.at(item.url) : unpack(item, fetch(item), true, false);
					if (progress.cancelled()) return;
					fs::copy_file(utils::manifest_archive::select_loose(entries, item).staged, target);
				}
				else
				{
					const auto& source = fetch(item);
					if (uses.at(item.url) == 1) fs::rename(source, target);
					else fs::copy_file(source, target);
				}
				if (!matches(target, item))
					throw std::runtime_error(localization::format(localization::entry::patches_err_file_verification,
						utils::io::path_to_utf8(item.path.filename())));
				if (prefetch)
				{
					fs::create_directories(cache);
					if (!MoveFileExW(target.c_str(), cached.c_str(), MOVEFILE_REPLACE_EXISTING))
						printf("Could not save prepared tool (error %lu)\n", GetLastError());
				}
				else remember(target, cache, item);
			}
		};

		void prune_package_folders(const fs::path& root, const std::vector<file>& removed)
		{
			// Reverse path order visits children before their parents. Only consider
			// ancestors of managed files, stopping at the individual mod/map root.
			std::set<fs::path, std::greater<>> folders;
			for (const auto& item : removed)
			{
				if (!item.packaged() || item.package.empty() || !safe_package_path(item.path.lexically_relative(item.package)))
					continue;
				for (auto dir = item.path.parent_path(); !dir.empty(); dir = dir.parent_path())
				{
					if (!folders.insert(dir).second || dir == item.package) break;
				}
			}
			for (const auto& dir : folders)
			{
				// Recheck for links. RemoveDirectoryW cannot delete a file or a
				// nonempty directory, even if a player added data during the uninstall.
				const auto path = destination(root, { dir });
				if (RemoveDirectoryW(path.c_str())) continue;
				const auto error = GetLastError();
				if (error != ERROR_DIR_NOT_EMPTY && error != ERROR_PATH_NOT_FOUND && error != ERROR_FILE_NOT_FOUND)
					printf("Could not remove empty package folder %ls (error %lu)\n", path.c_str(), error);
			}
		}

		struct change
		{
			fs::path target, staged, backup;
			const file* item = nullptr;
			const file* previous = nullptr;
			file_check* checked = nullptr;
			bool repair = false, preserve = false, saved = false, written = false;
		};

		void move(const fs::path& from, const fs::path& to)
		{
			if (!MoveFileW(from.c_str(), to.c_str()))
			{
				throw std::system_error(GetLastError(), std::system_category(), localization::c_str(localization::entry::patches_err_move));
			}
		}
	}

	file_check file_check::read(const fs::path& path, const bool protect, const overlay::progress* progress)
	{
		file_check result;
		std::uint32_t crc = 0;
		result.sha256 = utils::tool_manifest::sha256(path, &crc, protect ? &result.guard : nullptr,
			[progress] { return progress && progress->cancelled(); });
		if (!result.sha256.empty()) result.crc32 = utils::crc32::to_readable_string(crc);
		return result;
	}

	bool file_check::matches(const file& item) const
	{
		return !sha256.empty() && !item.digest().empty()
			&& (item.crc32.empty() || item.crc32 == crc32)
			&& (item.sha256.empty() || item.sha256 == sha256);
	}

	bool file_check::protects(const fs::path& path) const
	{
		if (!guard) return false;
		// A parent directory may have been renamed since the scan.
		const auto current = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr,
			OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		if (current == INVALID_HANDLE_VALUE) return false;
		const auto close = utils::finally([&] { CloseHandle(current); });
		FILE_ID_INFO a{}, b{};
		return GetFileInformationByHandleEx(guard.get(), FileIdInfo, &a, sizeof(a))
			&& GetFileInformationByHandleEx(current, FileIdInfo, &b, sizeof(b))
			&& a.VolumeSerialNumber == b.VolumeSerialNumber && !memcmp(&a.FileId, &b.FileId, sizeof(a.FileId));
	}

	void wait_for_commit()
	{
		// Play cancels staging first. Only the local transaction can still be writing game files.
		const std::lock_guard lock(commit_mutex);
	}

	bool prepared(const file& item, const fs::path& cache)
	{
		std::error_code ec;
		return fs::is_regular_file(cache / cache_key(item), ec);
	}

	// Automatic package downloads are temporary. Keep shared payloads until
	// the remaining projects have had a chance to use them.
	void release_packages(const catalog& completed, const catalog& projects, const fs::path& cache)
	{
		std::unordered_set<std::string> discard;
		for (const auto& project : completed)
			for (const auto& f : project->files)
				if (f.packaged()) discard.insert(cache_key(f));
		if (discard.empty()) return;
		for (const auto& project : projects)
		{
			if (std::ranges::contains(completed, project)) continue;
			for (const auto& f : project->files) discard.erase(cache_key(f));
		}
		for (const auto& key : discard)
		{
			std::error_code ec;
			fs::remove(cache / key, ec);
		}
	}

	void cleanup_interrupted(const fs::path& root, const fs::path& cache)
	{
		// One shallow pass on startup/refresh, even offline. Never delay Play.
		for (const auto& folder : { root, cache.parent_path() })
		{
			if (!plain(folder, true)) continue;
			try
			{
				for (const auto& entry : fs::directory_iterator(folder))
				{
					const auto& path = entry.path();
					const auto name = path.filename().wstring();
					if (abandoned_stage(name, folder == root)) clean_stage(path);
				}
			}
			catch (const fs::filesystem_error& e)
			{
				printf("Could not clean interrupted downloads: %s\n", e.what());
			}
		}
	}

	// Only a complete, confirmed catalog can retire offline copies. Never evict
	// another project's pending update to make room for a newly downloaded one.
	void prune_cache(const catalog& projects, const fs::path& cache)
	{
		if (!plain(cache, true)) return;
		std::unordered_set<std::string> keep;
		for (const auto& project : projects)
			for (const auto& f : project->files)
				keep.insert(cache_key(f));
		for (const auto& entry : fs::directory_iterator(cache))
		{
			const auto key = entry.path().filename().string();
			const auto prefix = (key.starts_with("arc-") || key.starts_with("zip-")) ? 4u : key.starts_with("0x") ? 2u : 0u;
			if (!keep.contains(key) && entry.is_regular_file() && key.size() == prefix + (prefix == 2 ? 8 : 64)
				&& key.find_first_not_of("0123456789ABCDEFabcdef", prefix) == std::string::npos)
			{
				std::error_code ec;
				fs::remove(entry.path(), ec);
			}
		}
	}

	void prefetch(const std::vector<file>& files, const fs::path& cache, const overlay::progress& progress)
	{
		if (files.empty()) return;
		const auto staging = cache_stage(cache);
		if (!fs::create_directories(staging)) return;
		const auto cleanup = utils::finally([&] { std::error_code ec; fs::remove_all(staging, ec); });
		download_set sources{ staging, cache, true, progress };
		std::vector<file> loose;
		std::map<fs::path, fs::path, path_less> staged;
		sources.packages(files, loose, staged, true);
		for (const auto& item : loose)
		{
			if (progress.cancelled()) return;
			const auto target = staging / "payload";
			sources.obtain(item, target, true);
			fs::remove(target);
		}
	}

	void apply(const plan& changes, const fs::path& root, const fs::path& cache,
		const bool online, const overlay::progress& progress, const std::function<void()>& commit, package_output* output,
		std::map<fs::path, file_check, path_less> guarded)
	{
		if (changes.install.empty() && changes.remove.empty())
		{
			commit();
			return;
		}
		GUID id;
		wchar_t suffix[39];
		if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, suffix, ARRAYSIZE(suffix)))
		{
			throw std::runtime_error(localization::c_str(localization::entry::tools_err_allocate_staging));
		}
		const auto staging = root / std::format(L".cpl-{}-{}", GetCurrentProcessId(), suffix);
		fs::create_directories(root);
		if (!fs::create_directory(staging))
		{
			throw std::runtime_error(localization::c_str(localization::entry::patches_err_staging_exists));
		}
		bool keep_backup = false;
		const auto cleanup = utils::finally([&]
		{
			std::error_code ec;
			if (!keep_backup)
			{
				fs::remove_all(staging, ec);
			}
		});

		download_set sources{ staging, cache, online, progress };
		std::vector<file> expanded;
		std::map<fs::path, fs::path, path_less> staged;
		sources.packages(changes.install, expanded, staged, false, output);
		if (progress.cancelled()) return;
		std::vector<change> pending;
		std::map<fs::path, size_t, path_less> positions;
		const auto locate = [&](const file& item) -> change&
		{
			const auto target = destination(root, item);
			const auto [position, inserted] = positions.try_emplace(target, pending.size());
			if (!inserted) return pending[position->second];
			auto& op = pending.emplace_back(change{ .target = target, .item = &item });
			if (fs::is_regular_file(target))
			{
				auto [it, added] = guarded.try_emplace(target);
				if (added) it->second = file_check::read(target, true, &progress);
				if (it->second.protects(target)) op.checked = &it->second;
				else it->second.guard.reset();
			}
			return op;
		};
		for (const auto& item : changes.remove)
		{
			auto& op = locate(item);
			if (op.checked ? op.checked->matches(item) : matches(op.target, item))
			{
				op.previous = &item;
			}
		}
		for (const auto& item : changes.preserve)
		{
			auto& op = locate(item);
			op.previous = &item;
			op.preserve = true;
		}
		for (const auto& item : expanded)
		{
			if (progress.cancelled())
			{
				return;
			}
			auto& op = locate(item);
			// Replace only unchanged archive defaults. Never adopt an existing
			// player file, even if its contents match the default.
			if (item.supplemental && !op.previous && fs::exists(op.target)) continue;
			if (output && item.supplemental) output->assets.push_back(item);
			if (op.checked ? op.checked->matches(item) : matches(op.target, item))
			{
				op.previous = nullptr;
				continue;
			}
			op.repair = !item.supplemental && std::ranges::any_of(changes.repair, [&](const auto& path)
			{
				return same_path(path, item.path) || (item.packaged() && item.archive && same_path(path, item.package / item.path.filename()));
			});
			if (fs::exists(op.target) && !op.previous && !op.repair)
			{
				throw std::runtime_error(localization::format(localization::entry::patches_err_untouched, utils::io::path_to_utf8(item.path)));
			}
			if (!op.staged.empty())
			{
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_same_file));
			}
			if (const auto it = staged.find(item.path); it != staged.end())
			{
				op.staged = it->second;
			}
			else
			{
				op.staged = staging / std::format("new-{}", &op - pending.data());
				if (const auto local = changes.relocate.find(item.path); local != changes.relocate.end())
				{
					fs::copy_file(destination(root, local->second), op.staged);
					if (!matches(op.staged, item))
						throw std::runtime_error(localization::c_str(localization::entry::patches_err_changed));
				}
				else
				{
					sources.obtain(item, op.staged);
				}
			}
		}

		const std::lock_guard lock(commit_mutex);
		const auto launch_lock = utils::plutonium::lock_game_files();
		if (utils::plutonium::recovery_pending(root))
			throw std::runtime_error(localization::c_str(localization::entry::patches_recovery));
		if (utils::plutonium::game_running(root))
			throw std::runtime_error(localization::c_str(localization::entry::patches_game_running));
		if (progress.cancelled())
		{
			return;
		}
		// All payloads have been verified. Finish the transaction even if cancelled now.
		try
		{
			for (auto& op : pending)
			{
				if (!op.previous && op.staged.empty())
				{
					if (output && op.checked && op.checked->protects(op.target))
						output->unchanged.emplace(op.target, file_check{ op.checked->crc32, op.checked->sha256 });
					continue;
				}
				// Recheck directory links after potentially long downloads.
				destination(root, *op.item);
				if (fs::exists(op.target))
				{
					const bool verified = op.repair || (op.previous && (op.checked && op.checked->protects(op.target)
						? op.checked->matches(*op.previous) : matches(op.target, *op.previous)));
					if (!fs::is_regular_file(op.target) || !verified)
					{
						throw std::runtime_error(localization::c_str(localization::entry::patches_err_changed));
					}
					if (op.preserve)
					{
						op.backup = destination(root, { fs::path("repair-backups") / suffix / op.previous->path });
						fs::create_directories(op.backup.parent_path());
					}
					else
					{
						op.backup = staging / std::format("old-{}", &op - pending.data());
					}
					if (op.checked) op.checked->guard.reset();
					move(op.target, op.backup);
					op.saved = true;
					if (op.previous && !op.preserve && !op.previous->packaged())
					{
						remember(op.backup, cache, *op.previous);
					}
				}
				if (!op.staged.empty())
				{
					fs::create_directories(op.target.parent_path());
					move(op.staged, op.target);
					op.written = true;
				}
			}
			commit();
		}
		catch (...)
		{
			for (auto it = pending.rbegin(); it != pending.rend(); ++it)
			{
				if (it->written && !DeleteFileW(it->target.c_str()))
				{
					keep_backup = true;
				}
				if (it->saved && !MoveFileW(it->backup.c_str(), it->target.c_str()))
				{
					keep_backup = true;
				}
			}
			if (keep_backup)
			{
				throw std::runtime_error(localization::format(localization::entry::patches_err_rollback, utils::io::path_to_utf8(staging)));
			}
			throw;
		}

		// Rollback needs the original folders until the inventory commit succeeds.
		try
		{
			prune_package_folders(root, changes.remove);
		}
		catch (const std::exception& e)
		{
			printf("Could not clean up package folders: %s\n", e.what());
		}
	}
}
#endif
