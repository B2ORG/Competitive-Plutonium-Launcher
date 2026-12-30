#include <std_include.hpp>

#ifdef CPL_MANIFEST_TOOLS
#include "tool_manifest.hpp"
#include "finally.hpp"
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

namespace utils::tool_manifest
{
	bool safe_name(const std::string& name)
	{
		// No separators, drive or stream syntax, short-name aliases or Win32 normalization.
		if (name.empty() || name.size() > 200 || name.front() == '.' || name.front() == ' '
			|| name.back() == '.' || name.back() == ' ' || name.contains("..")
			|| name.find_first_of("/\\:*?\"<>|~") != std::string::npos
			|| std::ranges::any_of(name, [](unsigned char c) { return c < 32 || c == 127; }))
		{
			return false;
		}
		auto base = utils::string::to_lower(name.substr(0, name.find('.')));
		utils::string::trim(base);
		if (base == "con" || base == "prn" || base == "aux" || base == "nul" || base == "conin$" || base == "conout$")
			return false;
		if (base.starts_with("com") || base.starts_with("lpt"))
		{
			const auto suffix = base.substr(3);
			if ((suffix.size() == 1 && suffix[0] >= '0' && suffix[0] <= '9')
				|| suffix == "\xc2\xb9" || suffix == "\xc2\xb2" || suffix == "\xc2\xb3") return false;
		}
		return true;
	}

	bool safe_package_path(const std::filesystem::path& relative)
	{
		if (relative.empty() || relative.has_root_path()) return false;
		for (const auto& directory : relative.parent_path())
		{
			if (!safe_name(io::path_to_utf8(directory))) return false;
		}
		// Mod data can include dotfiles such as .example.loadout. Keep the
		// stricter rules for directories and all manifest-supplied names.
		const auto leaf = io::path_to_utf8(relative.filename());
		return safe_name(leaf.starts_with('.') ? leaf.substr(1) : leaf);
	}

	// Only inside the selected mod/map folder. Mods may use their own data
	// formats, but must not supply native programs, shell scripts or shortcuts.
	bool package_asset(const std::filesystem::path& filename)
	{
		static const std::unordered_set<std::string> blocked{
			".exe", ".dll", ".com", ".scr", ".cpl", ".sys", ".drv", ".ocx", ".asi", ".pif", ".efi",
			".msi", ".msp", ".mst", ".appx", ".msix", ".appxbundle", ".msixbundle", ".appinstaller",
			".bat", ".cmd", ".ps1", ".psm1", ".psd1", ".ps1xml", ".psc1", ".ps2", ".sh", ".py", ".pyw",
			".vbs", ".vbe", ".vb", ".js", ".jse", ".ws", ".wsf", ".wsh", ".wsc", ".hta", ".jar",
			".lnk", ".url", ".website", ".scf", ".library-ms", ".search-ms", ".searchconnector-ms",
			".inf", ".reg", ".msc", ".chm", ".hlp", ".sct", ".gadget", ".application", ".settingcontent-ms",
			".diagcab", ".xll", ".ins", ".isp", ".shb", ".shs", ".msh", ".mshxml", ".vsmacros", ".xbap"
		};
		const auto name = string::to_lower(io::path_to_utf8(filename));
		const auto dot = name.rfind('.');
		return (dot == name.npos || !blocked.contains(name.substr(dot))) && name != "desktop.ini" && name != "autorun.inf";
	}

	std::string validation_message::text() const
	{
		return field.empty() ? std::string(localization::get(key)) : localization::format(key, field);
	}

	namespace
	{
		struct validation_error : std::runtime_error
		{
			validation_message reason;

			explicit validation_error(const localization::entry key, const char* field = "")
				: std::runtime_error(validation_message{ key, field }.text()), reason{ key, field } {}
		};

		using value = rapidjson::Value;

		const value& field(const value& object, const char* key)
		{
			if (!object.IsObject() || !object.HasMember(key))
			{
				throw validation_error(localization::entry::patches_err_missing_field, key);
			}
			return object[key];
		}

		auto array(const value& object, const char* key)
		{
			const auto& items = field(object, key);
			if (!items.IsArray())
			{
				throw validation_error(localization::entry::patches_err_array, key);
			}
			return items.GetArray();
		}

		std::string string(const value& item)
		{
			if (!item.IsString() || item.GetStringLength() != std::strlen(item.GetString()))
			{
				throw validation_error(localization::entry::patches_err_string);
			}
			return item.GetString();
		}

		std::string optional(const value& object, const char* key)
		{
			return object.IsObject() && object.HasMember(key) && !object[key].IsNull() ? string(object[key]) : "";
		}

		std::optional<std::chrono::sys_seconds> release_time(const std::string& timestamp)
		{
			// B2 supplies an ISO 8601 timestamp with an explicit UTC offset.
			if (timestamp.size() < 20 || timestamp.size() > 35) return {};
			std::istringstream input(timestamp);
			std::chrono::year_month_day date;
			input >> std::chrono::parse("%F", date);
			if (input.fail() || !date.ok()) return {};
			// Parsing straight into sys_time can silently normalize an invalid calendar date.
			input.seekg(0);
			std::chrono::sys_time<std::chrono::microseconds> time;
			input >> std::chrono::parse(timestamp.ends_with('Z') ? "%FT%TZ" : "%FT%T%Ez", time);
			if (input.fail() || input.peek() != EOF) return {};
			return std::chrono::floor<std::chrono::seconds>(time);
		}

		std::string required(const value& object, const char* key)
		{
			const auto result = string(field(object, key));
			if (result.empty())
			{
				throw validation_error(localization::entry::patches_err_empty_field, key);
			}
			return result;
		}

		std::vector<std::string> strings(const value& object, const char* key)
		{
			std::vector<std::string> result;
			for (const auto& item : array(object, key))
			{
				result.push_back(string(item));
			}
			return result;
		}

		bool supports(const value& object, const std::string& game)
		{
			const auto games = strings(object, "games");
			return games.empty() || std::ranges::contains(games, game);
		}

		rapidjson::Document decode(const std::string& response)
		{
			rapidjson::Document doc;
			doc.Parse<rapidjson::kParseValidateEncodingFlag>(response.data(), response.size());
			if (doc.HasParseError() || !doc.IsObject() || response.contains('\0'))
			{
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_response));
			}
			return doc;
		}

		std::string encode(const value& object)
		{
			rapidjson::StringBuffer buffer;
			rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
			object.Accept(writer);
			return { buffer.GetString(), buffer.GetSize() };
		}

		install_kind parse_kind(const value& node)
		{
			const auto type = required(node, "install_type");
			if (type == "gsc") return install_kind::gsc;
			if (type == "map_gsc") return install_kind::map_gsc;
			if (type == "plugin") return install_kind::plugin;
			if (type == "mod") return install_kind::mod;
			if (type == "usermap") return install_kind::usermap;
			throw validation_error(localization::entry::patches_err_location);
		}

		// Network data can supply single names only. The game and install kind select
		// directories here, including when parsing historical versions and removals.
		file parse_file(const value& node, const std::string& game)
		{
			file result;
			result.kind = parse_kind(node);
			const auto name = required(node, "install_name");
			const auto package = optional(node, "package");
			const auto types = strings(node, "types");
			const bool needs_package = result.packaged() || result.kind == install_kind::map_gsc;
			if (!safe_name(name) || (needs_package ? !safe_name(package) : !package.empty()))
			{
				throw validation_error(localization::entry::patches_err_unsafe_path);
			}
			const auto filename = utils::io::path_from_utf8(name);
			const auto ext = utils::string::to_lower(utils::io::path_to_utf8(filename.extension()));
			const auto storage = std::filesystem::path("storage") / game;
			switch (result.kind)
			{
			case install_kind::plugin:
				if (ext != ".dll" || !std::ranges::contains(types, "plugin"))
					throw validation_error(localization::entry::patches_err_location);
				result.path = "plugins" / filename;
				break;
			case install_kind::gsc:
				if (ext != ".gsc" || !std::ranges::contains(types, "gsc"))
					throw validation_error(localization::entry::patches_err_location);
				result.path = gsc_folder(game, script_tree::raw) / filename;
				break;
			case install_kind::map_gsc:
				if (ext != ".gsc" || !std::ranges::contains(types, "gsc"))
					throw validation_error(localization::entry::patches_err_location);
				result.path = gsc_folder(game, script_tree::raw) / io::path_from_utf8(package) / filename;
				break;
			case install_kind::mod:
			case install_kind::usermap:
				if (!package_asset(filename))
					throw validation_error(localization::entry::patches_err_location);
				result.package = storage / (result.kind == install_kind::mod ? "mods" : "usermaps") / io::path_from_utf8(package);
				result.path = result.package / filename;
				break;
			}
			result.path.make_preferred();
			result.url = optional(node, "download_url");
			const auto& hashes = field(node, "checksums");
			result.crc32 = optional(hashes, "crc32");
			result.sha256 = utils::string::to_lower(optional(hashes, "sha256"));
			if ((!result.crc32.empty() && (result.crc32.size() != 10 || !result.crc32.starts_with("0x")
				|| result.crc32.find_first_not_of("0123456789ABCDEF", 2) != std::string::npos))
				|| (!result.sha256.empty() && (result.sha256.size() != 64
				|| result.sha256.find_first_not_of("0123456789abcdef") != std::string::npos)))
			{
				throw validation_error(localization::entry::patches_err_checksum);
			}
			const auto& entry = field(node, "entry");
			if (!entry.IsBool())
			{
				throw validation_error(localization::entry::patches_err_entry);
			}
			result.entry = entry.GetBool();

			return result;
		}

		std::string label(std::string text)
		{
			if (const auto end = text.find_first_of("\r\n"); end != std::string::npos)
			{
				text.resize(end);
			}
			if (text.size() > 256)
			{
				size_t length = 256;
				while ((text[length] & 0xC0) == 0x80)
				{
					--length;
				}
				text.resize(length);
			}
			return text;
		}

		std::string documentation(const value& node)
		{
			auto url = optional(node, "docs_url");
			const bool repository = url.empty();
			if (repository)
			{
				url = optional(node, "page_url");
			}
			// Only pass web URLs to the system browser. Project pages may also be
			// invite links, so only use a known repository root as a README fallback.
			if ((!url.starts_with("https://") && !url.starts_with("http://"))
				|| std::ranges::any_of(url, [](unsigned char ch) { return ch <= 32 || ch == 127 || ch == '\\' || ch == '"'; }))
			{
				return {};
			}
			auto rest = std::string_view(url).substr(url.find("://") + 3);
			const auto host = rest.substr(0, rest.find_first_of("/?#"));
			if (host.empty() || host.contains('@'))
			{
				return {};
			}
			if (!repository)
			{
				return url;
			}
			if ((host != "github.com" && host != "gitlab.com") || rest.size() == host.size() || rest.find_first_of("?#") != rest.npos)
			{
				return {};
			}
			rest.remove_prefix(host.size() + 1);
			if (rest.ends_with('/'))
			{
				rest.remove_suffix(1);
			}
			if (rest.starts_with('/') || rest.ends_with('/') || std::ranges::count(rest, '/') != 1)
			{
				return {};
			}
			return url + "#readme";
		}

		project parse_project(const value& node, const std::string& game, const value* variant = nullptr, const bool historical = false)
		{
			project result;
			result.game_id = game;
			result.id = required(node, "public_id");
			result.name = label(required(node, "name"));
			result.description = optional(node, "description");
			result.docs_url = documentation(node);
			if (node.HasMember("mandatory"))
			{
				if (!node["mandatory"].IsBool())
				{
					throw std::runtime_error(localization::c_str(localization::entry::patches_err_mandatory));
				}
				result.mandatory = node["mandatory"].GetBool();
			}
			if (variant)
			{
				result.variant_id = required(*variant, "public_id");
				result.variant_name = label(required(*variant, "name"));
			}
			result.dependencies = strings(node, "requires");
			result.addon_for = optional(node, "addon_for");
			if (!result.addon_for.empty() && !std::ranges::contains(result.dependencies, result.addon_for))
			{
				result.dependencies.push_back(result.addon_for);
			}
			result.conflicts = strings(node, "conflicts_with");
			const auto& version = field(node, "version");
			const auto released = version.IsObject() && version.HasMember("released_at") && version["released_at"].IsString()
				? optional(version, "released_at") : std::string{};
			result.released_at = release_time(released);
			result.version = label(optional(version, "version"));
			if (result.version.empty())
			{
				result.version = label(optional(version, "title"));
			}
			if (result.version.empty())
			{
				result.version = released.substr(0, 10);
			}
			result.version_id = required(version, "public_id");
			result.json = encode(node);
			std::map<std::string, bool> downloads;
			size_t entries = 0;
			const auto append_files = [&](const value& source)
			{
				for (const auto& item : array(source, "files"))
				{
					if (!supports(item, game))
					{
						continue;
					}
					// Retired releases may include unsupported files, e.g. map overrides.
					// Keep recognizing the supported part without inventing a removal path.
					if (historical && item.HasMember("install_type") && item["install_type"].IsNull()) continue;
					auto f = parse_file(item, game);
					f.release = result.version_id;
					if (const auto it = downloads.find(f.url); it != downloads.end())
					{
						f.archive = it->second;
					}
					else
					{
						result.unavailable = validation_message{ localization::entry::patches_err_missing_download, {} };
					}
					if (f.digest().empty() || !f.url.starts_with("https://"))
					{
						result.unavailable = validation_message{ localization::entry::patches_err_missing_download, {} };
					}
					if (std::ranges::any_of(result.files, [&](const file& other)
					{
						return same_path(f.path, other.path);
					}))
					{
						throw validation_error(localization::entry::patches_err_duplicate_path);
					}
					const bool duplicate_map_entry = f.entry && f.kind == install_kind::map_gsc
						&& std::ranges::any_of(result.files, [&](const file& other)
						{
							return other.entry && other.kind == install_kind::map_gsc
								&& same_path(f.path.filename(), other.path.filename())
								&& f.crc32 == other.crc32 && f.sha256 == other.sha256
								&& f.url == other.url;
						});
					entries += f.entry && !duplicate_map_entry;
					result.files.push_back(f);
				}
			};
			try
			{
				for (const auto& download : array(version, "downloads"))
				{
					const auto& archive = field(download, "archive");
					if (!archive.IsBool() || !downloads.emplace(required(download, "url"), archive.GetBool()).second)
						throw validation_error(localization::entry::patches_err_ambiguous);
				}
				append_files(version);
				if (variant)
				{
					result.shared_count = result.files.size();
					append_files(*variant);
				}
				// Older responses have no explicit way to distinguish alternative files.
				if (result.files.size() == result.shared_count || entries > 1
					|| (!version.HasMember("variants") && result.files.size() > 1 && entries != 1))
				{
					result.unavailable = validation_message{ localization::entry::patches_err_ambiguous, {} };
				}
			}
			catch (const validation_error& error)
			{
				result.files.clear();
				result.shared_count = 0;
				result.unavailable = error.reason;
			}
			return result;
		}

		void check_game(const std::string& game)
		{
			if (game != "t4" && game != "t5" && game != "t6")
			{
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_unsupported_game));
			}
		}

		void append_choices(catalog& result, const value& item, const std::string& game, std::span<const group> groups)
		{
			const auto& version = field(item, "version");
			const auto category = std::ranges::find(groups, optional(item, "group"), &group::id);
			const auto add = [&](const value* variant)
			{
				auto choice = std::make_shared<project>(parse_project(item, game, variant));
				if (!groups.empty())
				{
					// Older catalogs can reference a missing or retired group.
					choice->category = category == groups.end() ? groups.front() : *category;
				}
				result.push_back(std::move(choice));
			};
			if (!version.HasMember("variants") || array(version, "variants").Empty())
			{
				add(nullptr);
				return;
			}
			std::unordered_set<std::string> variants;
			for (const auto& variant : array(version, "variants"))
			{
				if (!variants.insert(required(variant, "public_id")).second)
				{
					throw std::runtime_error(localization::c_str(localization::entry::patches_err_duplicate_variant));
				}
				add(&variant);
			}
		}
	}

	std::filesystem::path gsc_folder(const std::string& game, const script_tree tree)
	{
		check_game(game);
		auto base = std::filesystem::path("storage") / game;
		if (tree == script_tree::raw) base /= "raw";
		return base / "scripts" / (game == "t6" ? "zm" : "sp");
	}

	catalog parse(const std::string& response, const std::string& game, std::vector<group>* groups_out)
	{
		check_game(game);
		const auto doc = decode(response);
		catalog result;
		std::vector<group> groups;
		if (doc.IsObject() && doc.HasMember("groups"))
		{
			for (const auto& entry : array(doc, "groups"))
			{
				const auto id = required(entry, "public_id");
				if (!std::ranges::contains(groups, id, &group::id))
				{
					groups.push_back({ id, label(required(entry, "name")), groups.size() });
				}
			}
		}
		std::unordered_set<std::string> seen;
		for (const auto& item : array(doc, "projects"))
		{
			if (!supports(field(item, "version"), game))
			{
				continue;
			}
			if (!seen.insert(required(item, "public_id")).second)
			{
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_duplicate_project));
			}
			append_choices(result, item, game, groups);
		}
		if (groups_out)
		{
			*groups_out = std::move(groups);
		}
		return result;
	}

	catalog parse_cached_project(const std::string& json, const std::string& game, std::span<const group> groups)
	{
		check_game(game);
		const auto item = decode(json);
		catalog result;
		if (supports(field(item, "version"), game))
		{
			append_choices(result, item, game, groups);
		}
		return result;
	}

	std::string package_request(const std::string& game, const std::span<const observed_file> files)
	{
		check_game(game);
		if (files.empty() || files.size() > 2000)
			throw std::runtime_error(localization::c_str(localization::entry::patches_err_checksum_count));
		rapidjson::Document doc(rapidjson::kObjectType);
		auto& alloc = doc.GetAllocator();
		rapidjson::Value entries(rapidjson::kArrayType);
		for (const auto& [path, digest] : files)
		{
			rapidjson::Value entry(rapidjson::kObjectType);
			entry.AddMember("path", rapidjson::StringRef(path.c_str()), alloc);
			entry.AddMember("checksum", rapidjson::StringRef(digest.c_str()), alloc);
			entries.PushBack(entry, alloc);
		}
		doc.AddMember("game", rapidjson::StringRef(game.c_str()), alloc);
		doc.AddMember("files", entries, alloc);
		return encode(doc);
	}

	std::string update_request(const std::string& game, const std::vector<std::string>& checksums)
	{
		check_game(game);
		if (checksums.empty() || checksums.size() > 500)
		{
			throw std::runtime_error(localization::c_str(localization::entry::patches_err_checksum_count));
		}
		rapidjson::Document doc(rapidjson::kObjectType);
		auto& alloc = doc.GetAllocator();
		rapidjson::Value hashes(rapidjson::kArrayType);
		for (const auto& hash : checksums)
		{
			hashes.PushBack(rapidjson::StringRef(hash.c_str()), alloc);
		}
		doc.AddMember("game", rapidjson::StringRef(game.c_str()), alloc);
		doc.AddMember("checksums", hashes, alloc);
		return encode(doc);
	}

	std::vector<update> parse_updates(const std::string& response, const std::string& game, checksum_results* checksums)
	{
		check_game(game);
		const auto doc = decode(response);
		std::vector<update> result;
		for (const auto& item : array(doc, "installed"))
		{
			const auto& installed = field(item, "project");
			const auto& latest = field(item, "latest");
			const auto status = required(item, "status");
			if (!supports(field(installed, "version"), game) || !supports(field(latest, "version"), game)
				|| (status != "up_to_date" && status != "update_available"))
			{
				continue;
			}
			const auto id = optional(item, "variant");
			const value* choice = nullptr;
			if (!id.empty())
			{
				for (const auto& variant : array(field(installed, "version"), "variants"))
				{
					if (required(variant, "public_id") == id)
					{
						choice = &variant;
						break;
					}
				}
				if (!choice)
				{
					continue;
				}
			}
			update match{ parse_project(installed, game, choice, true), required(latest, "public_id"),
				required(field(latest, "version"), "public_id"), status == "update_available" };
			for (const auto& removed : array(item, "remove"))
			{
				try
				{
					if (supports(removed, game))
					{
						match.remove.push_back(parse_file(removed, game));
					}
				}
				catch (const std::runtime_error& e)
				{
					// Never guess a destination for an unsupported historical file.
					printf("Skipping removal for %s (%s): %s\n", match.installed.id.c_str(), game.c_str(), e.what());
				}
			}
			result.push_back(std::move(match));
		}
		if (checksums)
		{
			// Only explicit answers authorize quarantine. A digest may match multiple installations.
			for (const auto& item : array(doc, "installed"))
			{
				for (const auto& hash : strings(item, "checksums"))
				{
					checksums->emplace(hash, recognition::installed);
				}
			}
			for (const auto& hash : strings(doc, "unknown"))
			{
				if (!checksums->emplace(hash, recognition::unknown).second)
				{
					throw validation_error(localization::entry::patches_err_check_failed);
				}
			}
		}
		return result;
	}

	bool same_path(const std::filesystem::path& a, const std::filesystem::path& b)
	{
		return _wcsicmp(a.c_str(), b.c_str()) == 0;
	}

	bool conflicts(const project& a, const project& b)
	{
		if (a.game_id == b.game_id && a.id == b.id)
		{
			return a.variant_id != b.variant_id;
		}
		if (std::ranges::contains(a.conflicts, b.id) || std::ranges::contains(b.conflicts, a.id))
		{
			return true;
		}
		return std::ranges::any_of(a.files, [&](const file& x)
		{
			return std::ranges::any_of(b.files, [&](const file& y)
			{
				return (x.path.parent_path() == "plugins" && y.path.parent_path() == "plugins")
					|| same_path(x.path, y.path);
			});
		});
	}

	catalog resolve(const catalog& all, const project& requested, const catalog& selected)
	{
		catalog result;
		std::unordered_set<std::string> visiting;
		const auto visit = [&](auto&& self, const std::string& id) -> void
		{
			if (std::ranges::find(result, id, &project::id) != result.end())
			{
				return;
			}
			const auto matches_id = [&](const auto& p)
			{
				return p->game_id == requested.game_id && p->id == id;
			};
			const auto chosen = std::ranges::find_if(selected, matches_id);
			const auto it = std::ranges::find_if(all, [&](const auto& p)
			{
				if (!matches_id(p))
				{
					return false;
				}
				if (id == requested.id)
				{
					return p->variant_id == requested.variant_id;
				}
				return chosen == selected.end() || p->variant_id == (*chosen)->variant_id;
			});
			if (id != requested.id && chosen == selected.end() && std::ranges::count_if(all, matches_id) > 1)
			{
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_variant_required));
			}
			if (it == all.end() || !visiting.insert(id).second)
			{
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_dependency));
			}
			const auto& p = **it;
			if (p.unavailable)
			{
				throw std::runtime_error(p.unavailable->text());
			}
			for (const auto& dependency : p.dependencies)
			{
				self(self, dependency);
			}
			if (std::ranges::any_of(result, [&](const auto& other) { return conflicts(p, *other); }))
			{
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_requirements));
			}
			result.push_back(*it);
		};
		visit(visit, requested.id);
		return result;
	}

	std::filesystem::path destination(const std::filesystem::path& root, const file& item)
	{
		auto path = root;
		for (const auto& part : item.path)
		{
			path /= part;
			const auto attributes = GetFileAttributesW(path.c_str());
			if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
			{
				throw std::runtime_error(localization::c_str(localization::entry::patches_err_link));
			}
		}
		return path;
	}

	static std::string hex_digest(const unsigned char (&digest)[32])
	{
		std::string result;
		for (auto byte : digest)
		{
			result += std::format("{:02x}", byte);
		}
		return result;
	}

	std::string sha256_bytes(const std::span<const uint8_t> bytes)
	{
		unsigned char digest[32];
		if (bytes.size() > ULONG_MAX || BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
			const_cast<PUCHAR>(bytes.data()), static_cast<ULONG>(bytes.size()), digest, sizeof(digest)) < 0)
		{
			return {};
		}
		return hex_digest(digest);
	}

	file_hasher::file_hasher()
	{
		if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash_, nullptr, 0, nullptr, 0, 0) < 0) hash_ = nullptr;
	}

	file_hasher::~file_hasher()
	{
		if (hash_) BCryptDestroyHash(hash_);
	}

	bool file_hasher::append(const std::span<const uint8_t> bytes, std::uint32_t* crc)
	{
		if (!hash_ || bytes.size() > ULONG_MAX) return false;
		const auto count = static_cast<ULONG>(bytes.size());
		if (crc) *crc = ::crc32(*crc, bytes.data(), count);
		return BCryptHashData(hash_, const_cast<PUCHAR>(bytes.data()), count, 0) >= 0;
	}

	std::string file_hasher::finish()
	{
		unsigned char digest[32];
		if (!hash_ || BCryptFinishHash(hash_, digest, sizeof(digest), 0) < 0) return {};
		return hex_digest(digest);
	}

	std::string sha256(const std::filesystem::path& path, std::uint32_t* crc, std::shared_ptr<void>* guard,
		const std::function<bool()>& cancelled)
	{
		const auto open = [&](const DWORD sharing)
		{
			return CreateFileW(path.c_str(), GENERIC_READ, sharing, nullptr, OPEN_EXISTING,
				FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		};
		if (guard) guard->reset();
		const auto locked = guard ? open(FILE_SHARE_READ) : INVALID_HANDLE_VALUE;
		const auto input = locked != INVALID_HANDLE_VALUE ? locked : open(FILE_SHARE_READ | FILE_SHARE_WRITE);
		if (input == INVALID_HANDLE_VALUE) return {};
		const std::shared_ptr<void> handle(input, CloseHandle);
		file_hasher hash;
		std::array<unsigned char, 32768> buffer;
		if (crc) *crc = 0;
		for (;;)
		{
			DWORD count = 0;
			if (cancelled && cancelled()) return {};
			if (!ReadFile(input, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr)) return {};
			if (!count) break;
			if (!hash.append({ buffer.data(), count }, crc)) return {};
		}
		auto result = hash.finish();
		if (locked != INVALID_HANDLE_VALUE && !result.empty()) *guard = handle;
		return result;
	}

	bool matches(const std::filesystem::path& path, const file& item)
	{
		if (item.digest().empty()) return false;
		std::uint32_t crc = 0;
		const auto sha = sha256(path, item.crc32.empty() ? nullptr : &crc);
		return !sha.empty() && (item.sha256.empty() || item.sha256 == sha)
			&& (item.crc32.empty() || item.crc32 == crc32::to_readable_string(crc));
	}
}
#endif
