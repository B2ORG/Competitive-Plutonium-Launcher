#include <std_include.hpp>

#include "dxvk.hpp"

#include "localization.hpp"
#include "profiles.hpp"
#include "updater.hpp"
#ifdef CPL_MANIFEST_TOOLS
#include "tools.hpp"
#endif
#include "ui/overlay.hpp"
#include <utils/finally.hpp>
#include <utils/http.hpp>
#include <utils/plutonium.hpp>
#include <utils/steam_shortcut_store.hpp>

#include <bcrypt.h>
#include <wincrypt.h>
#include <charconv>

namespace dxvk
{
	namespace
	{
		constexpr std::string_view release_api = "https://api.github.com/repos/doitsujin/dxvk/releases?per_page=100";
		constexpr auto dll_name = L"d3d9.dll";
		constexpr size_t max_download = 64 * 1024 * 1024;
		constexpr size_t max_archive = 160 * 1024 * 1024;
		constexpr size_t max_dll = 32 * 1024 * 1024;
		constexpr size_t tar_block = 512;

		struct release
		{
			std::string tag, basename, url;
		};

		struct installed_dll
		{
			std::string folder, version, hash, file_id;

			JS_OBJ(folder, version, hash, file_id);
		};

		struct game_state
		{
			std::vector<installed_dll> files;

			JS_OBJ(files);
		};

		struct close_handle
		{
			void operator()(HANDLE handle) const { CloseHandle(handle); }
		};

		using file_handle = std::unique_ptr<void, close_handle>;

		std::runtime_error file_error(const localization::entry operation)
		{
			return std::runtime_error(localization::format(localization::entry::dxvk_err_windows_error,
				localization::get(operation), GetLastError()));
		}

		std::string fetch(const std::string& url, const std::string& label, const size_t limit,
			const overlay::progress& progress)
		{
			const auto deadline = std::chrono::steady_clock::now() + 60s;
			auto body = utils::http::http_get(url, [&](const uint64_t now, const uint64_t total)
			{
				return now <= limit && total <= limit && std::chrono::steady_clock::now() < deadline
					&& progress(label, total ? static_cast<float>(now) / static_cast<float>(total) : -1.0f);
			});
			if (body.size() > limit)
			{
				throw std::runtime_error(localization::c_str(localization::entry::dxvk_err_size_limit));
			}
			return body;
		}

		// "3.x" -> '3'. Returns 0 for anything that isn't an offered branch.
		char branch_major(const std::string& branch)
		{
			return std::ranges::find(branches, branch) != branches.end() ? branch.front() : '\0';
		}

		bool is_valid_tag(const std::string& tag)
		{
			return tag.size() >= 2 && tag.size() <= 64 && tag.front() == 'v'
				&& tag[1] >= '0' && tag[1] <= '9'
				&& tag.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_", 1)
					== std::string::npos;
		}

		bool get_bool(const rapidjson::Value& obj, const char* name)
		{
			return obj.HasMember(name) && obj[name].IsBool() && obj[name].GetBool();
		}

		// The release list is fetched once per launcher run, GitHub limits unauthenticated requests.
		const std::string& get_release_list(const overlay::progress& progress)
		{
			static std::mutex mutex;
			static std::optional<std::string> cached;
			static std::exception_ptr failure;

			const std::lock_guard lock(mutex);
			if (failure)
			{
				std::rethrow_exception(failure);
			}
			if (!cached)
			{
				try
				{
					cached = fetch(std::string{ release_api },
						std::string(localization::get(localization::entry::dxvk_status_checking_releases)),
						4 * 1024 * 1024, progress);
				}
				catch (...)
				{
					if (!progress.cancelled())
					{
						failure = std::current_exception();
					}
					throw;
				}
			}
			return *cached;
		}

		// Newest stable release whose tag is v<major>.*, e.g. v3.2 for "3.x" or v1.10.3 for "1.x".
		release get_release(const char major, const overlay::progress& progress)
		{
			const auto& body = get_release_list(progress);
			rapidjson::Document json;
			if (json.Parse(body.data(), body.size()).HasParseError() || !json.IsArray())
			{
				throw std::runtime_error(localization::c_str(localization::entry::dxvk_err_invalid_metadata));
			}

			const std::string prefix{ 'v', major, '.' };
			for (const auto& entry : json.GetArray())
			{
				if (!entry.IsObject() || !entry.HasMember("tag_name") || !entry["tag_name"].IsString()
					|| !entry.HasMember("assets") || !entry["assets"].IsArray()
					|| get_bool(entry, "draft") || get_bool(entry, "prerelease"))
				{
					continue;
				}

				const std::string tag(entry["tag_name"].GetString(), entry["tag_name"].GetStringLength());
				if (!tag.starts_with(prefix) || !is_valid_tag(tag))
				{
					continue;
				}

				const auto basename = "dxvk-" + tag.substr(1);
				const auto name = basename + ".tar.gz";
				const auto url = std::format("https://github.com/doitsujin/dxvk/releases/download/{}/{}", tag, name);
				for (const auto& asset : entry["assets"].GetArray())
				{
					if (asset.IsObject() && asset.HasMember("name") && asset["name"].IsString()
						&& std::string_view(asset["name"].GetString(), asset["name"].GetStringLength()) == name
						&& asset.HasMember("browser_download_url") && asset["browser_download_url"].IsString()
						&& std::string_view(asset["browser_download_url"].GetString(),
							asset["browser_download_url"].GetStringLength()) == url)
					{
						return { tag, basename, url };
					}
				}

				throw std::runtime_error(localization::format(localization::entry::dxvk_err_no_matching_archive, tag));
			}

			throw std::runtime_error(localization::format(localization::entry::dxvk_err_no_release_found, major));
		}

		std::string unzip_gzip(std::string_view gzip, const overlay::progress& progress)
		{
			z_stream stream{};
			if (inflateInit2(&stream, MAX_WBITS + 16) != Z_OK)
			{
				throw std::runtime_error(localization::c_str(localization::entry::dxvk_err_init_decompress));
			}
			const auto end = utils::finally([&] { inflateEnd(&stream); });
			stream.next_in = reinterpret_cast<const Bytef*>(gzip.data());
			stream.avail_in = static_cast<uInt>(gzip.size());
			std::array<char, 32 * 1024> buffer;
			std::string tar;
			for (;;)
			{
				stream.next_out = reinterpret_cast<Bytef*>(buffer.data());
				stream.avail_out = static_cast<uInt>(buffer.size());
				const auto result = inflate(&stream, Z_NO_FLUSH);
				const auto count = buffer.size() - stream.avail_out;
				if ((result != Z_OK && result != Z_STREAM_END) || count > max_archive - tar.size())
				{
					throw std::runtime_error(localization::c_str(localization::entry::dxvk_err_invalid_gzip));
				}
				tar.append(buffer.data(), count);
				if (result == Z_STREAM_END && stream.avail_in == 0)
				{
					return tar;
				}
				if (result == Z_STREAM_END || progress.cancelled())
				{
					throw std::runtime_error(localization::c_str(localization::entry::dxvk_err_decompress_unfinished));
				}
			}
		}

		std::string_view tar_field(std::string_view field)
		{
			return field.substr(0, field.find('\0'));
		}

		uint64_t tar_number(std::string_view field)
		{
			field = tar_field(field);
			const auto start = field.find_first_not_of(' ');
			const auto end = field.find_last_not_of(' ');
			if (start == std::string_view::npos)
			{
				throw std::runtime_error(localization::c_str(localization::entry::dxvk_err_invalid_tar_number));
			}
			field = field.substr(start, end - start + 1);
			uint64_t number{};
			const auto last = field.data() + field.size();
			const auto parsed = std::from_chars(field.data(), last, number, 8);
			if (parsed.ec != std::errc{} || parsed.ptr != last)
			{
				throw std::runtime_error(localization::c_str(localization::entry::dxvk_err_invalid_tar_number));
			}
			return number;
		}

		bool safe_tar_path(std::string_view name)
		{
			if (name.empty() || name.front() == '/' || name.find_first_of("\\:") != std::string_view::npos)
			{
				return false;
			}
			while (!name.empty())
			{
				const auto slash = name.find('/');
				if (name.substr(0, slash) == "..")
				{
					return false;
				}
				if (slash == std::string_view::npos)
				{
					break;
				}
				name.remove_prefix(slash + 1);
			}
			return true;
		}

		bool x86_dll(const std::string_view dll)
		{
			IMAGE_DOS_HEADER dos{};
			IMAGE_FILE_HEADER file{};
			DWORD signature{};
			WORD magic{};
			if (dll.size() < sizeof(dos))
			{
				return false;
			}
			std::memcpy(&dos, dll.data(), sizeof(dos));
			if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < static_cast<LONG>(sizeof(dos))
				|| static_cast<size_t>(dos.e_lfanew) > dll.size() - sizeof(signature) - sizeof(file) - sizeof(magic))
			{
				return false;
			}
			const auto* nt = dll.data() + dos.e_lfanew;
			std::memcpy(&signature, nt, sizeof(signature));
			std::memcpy(&file, nt + sizeof(signature), sizeof(file));
			std::memcpy(&magic, nt + sizeof(signature) + sizeof(file), sizeof(magic));
			return signature == IMAGE_NT_SIGNATURE && file.Machine == IMAGE_FILE_MACHINE_I386
				&& (file.Characteristics & IMAGE_FILE_DLL) && file.SizeOfOptionalHeader >= sizeof(magic)
				&& magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC;
		}

		std::string extract_dll(std::string_view tar, const std::string& basename)
		{
			const auto wanted = basename + "/x32/d3d9.dll";
			std::string_view dll, long_name;
			bool skip_next = false;
			while (tar.size() >= tar_block)
			{
				const auto header = tar.substr(0, tar_block);
				tar.remove_prefix(tar_block);
				if (header.find_first_not_of('\0') == std::string_view::npos)
				{
					if (tar.size() >= tar_block && tar.find_first_not_of('\0') == std::string_view::npos
						&& long_name.empty() && !skip_next && x86_dll(dll))
					{
						return std::string(dll);
					}
					break;
				}

				unsigned checksum = 0;
				for (size_t i = 0; i < tar_block; ++i)
				{
					checksum += i >= 148 && i < 156 ? 32u : static_cast<unsigned char>(header[i]);
				}
				const auto size = tar_number(header.substr(124, 12));
				if (header.substr(257, 5) != "ustar" || checksum != tar_number(header.substr(148, 8))
					|| size > tar.size())
				{
					break;
				}
				const auto data = tar.substr(0, static_cast<size_t>(size));
				const auto padded = (data.size() + tar_block - 1) / tar_block * tar_block;
				if (padded > tar.size())
				{
					break;
				}
				tar.remove_prefix(padded);

				const auto type = header[156];
				if (type == 'L')
				{
					long_name = tar_field(data);
					if (!safe_tar_path(long_name))
					{
						break;
					}
					continue;
				}
				if (type == 'g' || type == 'S') // Global PAX metadata and sparse files are unsupported.
				{
					break;
				}
				if (type == 'x' || type == 'K')
				{
					skip_next = true;
					continue;
				}

				const auto prefix = header[262] == '\0' ? tar_field(header.substr(345, 155)) : std::string_view{};
				const auto name = tar_field(header.substr(0, 100));
				const auto path = !long_name.empty() ? std::string(long_name)
					: prefix.empty() ? std::string(name) : std::format("{}/{}", prefix, name);
				if (!safe_tar_path(path))
				{
					break;
				}
				if (!skip_next && path == wanted && (type == '\0' || type == '0'))
				{
					if (!dll.empty() || data.empty() || data.size() > max_dll)
					{
						break;
					}
					dll = data;
				}
				long_name = {};
				skip_next = false;
			}
			throw std::runtime_error(localization::c_str(localization::entry::dxvk_err_no_valid_dll));
		}

		std::string hex(const unsigned char* bytes, const size_t size)
		{
			constexpr std::string_view digits = "0123456789abcdef";
			std::string result;
			result.reserve(size * 2);
			for (size_t i = 0; i < size; ++i)
			{
				result.push_back(digits[bytes[i] >> 4]);
				result.push_back(digits[bytes[i] & 15]);
			}
			return result;
		}

		std::string sha256(const std::string_view bytes)
		{
			std::array<unsigned char, 32> hash{};
			DWORD size = static_cast<DWORD>(hash.size());
			if (!CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, nullptr,
				reinterpret_cast<const BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()), hash.data(), &size)
				|| size != hash.size())
			{
				throw file_error(localization::entry::dxvk_err_hash_dll);
			}
			return hex(hash.data(), hash.size());
		}

		std::string file_id(const BY_HANDLE_FILE_INFORMATION& info)
		{
			return std::format("{:08x}{:08x}{:08x}", info.dwVolumeSerialNumber,
				info.nFileIndexHigh, info.nFileIndexLow);
		}

		BY_HANDLE_FILE_INFORMATION file_info(const file_handle& file)
		{
			BY_HANDLE_FILE_INFORMATION info{};
			if (!GetFileInformationByHandle(file.get(), &info))
			{
				throw file_error(localization::entry::dxvk_err_identify_dll);
			}
			return info;
		}

		file_handle open_dll(const std::filesystem::path& path)
		{
			const auto file = CreateFileW(path.c_str(), GENERIC_READ | DELETE, FILE_SHARE_READ,
				nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
			if (file == INVALID_HANDLE_VALUE)
			{
				const auto error = GetLastError();
				if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
				{
					return {};
				}
				throw file_error(localization::entry::dxvk_err_open_dll);
			}
			return file_handle(file);
		}

		void erase_dll(file_handle& file)
		{
			FILE_DISPOSITION_INFO disposition{ TRUE };
			if (!SetFileInformationByHandle(file.get(), FileDispositionInfo, &disposition, sizeof(disposition)))
			{
				throw file_error(localization::entry::dxvk_err_remove_dll);
			}
			file.reset();
		}

		// Hold this handle from verification through removal so the file cannot be swapped out.
		installed_dll* find_owner(game_state& state, const std::string& folder,
			const file_handle& file)
		{
			if (!file)
			{
				return nullptr;
			}
			const auto info = file_info(file);
			if (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)
				|| info.nFileSizeHigh || info.nFileSizeLow == 0 || info.nFileSizeLow > max_dll)
			{
				return nullptr;
			}
			const auto id = file_id(info);
			const auto candidate = std::ranges::find_if(state.files, [&](const installed_dll& item)
			{
				return (folder.empty() || item.folder == folder) && item.file_id == id;
			});
			if (candidate == state.files.end())
			{
				return nullptr;
			}

			std::string bytes(info.nFileSizeLow, '\0');
			DWORD read{};
			if (!ReadFile(file.get(), bytes.data(), info.nFileSizeLow, &read, nullptr) || read != info.nFileSizeLow)
			{
				throw file_error(localization::entry::dxvk_err_read_dll);
			}
			return sha256(bytes) == candidate->hash ? &*candidate : nullptr;
		}

		std::filesystem::path unique_path(const std::filesystem::path& directory, const std::string_view prefix)
		{
			GUID guid{};
			if (FAILED(CoCreateGuid(&guid)))
			{
				throw std::runtime_error(localization::c_str(localization::entry::dxvk_err_name_temp));
			}
			return directory / std::format("{}-{}.tmp", prefix,
				hex(reinterpret_cast<const unsigned char*>(&guid), sizeof(guid)));
		}

		file_handle create_stage(const std::filesystem::path& directory)
		{
			const auto path = unique_path(directory, ".launcher-dxvk");
			const auto file = CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, 0,
				nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE)
			{
				throw file_error(localization::entry::dxvk_err_create_temp);
			}
			return file_handle(file);
		}

		void discard_stage(const file_handle& file)
		{
			FILE_DISPOSITION_INFO disposition{ TRUE };
			if (!SetFileInformationByHandle(file.get(), FileDispositionInfo, &disposition, sizeof(disposition)))
			{
				printf("dxvk: could not discard temporary file (error %lu)\n", GetLastError());
			}
		}

		void write_stage(const file_handle& file, const std::string_view bytes)
		{
			DWORD written{};
			if (!WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)
				|| written != bytes.size() || !FlushFileBuffers(file.get()))
			{
				throw file_error(localization::entry::dxvk_err_write_temp);
			}
		}

		// Renames the open file. The handle keeps pointing at it, so the file can't be swapped out.
		bool rename_file(const file_handle& file, const std::filesystem::path& target, const bool replace)
		{
			const auto& name = target.native();
			const auto length = name.size() * sizeof(wchar_t);
			const auto size = sizeof(FILE_RENAME_INFO) + length;
			const auto buffer = std::make_unique<std::byte[]>(size);
			auto* info = new (buffer.get()) FILE_RENAME_INFO{};
			info->ReplaceIfExists = replace;
			info->FileNameLength = static_cast<DWORD>(length);
			std::memcpy(info->FileName, name.data(), length);
			return SetFileInformationByHandle(file.get(), FileRenameInfo, info, static_cast<DWORD>(size));
		}

		void publish_stage(const file_handle& file, const std::filesystem::path& target, const bool replace)
		{
			if (!rename_file(file, target, replace))
			{
				throw file_error(replace ? localization::entry::dxvk_err_save_records
					: localization::entry::dxvk_err_put_dll);
			}
		}

		game_state read_state(const std::filesystem::path& path)
		{
			std::ifstream stream(path, std::ios::binary);
			if (!stream)
			{
				std::error_code ec;
				if (!std::filesystem::exists(path, ec) && !ec)
				{
					return {};
				}
				// locked or no access: the records are fine, just not readable right now
				throw std::runtime_error(localization::c_str(localization::entry::dxvk_err_read_records));
			}
			const std::string bytes{ std::istreambuf_iterator<char>(stream), {} };
			stream.close();
			game_state state;
			JS::ParseContext context(bytes);
			if (context.parseTo(state) != JS::Error::NoError)
			{
				// Set the file aside. An unknown d3d9.dll is then kept rather than deleted.
				auto corrupt = path;
				corrupt += ".corrupt";
				if (!MoveFileExW(path.c_str(), corrupt.c_str(), MOVEFILE_REPLACE_EXISTING))
				{
					throw file_error(localization::entry::dxvk_err_set_aside_records);
				}
				printf("dxvk: ownership records were unreadable, moved them to %s\n",
					utils::io::path_to_utf8(corrupt).c_str());
				return {};
			}
			return state;
		}

		void save_state(const std::filesystem::path& path, const game_state& state)
		{
			std::filesystem::create_directories(path.parent_path());
			const auto stage = create_stage(path.parent_path());
			bool saved = false;
			const auto discard = utils::finally([&]
			{
				if (!saved)
				{
					discard_stage(stage);
				}
			});
			write_stage(stage, JS::serializeStruct(state));
			publish_stage(stage, path, true);
			saved = true;
		}

		std::string canonical_folder(const std::string& folder)
		{
			const auto path = utils::io::path_from_utf8(folder);
			std::error_code error;
			if (!path.is_absolute() || !std::filesystem::is_directory(path, error))
			{
				return {};
			}
			const auto canonical = std::filesystem::canonical(path, error);
			return error ? std::string{} : utils::io::path_to_utf8(canonical);
		}

		// Game folders where some profile has DXVK selected for this game. Profiles can share a
		// folder or use different ones; a DLL another profile relies on stays in place.
		// Empty when a profile can't be read, since its folders are then unknown.
		std::optional<std::unordered_set<std::string>> folders_in_use(const std::string& game_id)
		{
			try
			{
				std::unordered_set<std::string> folders;
				for (const auto& settings : profiles::read_all_settings())
				{
					const auto game = std::ranges::find(settings.games, game_id, &config::game_settings::id);
					if (game != settings.games.end() && branch_major(game->dxvk_branch) != '\0')
					{
						folders.insert(canonical_folder(game->install_path));
					}
				}
				return folders;
			}
			catch (const std::exception& e)
			{
				printf("dxvk: could not read the other profiles (%s), keeping their DLLs\n", e.what());
				return std::nullopt;
			}
		}

		struct set_aside_dlls
		{
			// ownership records of set-aside DLLs that are still there, they stay recorded
			std::unordered_set<std::string> kept;
			bool changed = false;
		};

		// A replacement interrupted by a crash, or an old DLL the game still had loaded, leaves the
		// previous d3d9.dll set aside. It goes back when the folder has none, and is removed once a
		// d3d9.dll is in place. Only DLLs this launcher installed are touched; when in doubt, it stays.
		set_aside_dlls recover_previous_dll(game_state& state, const std::filesystem::path& directory)
		{
			set_aside_dlls result;
			const auto keep_unidentified = [&]
			{
				// A sharing violation can prevent opening the file before we know its identity.
				const auto folder = utils::io::path_to_utf8(directory);
				for (const auto& item : state.files)
				{
					if (item.folder == folder)
					{
						result.kept.insert(item.file_id);
					}
				}
			};
			std::vector<std::filesystem::path> leftovers;
			std::error_code ec;
			const std::filesystem::directory_iterator end;
			for (std::filesystem::directory_iterator it(directory, ec); !ec && it != end; it.increment(ec))
			{
				const auto& entry = *it;
				const auto name = entry.path().filename().native();
				if (name.starts_with(L".launcher-dxvk-previous") && name.ends_with(L".tmp"))
				{
					leftovers.push_back(entry.path());
				}
			}
			if (ec)
			{
				keep_unidentified();
			}

			for (const auto& path : leftovers)
			{
				std::string id;
				try
				{
					auto file = open_dll(path);
					const auto* owner = find_owner(state, {}, file);
					if (!owner)
					{
						continue;
					}
					id = owner->file_id;

					const auto target_exists = std::filesystem::exists(directory / dll_name, ec);
					if (ec)
					{
						result.kept.insert(id);
						continue;
					}
					if (!target_exists)
					{
						if (!rename_file(file, directory / dll_name, false))
						{
							result.kept.insert(id);
							continue;
						}
						printf("dxvk: put back the previous d3d9.dll in %s\n", utils::io::path_to_utf8(directory).c_str());
						continue;
					}

					erase_dll(file);
					std::erase_if(state.files, [&](const installed_dll& item) { return item.file_id == id; });
					result.changed = true;
				}
				catch (const std::exception& e)
				{
					if (id.empty())
					{
						keep_unidentified();
					}
					else
					{
						result.kept.insert(id);
					}
					printf("dxvk: could not clean up %s: %s\n", utils::io::path_to_utf8(path).c_str(), e.what());
				}
			}
			return result;
		}

		// Removes owned DLLs outside the folder this profile uses, and from that folder too when
		// the profile has no DXVK. The profile's own folder always follows its own choice.
		void clean_previous_folders(game_state& state, const std::string& game_id, const std::string& current_folder,
			const bool keep_current, const std::unordered_set<std::string>& set_aside)
		{
			std::unordered_set<std::string> folders;
			for (const auto& item : state.files)
			{
				if (item.folder != current_folder || !keep_current)
				{
					folders.insert(item.folder);
				}
			}
			if (folders.empty())
			{
				return;
			}

			// without the full list of profiles, only this profile's own folder is cleaned
			const auto in_use = folders_in_use(game_id);
			std::erase_if(folders, [&](const std::string& folder)
			{
				return folder != current_folder && (!in_use || in_use->contains(folder));
			});

			for (const auto& folder : folders)
			{
				const auto path = utils::io::path_from_utf8(folder);
				std::error_code error;
				if (!path.is_absolute() || !std::filesystem::is_directory(path, error))
				{
					// Keep the record in case a drive is disconnected or the folder is temporarily gone.
					continue;
				}
				const auto previous = folder == current_folder ? set_aside_dlls{} : recover_previous_dll(state, path);
				auto file = open_dll(path / dll_name);
				if (find_owner(state, folder, file))
				{
					erase_dll(file);
					printf("dxvk: removed launcher-installed d3d9.dll from %s\n", folder.c_str());
				}
				std::erase_if(state.files, [&](const installed_dll& item)
				{
					return item.folder == folder && !set_aside.contains(item.file_id)
						&& !previous.kept.contains(item.file_id);
				});
			}
		}

		std::filesystem::path get_state_path(const std::string& game_id)
		{
			return utils::plutonium::get_launcher_data_path() / std::format("launcher-dxvk-{}.json", game_id);
		}

		bool has_branch(const std::string& version, const char major)
		{
			return version.starts_with(std::string{ 'v', major, '.' });
		}

		void sync_game(const config::game_settings& settings, const bool online, const bool check_updates,
			const overlay::progress& progress)
		{
			const auto major = branch_major(settings.dxvk_branch);
			const auto enabled = major != '\0';
			if (!enabled && !settings.dxvk_branch.empty())
			{
				printf("dxvk: unknown branch \"%s\" for %s, treating it as none\n",
					settings.dxvk_branch.c_str(), settings.id.c_str());
			}

			const auto state_path = get_state_path(settings.id);
			auto state = read_state(state_path);
			if (!enabled && state.files.empty())
			{
				return;
			}

			std::filesystem::path directory;
			const auto configured = utils::io::path_from_utf8(settings.install_path);
			std::error_code error;
			if (configured.is_absolute() && std::filesystem::is_directory(configured, error))
			{
				directory = std::filesystem::canonical(configured);
			}
			else if (enabled)
			{
				throw std::runtime_error(localization::c_str(localization::entry::dxvk_err_invalid_game_folder));
			}

			const auto folder = utils::io::path_to_utf8(directory);
			const auto set_aside = directory.empty() ? set_aside_dlls{} : recover_previous_dll(state, directory);
			auto existing = directory.empty() ? file_handle{} : open_dll(directory / dll_name);
			const auto matched = find_owner(state, {}, existing);
			const auto relocated = matched && matched->folder != folder;
			if (relocated)
			{
				matched->folder = folder;
			}
			const auto old_id = matched ? matched->file_id : std::string{};
			const auto old_version = matched ? matched->version : std::string{};
			if (!enabled)
			{
				existing.reset();
			}

			const auto before = state.files.size();
			clean_previous_folders(state, settings.id, folder, enabled, set_aside.kept);
			if (set_aside.changed || relocated || state.files.size() != before)
			{
				save_state(state_path, state);
			}
			if (!enabled || progress.cancelled())
			{
				return;
			}

			if (existing && old_id.empty())
			{
				throw std::runtime_error(localization::c_str(localization::entry::dxvk_err_kept_unmanaged));
			}

			const auto has_selected = has_branch(old_version, major);
			if (has_selected && (!check_updates || !online))
			{
				return;
			}
			if (!online)
			{
				throw std::runtime_error(old_version.empty()
					? localization::format(localization::entry::dxvk_err_offline_install, settings.dxvk_branch)
					: localization::format(localization::entry::dxvk_err_offline_update,
						settings.dxvk_branch, old_version));
			}

			release version;
			try
			{
				version = get_release(major, progress);
			}
			catch (const std::exception& e)
			{
				if (!has_selected || progress.cancelled())
				{
					throw;
				}
				printf("dxvk: could not check for updates, keeping %s (%s)\n", old_version.c_str(), e.what());
				return;
			}
			if (old_version == version.tag)
			{
				printf("dxvk: %s is already installed for %s\n", version.tag.c_str(), settings.id.c_str());
				return;
			}
			const auto gzip = fetch(version.url,
				localization::format(localization::entry::dxvk_status_downloading, version.tag),
				max_download, progress);
			if (!progress(localization::c_str(localization::entry::dxvk_status_extracting), -1.0f))
			{
				return;
			}
			const auto dll = extract_dll(unzip_gzip(gzip, progress), version.basename);
			if (progress.cancelled())
			{
				return;
			}

			const auto stage = create_stage(directory);
			bool installed = false;
			const auto discard = utils::finally([&]
			{
				if (!installed)
				{
					discard_stage(stage);
				}
			});
			write_stage(stage, dll);

			// Persist both identities before changing the game folder. A retry can recognize either DLL.
			std::erase_if(state.files, [&](const installed_dll& item)
			{
				return item.folder == folder && item.file_id != old_id && !set_aside.kept.contains(item.file_id);
			});
			state.files.push_back({ folder, version.tag, sha256(dll), file_id(file_info(stage)) });
			save_state(state_path, state);
			if (progress.cancelled())
			{
				return;
			}

			// The working DLL moves aside and is only deleted once the new one is in place.
			const auto target = directory / dll_name;
			if (existing && !rename_file(existing, unique_path(directory, ".launcher-dxvk-previous"), false))
			{
				throw file_error(localization::entry::dxvk_err_replace_dll);
			}
			try
			{
				publish_stage(stage, target, false);
			}
			catch (...)
			{
				if (existing && !rename_file(existing, target, false))
				{
					printf("dxvk: could not put the previous d3d9.dll back (error %lu)\n", GetLastError());
				}
				throw;
			}
			installed = true;
			// a game that's running keeps the old DLL loaded; its record stays so a later sync removes it
			auto old_removed = !existing;
			if (existing)
			{
				try
				{
					erase_dll(existing);
					old_removed = true;
				}
				catch (const std::exception& e)
				{
					printf("dxvk: %s\n", e.what());
				}
			}
			printf("dxvk: installed %s to %s\n", version.tag.c_str(), folder.c_str());

			// Some filesystems give a file a new identity on rename.
			const auto published_id = file_id(file_info(stage));
			auto& record = state.files.back();
			if (record.file_id != published_id || !old_id.empty())
			{
				record.file_id = published_id;
				const auto previous_end = state.files.end() - 1;
				const auto previous = std::remove_if(state.files.begin(), previous_end, [&](const installed_dll& item)
				{
					const auto still_set_aside = (item.file_id == old_id && !old_removed)
						|| set_aside.kept.contains(item.file_id);
					return item.folder == folder && !still_set_aside;
				});
				state.files.erase(previous, previous_end);
				save_state(state_path, state);
			}
		}
	}

	std::string sync(const config::game_settings& settings, const bool online,
		const overlay::progress& progress, const bool check_updates)
	{
		if (utils::steam::under_wine() || progress.cancelled())
		{
			return {};
		}

		try
		{
			const file_handle mutex(CreateMutexW(nullptr, FALSE, L"Local\\CompetitivePluto.DXVK"));
			if (!mutex)
			{
				throw file_error(localization::entry::dxvk_err_coordinate);
			}

			// another launcher (GUI or a Steam shortcut) may be updating DXVK right now
			const auto deadline = std::chrono::steady_clock::now() + 2min;
			auto status = WaitForSingleObject(mutex.get(), 0);
			while (status == WAIT_TIMEOUT && std::chrono::steady_clock::now() < deadline)
			{
				if (!progress(localization::c_str(localization::entry::dxvk_status_waiting_other), -1.0f))
				{
					return {};
				}
				status = WaitForSingleObject(mutex.get(), 250);
			}
			if (status != WAIT_OBJECT_0 && status != WAIT_ABANDONED)
			{
				throw std::runtime_error(localization::c_str(localization::entry::dxvk_err_still_running));
			}
			const auto unlock = utils::finally([&] { ReleaseMutex(mutex.get()); });
			sync_game(settings, online, check_updates, progress);
		}
		catch (const std::exception& e)
		{
			printf("dxvk: %s\n", e.what());
			if (!progress.cancelled())
			{
				return localization::format(localization::entry::dxvk_err_prefix, e.what());
			}
		}
		return {};
	}

	namespace
	{
		struct synced_settings
		{
			std::string install_path, branch;

			bool operator==(const synced_settings&) const = default;
		};

		// UI thread only.
		std::unordered_map<std::string, synced_settings> last_settings;
		std::vector<std::string> queued;
		bool queued_visible = false;

		synced_settings snapshot(const config::game_settings& settings)
		{
			return { settings.install_path, settings.dxvk_branch };
		}

		bool needs_sync(const config::game_settings& settings)
		{
			if (utils::steam::under_wine())
			{
				return false;
			}

			std::error_code ec;
			return !settings.dxvk_branch.empty() || std::filesystem::exists(get_state_path(settings.id), ec);
		}

		config::game_settings get_settings(const std::string& game_id)
		{
			const auto it = std::ranges::find(config::info.games, game_id, &config::game_settings::id);
			return it != config::info.games.end() ? *it : config::game_settings{ .id = game_id };
		}

		void enqueue(const std::string& game_id, const bool visible)
		{
			if (std::ranges::find(queued, game_id) == queued.end())
			{
				queued.push_back(game_id);
			}

			queued_visible = queued_visible || visible;
		}
	}

	void queue_startup()
	{
		for (const auto* game : launcher::get()->get_supported_games())
		{
			const auto settings = get_settings(game->id);
			last_settings[settings.id] = snapshot(settings);
			if (needs_sync(settings))
			{
				enqueue(settings.id, false);
			}
		}
	}

	void on_settings_saved()
	{
		for (const auto* game : launcher::get()->get_supported_games())
		{
			const auto settings = get_settings(game->id);
			auto& last = last_settings[settings.id];
			const auto current = snapshot(settings);
			if (last == current)
			{
				continue;
			}

			last = current;
			if (needs_sync(settings))
			{
				enqueue(settings.id, true);
			}
		}
	}

	void run_queued()
	{
		if (queued.empty() || overlay::busy(overlay::task_slot::foreground)
			|| overlay::busy(overlay::task_slot::background))
		{
			return;
		}

#ifdef CPL_MANIFEST_TOOLS
		if (tools::game_running()) return;
#endif
		// copies, the UI can keep editing the config while this runs
		std::vector<config::game_settings> games;
		for (const auto& id : queued)
		{
			games.push_back(get_settings(id));
		}

		const auto visible = queued_visible;
#ifdef CPL_MANIFEST_TOOLS
		// During an outage keep the installed DLL. Explicit settings changes can still retry.
		const auto online = launcher::get()->online_ && (visible || !updater::pluto::failed());
#else
		const auto online = launcher::get()->online_;
#endif
		const auto started = overlay::run_task(
			localization::c_str(visible ? localization::entry::dxvk_task_title : localization::entry::dxvk_task_updating),
			[games, online, visible](const overlay::progress& progress)
		{
			for (const auto& settings : games)
			{
				const auto warning = sync(settings, online, progress);
#ifdef CPL_MANIFEST_TOOLS
				if (!visible && !online) continue;
#endif
				if (!warning.empty() && (!progress(warning, -1.0f) || !progress.wait(5.0f)))
				{
					return;
				}
			}
		}, { .slot = visible ? overlay::task_slot::foreground : overlay::task_slot::background });

		if (started)
		{
			queued.clear();
			queued_visible = false;
		}
	}
}
