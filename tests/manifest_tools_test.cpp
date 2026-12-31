#include <std_include.hpp>
#include <components/tools.hpp>
#include <components/manifest_install.hpp>
#include <utils/manifest_archive.hpp>
#include <components/quarantine.hpp>
#include <components/profiles.hpp>
#include <components/updater.hpp>
#include <utils/finally.hpp>
#include <utils/http.hpp>
#include <utils/plutonium.hpp>
#include <utils/sha1.hpp>
#include <wincrypt.h>
#include <future>
#include <archive.h>
#include <archive_entry.h>

namespace fs = std::filesystem;
namespace api = utils::tool_manifest;

namespace
{
	fs::path sandbox, root;
	std::shared_ptr<const updater::pluto::verified_install> client_manifest;
	std::string catalog, t5_catalog, updates = R"({"installed":[],"unknown":[]})", download;
	std::atomic<int> gets = 0;
	uint64_t reported_size = 0;
	bool transfer_aborted = false;
	int posts = 0, downloads = 0;
	std::string last_update_request;
	std::function<void(const std::string&)> on_post, on_download;
	std::atomic<bool> checking_patches = false, cancel_patches = false;
	std::function<void()> on_catalog;
	std::function<void()> on_interrupt;
	bool allow_save = true;
	int profile_writes = 0;
	std::function<bool(const std::string&, const std::vector<overlay::tool_removal>&)> review_installation;
	std::function<void(const overlay::progress&)> foreground;
	bool cancelled = false;
	bool playing = false;
	const overlay::progress progress(overlay::task_slot::foreground);

	void check(bool ok, const char* message)
	{
		if (!ok)
		{
			throw std::runtime_error(message);
		}
	}

	void rejects(const std::function<void()>& test)
	{
		try { test(); }
		catch (const std::exception&) { return; }
		throw std::runtime_error("Expected failure");
	}

	std::string file(const std::string& path, const std::string& bytes, bool = true,
		const std::string& kind = "gsc", const std::string& package = "")
	{
		const auto hash = utils::crc32::to_readable_string(utils::crc32::from_data(bytes.data(), bytes.size()));
		const auto type = kind == "map_gsc" ? std::string("gsc") : kind;
		return R"({"name":"label","types":[")" + type + R"("],"games":[],"install_type":")" + kind
			+ R"(","package":)" + (package.empty() ? "null" : "\"" + package + "\"") + R"(,"install_name":")" + path
			+ R"(","download_url":"https://example.org/package",)"
			+ R"("checksums":{"crc32":")" + hash + R"(","sha256":null}})";
	}

	std::string project(const std::string& id, const std::string& files, const std::string& requires_ids = "",
		const std::string& version = "1")
	{
		return R"({"public_id":")" + id + R"(","name":"Example","description":null,"requires":[)" + requires_ids
			+ R"(],"conflicts_with":[],"version":{"public_id":"v)" + version + R"(","version":")" + version
			+ R"(","games":["t6"],"downloads":[{"url":"https://example.org/package","archive":false}],"files":[)" + files + "]}}";
	}

	std::string list(const std::string& projects)
	{
		return R"({"projects":[)" + projects + "]}";
	}

	void parser_tests()
	{
		const auto a = file("a.gsc", "abc");
		const auto b = file("b.gsc", "def", false);
		const auto package = list(project("a", a + "," + b));
		const auto insecure = utils::string::replace(package, "https://", "http://");
		check(api::parse(insecure, "t6").front()->unavailable.has_value(), "require HTTPS for tool downloads");
		const auto released = [&](const std::string& date)
		{
			const auto json = utils::string::replace(package, R"("downloads":)", R"("released_at":")" + date + R"(","downloads":)");
			return api::parse(json, "t6").front()->released_at;
		};
		const auto utc = std::chrono::sys_days{ std::chrono::year{2026}/5/21 } + 2h + 33min + 52s;
		check(released("2026-05-21T02:33:52+00:00") == utc && released("2026-05-21T04:33:52+02:00") == utc
			&& released("2026-05-20T23:33:52-03:00") == utc && released("2026-05-21T02:33:52.123456Z") == utc, "release timestamps respect UTC offsets");
		check(!released("2026-02-31T02:33:52Z") && !released("missing") && !api::parse(package, "t6").front()->released_at,
			"missing or invalid release date does not block the patch");
		const auto description = std::string(300, 'x');
		const auto multiline = utils::string::replace(package, R"("description":null)",
			R"("description":")" + description + R"(\r\nNext line")");
		check(api::parse(multiline, "t6").front()->description == description + "\r\nNext line",
			"preserve long and multiline descriptions");
		check(api::parse(package, "t5").empty(), "wrong game");
		check(api::parse(package, "t6").front()->files.size() == 2, "multi-file release");
		const auto filtered = utils::string::replace(b, R"("games":[])", R"("games":["t5"])");
		check(api::parse(list(project("p", a + "," + filtered)), "t6").front()->files.size() == 1, "file game filter");
		const auto multi = file("first.gsc", "def") + "," + file("second.gsc", "abc");
		const auto parsed_multi = api::parse(list(project("p", multi)), "t6").front();
		check(!parsed_multi->unavailable && parsed_multi->files.size() == 2, "multi-file release without entry");
		check(api::parse(list(project("p", "")), "t6").front()->unavailable.has_value(), "empty file list");
		const auto plugin = file("ct5.dll", "test", true, "plugin");
		const auto t5 = utils::string::replace(list(project("ct5", plugin)), "t6", "t5");
		check(api::parse(t5, "t5").front()->files.at(0).path == "plugins/ct5.dll", "plugin mapping");
		check(api::parse(list(""), "t6").empty(), "empty catalog");
		rejects([] { api::parse("{}", "t6"); });
		rejects([&] { api::parse(package, ".."); });
		for (const auto& path : { "../a.gsc", "x/../a.gsc", "x/.. /a.gsc", "C:/a.gsc", "/a.gsc", "nul.gsc",
			"scripts/a.gsc:stream", "scripts/zm/a.exe", "scripts/zm/a.dll" })
		{
			const auto tools = api::parse(list(project("bad", file(path, "abc"))), "t6");
			check(tools.front()->unavailable.has_value(), "unsafe path");
		}
		check(api::parse(list(project("a", a + "," + a)), "t6").front()->unavailable.has_value(), "duplicate target");
		const auto first = project("a", a, "\"b\"");
		const auto missing = api::parse(list(first), "t6");
		rejects([&] { api::resolve(missing, *missing.front()); });
		const auto cycle = api::parse(list(first + "," + project("b", b, "\"a\"")), "t6");
		rejects([&] { api::resolve(cycle, *cycle.front()); });
		const auto chain = api::parse(list(first + "," + project("b", b)), "t6");
		check(api::resolve(chain, *chain.front()).front()->id == "b", "dependency order");
		const auto incompatible = utils::string::replace(first, R"("conflicts_with":[])", R"("conflicts_with":["b"])");
		const auto conflict = api::parse(list(incompatible + "," + project("b", b)), "t6");
		rejects([&] { api::resolve(conflict, *conflict.front()); });
		rejects([] { api::update_request("t6", {}); });
		rejects([] { api::update_request("t6", std::vector<std::string>(501)); });

		// A historical fastfile without a folder has no valid install destination.
		const auto bare = file("mod.ff", "data");
		const auto latest = project("mod", file("mod.ff", "data", true, "mod", "x"), "", "2");
		const auto other = project("other", b);
		const auto response = R"({"installed":[{"status":"update_available","project":)" + project("mod", bare + "," + a)
			+ R"(,"latest":)" + latest + R"(,"remove":[)" + bare + "," + a
			+ R"(]},{"status":"up_to_date","project":)" + other + R"(,"latest":)" + other + R"(,"remove":[]}]})";
		const auto matches = api::parse_updates(response, "t6");
		check(matches.size() == 2 && matches[0].remove.size() == 1
			&& matches[0].remove.front().path == "storage/t6/raw/scripts/zm/a.gsc"
			&& matches[1].target == "other", "skip only the unsupported removal");
	}

	void group_tests()
	{
		const auto groups = R"({"groups":[{"public_id":"z","name":"Competitive Patches"},)"
			R"({"public_id":"m","name":"Custom Maps"},{"public_id":"a","name":"Practice Tools"}],"projects":[)";
		const auto practice = utils::string::replace(project("helper", file("tool.gsc", "practice")),
			R"("version":"1")", R"("version":null,"title":"Preview")");
		const auto patch = project("patch", file("patch.gsc", "patch"), R"("helper")");
		const auto with_group = [](const std::string& data, const std::string& id)
		{
			return R"({"group":)" + id + "," + data.substr(1);
		};
		const auto items = api::parse(groups + with_group(practice, R"("a")") + "," + with_group(patch, R"("z")")
			+ "," + with_group(project("misc", file("misc.gsc", "misc")), "null")
			+ "," + with_group(project("stale", file("stale.gsc", "stale")), R"("removed")")
			+ "," + project("legacy", file("legacy.gsc", "legacy")) + "]}", "t6");
		check(items.size() == 5 && items[0]->category.name == "Practice Tools" && items[0]->category.order == 2
			&& items[1]->category.id == "z" && items[1]->category.order == 0, "manifest category order");
		for (size_t i = 2; i < items.size(); ++i)
		{
			check(items[i]->category.id == "z" && items[i]->category.name == "Competitive Patches"
				&& items[i]->category.order == 0, "null, stale and missing groups use the first declared group");
		}
		check(items[0]->version == "Preview" && api::resolve(items, *items[1]).front() == items[0],
			"unversioned dependencies resolve across groups");
		check(api::parse(list(practice), "t6").front()->category.name.empty(), "ungrouped catalog");
	}

	void documentation_tests()
	{
		const auto link = [](const std::string& fields)
		{
			const auto data = project("link", file("docs.gsc", "script"));
			return api::parse(list("{" + fields + "," + data.substr(1)), "t6").front()->docs_url;
		};
		check(link(R"("docs_url":"https://docs.example.org/guide","page_url":"https://github.com/a/b")")
			== "https://docs.example.org/guide", "prefer explicit documentation");
		check(link(R"("docs_url":null,"page_url":"https://gitlab.com/a/b")")
			== "https://gitlab.com/a/b#readme", "repository README fallback");
		check(link(R"("page_url":"https://discord.gg/example")").empty()
			&& link(R"("page_url":"https://github.com.evil.example/a/b")").empty()
			&& link(R"("docs_url":"file:///local")").empty()
			&& link(R"("docs_url":"https://user@host/guide")").empty(), "ignore non-doc and unsafe links");
	}

	void installation_tests()
	{
		const auto a = file("renamed.gsc", "abc");
		const auto b = file("b.gsc", "def", false);
		const auto manifest = utils::string::replace(list(project("p", a + "," + b)), R"("archive":false)", R"("archive":true)");
		auto files = api::parse(manifest, "t6").front()->files;
		check(files.size() == 2 && files[0].archive && files[1].archive
			&& files[0].path == "storage/t6/raw/scripts/zm/renamed.gsc" && files[1].path == "storage/t6/raw/scripts/zm/b.gsc",
			"ZIP selection uses digests, independently of local names");
		files[0].sha256 = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
		// ZIP also contains ../outside, which must never be extracted.
		const char* zip =
			"UEsDBBQAAAAAADh9k13CQSQ1AwAAAAMAAAAMAAAALi9tb2RzL2EuZ3NjYWJjUEsDBBQAAAAAADh9k11h4cQMAwAAAAMAAAAMAAAA"
			"Zm9sZGVyXGIuZ3NjZGVmUEsDBBQAAAAAADh9k10fKKpnAgAAAAIAAAAKAAAALi4vb3V0c2lkZW5vUEsBAhQAFAAAAAAAOH2TXcJB"
			"JDUDAAAAAwAAAAwAAAAAAAAAAAAAAIABAAAAAC4vbW9kcy9hLmdzY1BLAQIUABQAAAAAADh9k11h4cQMAwAAAAMAAAAMAAAAAAAA"
			"AAAAAACAAS0AAABmb2xkZXJcYi5nc2NQSwECFAAUAAAAAAA4fZNdHyiqZwIAAAACAAAACgAAAAAAAAAAAAAAgAFaAAAALi4vb3V0"
			"c2lkZVBLBQYAAAAAAwADAKwAAACEAAAAAAA=";
		DWORD size = 512;
		download.resize(size);
		check(CryptStringToBinaryA(zip, 0, CRYPT_STRING_BASE64, reinterpret_cast<BYTE*>(download.data()), &size,
			nullptr, nullptr), "decode test archive");
		download.resize(size);
		const auto cache = sandbox / "cache";
		const auto target = sandbox / "zip";
		tools::manifest_install::plan plan{ {}, files };
		cancelled = true;
		tools::manifest_install::apply(plan, target, cache, true, progress, [] { throw std::runtime_error("cancelled"); });
		cancelled = false;
		check(!fs::exists(target / files[0].path), "cancel before installation");
		const auto marker = target / ".launcher-pluto-update/installing";
		fs::create_directories(marker);
		const auto before = downloads;
		rejects([&] { tools::manifest_install::apply(plan, target, cache, true, progress, [] {}); });
		check(!fs::exists(target / files[0].path) && fs::is_directory(marker),
			"a pending client rollback blocks tool commits");
		fs::remove(marker);
		tools::manifest_install::apply(plan, target, cache, true, progress, [] {});
		check(downloads == before + 1 && api::matches(target / files[0].path, files[0])
			&& api::matches(target / files[1].path, files[1]) && !fs::exists(target / "outside"), "ZIP selection");
		plan = { files, {} };
		rejects([&] { tools::manifest_install::apply(plan, target, cache, false, progress, [] { throw std::runtime_error("disk"); }); });
		check(api::matches(target / files[0].path, files[0]) && api::matches(target / files[1].path, files[1]), "rollback");
		utils::io::write_file(target / files[1].path, "edited");
		tools::manifest_install::apply(plan, target, cache, false, progress, [] {});
		check(!fs::exists(target / files[0].path) && utils::io::read_file(target / files[1].path) == "edited", "preserve edits");
		plan = { {}, files };
		rejects([&] { tools::manifest_install::apply(plan, target, cache, false, progress, [] {}); });
		check(!fs::exists(target / files[0].path), "no partial installation");
	}

	void profile_tests()
	{
		const auto a = file("a.gsc", "abc");
		const auto old = project("example", a);
		catalog = list(old);
		download = "abc";
		launcher::get()->online_ = true;
		tools::migrate_selection(config::info);
		check(tools::reconcile(config::info, true, progress).empty(), "load catalog");
		const auto rows = tools::get_tools("t6");
		check(rows.size() == 1 && !rows[0].installed && tools::get_tools("t4").empty(), "catalog rows");
		tools::set_wanted(*rows[0].def, true);
		const auto path = root / "storage/t6/raw/scripts/zm/a.gsc";
		check(gets == 3 && utils::io::read_file(path) == "abc", "install from cached catalog");
		check(tools::get_tools("t6")[0].installed_version == "1", "verified installed version");
		// A second launcher can switch profiles in this same installation.
		const auto key = utils::string::to_lower(utils::io::path_to_utf8(fs::weakly_canonical(root)));
		const auto receipt = sandbox / "b2-v2" / std::format("installed-{:08x}.json", utils::crc32::from_data(key.data(), key.size()));
		fs::remove(path);
		check(!fs::exists(receipt), "loose patches do not create an installed-file database");
		utils::io::write_file(receipt, "{"); // Obsolete local state must never override the files on disk.
		tools::prepare_launch(config::info, progress, "t6");
		check(utils::io::read_file(path) == "abc", "Play notices external deletion without profile or catalog changes");
		auto blank = config::info;
		blank.wanted_tools->clear();
		check(tools::reconcile(blank, false, progress).empty() && !fs::exists(path), "offline profile switch");
		check(tools::reconcile(config::info, false, progress).empty() && fs::exists(path), "offline restore");

		const auto next = project("successor", file("new.gsc", "xyz"), "", "2");
		catalog = list(next);
		fs::remove(profiles::data_directory() / "b2-v2/t6.json");
		updates = R"({"installed":[{"status":"update_available","project":)" + old + R"(,"latest":)" + next
			+ R"(,"remove":[)" + a + "]}]}";
		download = "corrupt";
		check(tools::reconcile(config::info, true, progress).empty() && tools::get_tools("t6")[0].status
			== tools::state::update_available && fs::exists(path), "manual updates only");
		check(tools::get_tools("t6")[0].installed_version == "1" && tools::get_tools("t6")[0].def->version == "2",
			"installed version survives a project rename");
		check(!tools::reconcile(config::info, true, progress, "t6").empty() && fs::exists(path), "bad payload");
		download = "xyz";
		check(tools::reconcile(config::info, true, progress, "t6").empty() && !fs::exists(path)
			&& utils::io::read_file(path.parent_path() / "new.gsc") == "xyz", "verified update and cleanup");
		const auto renamed = path.parent_path() / "new.gsc";
		updates = R"({"installed":[],"unknown":[]})";
		check(tools::reconcile(config::info, true, progress).empty() && tools::get_tools("t6")[0].wanted,
			"successor retained across refreshes");
		check(tools::reconcile(blank, false, progress).empty() && !fs::exists(renamed), "disable successor");
		check(tools::reconcile(config::info, false, progress).empty() && fs::exists(renamed),
			"older profile restores successor offline");
		tools::set_wanted(*tools::get_tools("t6")[0].def, false);
		check(!fs::exists(renamed), "uninstall");
		utils::io::write_file(renamed, "custom");
		check(tools::reconcile(config::info, true, progress).empty(), "read unknown local file");
		check(!tools::get_tools("t6")[0].installed && tools::get_tools("t6")[0].installed_version.empty() && !tools::has_patch_update("t6"),
			"unknown bytes are not labeled with a release");
		tools::set_wanted(*tools::get_tools("t6")[0].def, true);
		check(utils::io::read_file(renamed) == "custom" && tools::get_tools("t6")[0].status == tools::state::repair_available,
			"install does not overwrite unknown local file");
		tools::set_wanted(*tools::get_tools("t6")[0].def, true);
		check(utils::io::read_file(renamed) == "xyz", "explicit repair");
		const auto alternative = project("alternative", file("new.gsc", "other"));
		catalog = list(next + "," + alternative);
		fs::remove(profiles::data_directory() / "b2-v2/t6.json");
		check(tools::reconcile(config::info, true, progress).empty(), "load competing projects");
		download = "other";
		tools::set_wanted(*tools::get_tools("t6")[1].def, true);
		check(utils::io::read_file(renamed) == "other" && !tools::get_tools("t6")[0].wanted, "same-path switch");
	}

	void branch_tests()
	{
		root = sandbox / "branches";
		const auto release = [](const std::string& shared, const std::string& bytes, const std::string& version)
		{
			auto data = project("group", shared, "", version);
			data.resize(data.size() - 2);
			return data + R"(,"variants":[{"public_id":"z","name":"HUD","files":[)"
				+ file("b2fr_hud.gsc", "hud", false)
				+ R"(]},{"public_id":"a","name":"No HUD","files":[)"
				+ file("b2fr_nohud.gsc", bytes, false) + R"(]}]},"mandatory":true})";
		};
		const auto shared = file("shared.gsc", "common");
		const auto branches = release(shared, "plain", "1");
		const auto b2op = project("three", file("b2op-plutonium.gsc", "high rounds"));
		catalog = list(branches + "," + b2op);
		const auto choices = api::parse(catalog, "t6");
		check(choices[0]->files.size() == 2 && choices[0]->own_files().size() == 1
			&& api::conflicts(*choices[0], *choices[1]), "one variant plus shared files");
		rejects([&] { api::parse(list(utils::string::replace(branches, "\"z\"", "\"a\"")), "t6"); });
		fs::remove(profiles::data_directory() / "b2-v2/t6.json");
		config::info.wanted_tools->clear();
		const auto dir = root / "storage/t6/raw/scripts/zm";
		const auto first = dir / "b2fr_hud.gsc";
		const auto second = dir / "b2fr_nohud.gsc";
		const auto common = dir / "shared.gsc";
		utils::io::write_file(common, "common");
		check(tools::reconcile(config::info, true, progress).empty(), "load branches");
		const auto rows = tools::get_tools("t6");
		check(rows.size() == 3 && rows[0].def->variant_name == "HUD" && rows[0].def->mandatory
			&& rows[1].def->variant_name == "No HUD" && rows[1].def->selection_key() == "v2:group:a"
			&& rows[2].def->id == "three" && !rows[2].def->mandatory
			&& !rows[0].installed && !rows[1].installed, "manifest project and variant order, shared-only detection");
		download = "hud";
		tools::set_wanted(*rows[0].def, true);
		const auto hud_profile = config::info;
		check(utils::io::read_file(first) == "hud" && !fs::exists(second), "HUD install");
		check(tools::reconcile(hud_profile, false, progress).empty(), "read cached project order");
		const auto cached = tools::get_tools("t6");
		check(cached.size() == 3 && cached[0].def->variant_name == "HUD" && cached[0].installed
			&& cached[1].def->variant_name == "No HUD" && cached[2].def->id == "three", "offline manifest order");
		catalog = list(b2op + "," + branches);
		tools::refresh_catalog();
		const auto reordered = tools::get_tools("t6");
		check(reordered.size() == 3 && reordered[0].def->id == "three"
			&& reordered[1].def->variant_name == "HUD" && reordered[1].installed && reordered[1].wanted
			&& reordered[2].def->variant_name == "No HUD" && !reordered[2].installed,
			"reordering preserves the selected variant");
		download = "wrong";
		tools::set_wanted(*tools::get_tools("t6")[2].def, true);
		check(utils::io::read_file(first) == "hud" && !fs::exists(second), "failed switch retains HUD");
		tools::prepare_launch(config::info, progress, "t6");
		check(utils::io::read_file(first) == "hud" && fs::exists(common) && tools::get_tools("t6")[1].wanted
			&& config::info.wanted_tools == hud_profile.wanted_tools, "Play after failed switch keeps working variant");
		download = "plain";
		review_installation = [](const auto&, const auto&) { return false; };
		tools::set_wanted(*tools::get_tools("t6")[2].def, true);
		review_installation = {};
		check(!fs::exists(first) && utils::io::read_file(second) == "plain"
			&& !tools::get_tools("t6")[1].wanted && tools::get_tools("t6")[2].wanted, "switch to No HUD");
		check(tools::reconcile(hud_profile, false, progress).empty() && fs::exists(first) && !fs::exists(second),
			"previous profile restores HUD offline");
		check(tools::reconcile(config::info, false, progress).empty() && !fs::exists(first) && fs::exists(second),
			"other profile restores No HUD offline");
		tools::set_wanted(*tools::get_tools("t6")[2].def, false);
		check(!fs::exists(first) && !fs::exists(second) && !fs::exists(common), "uninstall selected branch");

		utils::io::write_file(common, "common");
		utils::io::write_file(first, "hud");
		utils::io::write_file(second, "plain");
		check(tools::reconcile(hud_profile, true, progress, "t6").empty()
			&& tools::get_tools("t6")[1].installed && tools::get_tools("t6")[2].installed, "defer conflicting variants");
		tools::set_wanted(*tools::get_tools("t6")[1].def, true);
		check(fs::exists(first) && !fs::exists(second) && fs::exists(common), "keep only HUD");
		tools::set_wanted(*tools::get_tools("t6")[1].def, false);

		const auto prior = project("group", shared, "", "0");
		updates = R"({"installed":[{"status":"update_available","variant":null,"project":)" + prior
			+ R"(,"latest":)" + branches + R"(,"remove":[]}]})";
		utils::io::write_file(common, "common");
		check(tools::reconcile(hud_profile, true, progress, "t6").empty()
			&& tools::get_tools("t6")[1].needs_choice && !fs::exists(first) && !fs::exists(second), "unknown variant waits");
		tools::set_wanted(*tools::get_tools("t6")[2].def, true);
		check(!fs::exists(first) && fs::exists(second), "explicit variant selection");
		tools::set_wanted(*tools::get_tools("t6")[2].def, false);
		utils::io::write_file(common, "common");

		// An existing v1 installation has no v2 receipt. Preserve its branch when updating.
		const auto old = release(shared, "old", "0");
		updates = R"({"installed":[{"status":"update_available","variant":"a","project":)" + old + R"(,"latest":)" + branches
			+ R"(,"remove":[]}]})";
		utils::io::write_file(second, "old");
		config::info.wanted_tools = config::tool_selections{ { "t6", { "t6_b2fr_nohud" } } };
		check(tools::reconcile(config::info, true, progress).empty()
			&& tools::get_tools("t6")[2].status == tools::state::update_available, "detect legacy branch update");
		check(tools::get_tools("t6")[2].installed_version == "0" && tools::get_tools("t6")[1].installed_version.empty(),
			"installed version belongs to the correct branch");
		tools::set_wanted(*tools::get_tools("t6")[2].def, true);
		check(!fs::exists(first) && utils::io::read_file(second) == "plain", "update only No HUD");
		utils::io::write_file(second, "edited");
		tools::set_wanted(*tools::get_tools("t6")[1].def, true);
		check(!fs::exists(first) && utils::io::read_file(second) == "edited", "keep edited branch on switch");
	}

	void withdrawn_variant_test()
	{
		root = sandbox / "withdrawn";
		config::info.wanted_tools->clear();
		updates = R"({"installed":[]})";
		const auto cache = profiles::data_directory() / "b2-v2/t6.json";
		const auto dir = root / "storage/t6/raw/scripts/zm";
		const auto retired = file("retired.gsc", "retired", false);
		const auto variant = [](const std::string& id, const std::string& payload)
		{
			return R"({"public_id":")" + id + R"(","name":")" + id + R"(","files":[)" + payload + "]}";
		};
		// Both responses describe the same release. Only the offered variants changed.
		auto release = project("choices", "");
		release.resize(release.size() - 2);
		release += R"(,"variants":[)";
		const auto offered = variant("first", file("first.gsc", "first", false)) + ","
			+ variant("second", file("second.gsc", "second", false));
		const auto original = release + variant("old", retired) + "," + offered + "]}}";
		const auto latest = release + offered + "]}}";
		catalog = list(original);
		fs::remove(cache);
		check(tools::reconcile(config::info, true, progress).empty(), "load original variants");
		download = "retired";
		tools::set_wanted(*tools::get_tools("t6").at(0).def, true);
		check(utils::io::read_file(dir / "retired.gsc") == "retired", "install original variant");

		// Prime the update cache before the manager withdraws the installed variant.
		updates = R"({"installed":[{"status":"up_to_date","variant":"old","project":)" + original
			+ R"(,"latest":)" + original + R"(,"remove":[]}]})";
		check(tools::reconcile(config::info, true, progress).empty(), "check installed variant");
		const auto warm = posts;
		check(tools::reconcile(config::info, true, progress).empty() && posts == warm, "reuse unchanged update check");
		catalog = list(latest);
		fs::last_write_time(cache, fs::file_time_type::clock::now() - std::chrono::hours(1));
		updates = R"({"installed":[{"status":"update_available","variant":"old","project":)" + original
			+ R"(,"latest":)" + latest + R"(,"remove":[)" + retired + "]}]}";
		const auto before = downloads;
		check(tools::reconcile(config::info, true, progress, "t6").empty() && posts == warm + 1,
			"recheck on changed catalog with identical installed hashes");
		const auto choices = tools::get_tools("t6");
		check(tools::has_patch_update("t6") && choices.at(0).retired.size() == 1
			&& choices[0].retired.front().name == "old" && choices.at(1).retired.empty(),
			"warn once for a withdrawn installed variant with multiple replacements");
		check(choices.size() == 2 && choices[0].needs_choice && choices[1].needs_choice
			&& !choices[0].wanted && !choices[1].wanted && downloads == before
			&& utils::io::read_file(dir / "retired.gsc") == "retired"
			&& !fs::exists(dir / "first.gsc") && !fs::exists(dir / "second.gsc"), "wait for explicit replacement");
		download = "second";
		tools::set_wanted(*choices[1].def, true);
		check(!tools::has_patch_update("t6"), "replacing the withdrawn variant clears the warning");
		check(!fs::exists(dir / "retired.gsc") && !fs::exists(dir / "first.gsc")
			&& utils::io::read_file(dir / "second.gsc") == "second" && !tools::get_tools("t6")[1].needs_choice,
			"replace withdrawn variant after selection");

		// The v1 launcher left only a file, with no receipt or cached catalog.
		root = sandbox / "withdrawn-v1";
		const auto scripts = root / "storage/t6/raw/scripts/zm";
		const auto hud = file("b2fr_hud.gsc", "legacy HUD", false);
		const auto nohud = variant("plain", file("b2fr_nohud.gsc", "legacy No HUD", false));
		const auto previous = release + variant("hud", hud) + "," + nohud + "]}}";
		const auto remaining = release + nohud + "]}}";
		auto b2op = project("b2op", file("b2op-plutonium.gsc", "rounds"));
		b2op = utils::string::replace(b2op, R"("conflicts_with":[])", R"("conflicts_with":["choices"])");
		catalog = list(remaining + "," + b2op);
		fs::remove(cache);
		updates = R"({"installed":[{"status":"update_available","variant":"hud","project":)" + previous
			+ R"(,"latest":)" + remaining + R"(,"remove":[)" + hud + "]}]}";
		const auto path = scripts / "b2fr_hud.gsc";
		utils::io::write_file(path, "legacy HUD");
		config::info.wanted_tools.reset();
		last_update_request.clear();
		check(tools::migrate_selection(config::info) && tools::reconcile(config::info, true, progress, "t6").empty()
			&& last_update_request.contains(api::sha256(path)) && tools::get_tools("t6").at(0).needs_choice
			&& !fs::exists(scripts / "b2fr_nohud.gsc") && utils::io::read_file(path) == "legacy HUD",
			"detect withdrawn v1 HUD before first manifest install");
		auto conflicting = config::info;
		conflicting.wanted_tools = config::tool_selections{ { "t6", { "v2:b2op" } } };
		download = "rounds";
		check(tools::reconcile(conflicting, true, progress).contains("Example")
			&& !fs::exists(scripts / "b2op-plutonium.gsc") && fs::exists(path), "withdrawn HUD blocks B2OP");
		download = "legacy No HUD";
		tools::set_wanted(*tools::get_tools("t6").at(0).def, true);
		check(!fs::exists(path) && utils::io::read_file(scripts / "b2fr_nohud.gsc") == "legacy No HUD",
			"remove verified v1 HUD after choosing No HUD");

		// Both variants exist. The server may identify the current one first or last.
		const auto active = R"({"status":"up_to_date","variant":"plain","project":)" + remaining
			+ R"(,"latest":)" + remaining + R"(,"remove":[]})";
		const auto withdrawn = R"({"status":"update_available","variant":"hud","project":)" + previous
			+ R"(,"latest":)" + remaining + R"(,"remove":[)" + hud + "]}";
		for (bool reverse : { false, true })
		{
			utils::io::write_file(path, "legacy HUD");
			updates = R"({"installed":[)" + (reverse ? withdrawn + "," + active : active + "," + withdrawn) + "]}";
			catalog = list(remaining) + (reverse ? " " : "");
			fs::remove(cache);
			check(tools::reconcile(config::info, true, progress, "t6").empty() && fs::exists(path),
				"no automatic removal of withdrawn sibling");
			const auto rows = tools::get_tools("t6");
			check(rows.size() == 1 && rows[0].installed && rows[0].needs_choice, "offer to keep current variant");
			const auto count = downloads;
			tools::set_wanted(*rows[0].def, true);
			check(!fs::exists(path) && downloads == count && utils::io::read_file(scripts / "b2fr_nohud.gsc") == "legacy No HUD",
				"keep current variant and remove retired sibling in either response order");
		}
	}

	void plugin_case_test()
	{
		root = sandbox / "plugin-case";
		const auto cache = profiles::data_directory() / "b2-v2/t6.json";
		const auto plugin = [](const std::string& path, const std::string& bytes)
		{
			return file(path, bytes, true, "plugin");
		};
		const auto original = project("timer", plugin("T6EE_Plugin.dll", "old plugin"));
		const auto latest = project("timer", plugin("t6ee_plugin.dll", "new plugin"), "", "2");
		const auto path = root / "plugins/T6EE_Plugin.dll";
		config::info.wanted_tools = config::tool_selections{ { "t6", { "v2:timer" } } };
		catalog = list(original);
		fs::remove(cache);
		updates = R"({"installed":[]})";
		download = "old plugin";
		check(tools::reconcile(config::info, true, progress).empty() && fs::exists(path), "install mixed-case plugin");
		catalog = list(latest);
		fs::remove(cache);
		updates = R"({"installed":[{"status":"update_available","project":)" + original
			+ R"(,"latest":)" + latest + R"(,"remove":[]}]})";
		download = "new plugin";
		tools::refresh_catalog();
		tools::set_wanted(*tools::get_tools("t6").at(0).def, true);
		check(utils::io::read_file(path) == "new plugin", "case-only rename after verifying the plugin");
	}

	void addon_tests()
	{
		root = sandbox / "addons";
		const auto cache = profiles::data_directory() / "b2-v2/t6.json";
		const auto timer = root / "storage/t6/raw/scripts/zm/t6ee.gsc";
		const auto plugin = root / "plugins/T6EE_Plugin.dll";
		const auto other = timer.parent_path() / "other.gsc";
		const auto parent = utils::string::replace(project("timer", file("t6ee.gsc", "fixture")),
			R"("conflicts_with":[])", R"("conflicts_with":["other"])");
		const auto child = R"({"addon_for":"timer",)" + project("plugin",
			file("T6EE_Plugin.dll", "fixture", true, "plugin")).substr(1);
		const auto competitor = project("other", file("other.gsc", "fixture"));
		const auto items = api::parse(list(child + "," + parent), "t6");
		check(items.front()->addon_for == "timer" && api::resolve(items, *items.front()) == api::catalog{ items[1], items[0] },
			"add-on implies dependency even without a separate requires entry");
		const auto cycle = api::parse(list(child + "," + R"({"addon_for":"plugin",)" + parent.substr(1)), "t6");
		rejects([&] { api::resolve(cycle, *cycle[0]); });
		const auto named = [](const std::string& data, const std::string& name)
		{
			return utils::string::replace(data, "Example", name);
		};
		const auto both = named(utils::string::replace(child, R"("requires":[])", R"("requires":["timer"])"), "LiveSplit")
			+ "," + named(competitor, "Other") + "," + named(parent, "Timer");
		const auto load = [&](const std::string& projects)
		{
			catalog = list(projects);
			fs::remove(cache);
			check(tools::reconcile(config::info, true, progress).empty(), "read add-on catalog");
		};
		const auto select = [](const std::string& id, const bool wanted)
		{
			const auto rows = tools::get_tools("t6");
			const auto match = std::ranges::find_if(rows, [&](const auto& item) { return item.def->id == id; });
			check(match != rows.end(), "find project");
			tools::set_wanted(*match->def, wanted);
		};
		config::info.wanted_tools = config::tool_selections{};
		launcher::get()->online_ = true;
		updates = R"({"installed":[]})";
		download = "fixture";
		load(child);
		select("plugin", true);
		check(tools::get_tools("t6").front().status == tools::state::unavailable && !fs::exists(plugin), "missing parent");
		load(both);
		select("other", true);
		check(fs::exists(other), "install conflicting patch");
		const auto original = config::info.wanted_tools;
		catalog = list(competitor);
		fs::remove(cache);
		select("plugin", true);
		check(config::info.wanted_tools == original && fs::exists(other) && !fs::exists(plugin),
			"withdrawn click target cannot remove the installed conflict");
		load(both);
		const auto writes = profile_writes;
		const auto before = downloads;
		int prompts = 0;
		review_installation = [&](const auto& target, const auto& removed)
		{
			check(target == "LiveSplit" && removed.size() == 1 && removed.front().name == "Other"
				&& removed.front().game == "t6", "preview includes the parent's conflict");
			return ++prompts >= 2;
		};
		select("plugin", true);
		check(prompts == 1 && profile_writes == writes && downloads == before && config::info.wanted_tools == original
			&& fs::exists(other) && !fs::exists(timer) && !fs::exists(plugin)
			&& tools::get_tools("t6")[1].wanted, "cancel leaves files, profile and UI unchanged");
		// Remove the common fixture payload so the next attempt has to download.
		fs::remove(cache.parent_path() / "files" / items.front()->files.front().digest());
		download = "damaged";
		select("plugin", true);
		check(prompts == 2 && profile_writes == writes && config::info.wanted_tools == original && fs::exists(other)
			&& !fs::exists(timer) && !fs::exists(plugin), "failed add-on cannot select its conflicting parent");
		download = "fixture";
		select("plugin", true);
		check(prompts == 3 && profile_writes == writes + 1, "retry requires approval again and saves once");
		check(fs::exists(timer) && fs::exists(plugin) && !fs::exists(other), "apply timer-only conflict on plugin install");
		select("plugin", false);
		check(fs::exists(timer) && !fs::exists(plugin), "plugin uninstall preserves timer");
		select("plugin", true);
		select("timer", false);
		check(prompts == 3 && !fs::exists(timer) && !fs::exists(plugin), "uninstall timer also removes plugin silently");
		load(both);
		check(!fs::exists(timer) && !fs::exists(plugin), "cascade persists in profile");
		select("timer", true);
		check(fs::exists(timer) && !fs::exists(plugin), "timer does not require plugin");
		select("plugin", true);
		review_installation = [&](const auto& target, const auto& removed)
		{
			++prompts;
			check(target == "Other" && removed.size() == 2 && removed[0].name == "LiveSplit"
				&& removed[1].name == "Timer", "list dependent plugin and timer once each");
			return true;
		};
		const auto both_selected = config::info.wanted_tools;
		allow_save = false;
		select("other", true);
		allow_save = true;
		check(prompts == 4 && config::info.wanted_tools == both_selected && fs::exists(timer) && fs::exists(plugin)
			&& !fs::exists(other) && !tools::get_tools("t6")[1].wanted, "save failure after approval preserves installed tools");
		select("other", true);
		check(prompts == 5 && !fs::exists(timer) && !fs::exists(plugin) && fs::exists(other), "timer conflict removes dependent plugin");
		review_installation = {};
		select("other", false);
		utils::io::write_file(timer, "fixture");
		utils::io::write_file(plugin, "fixture");
		load(both);
		select("timer", false);
		check(!fs::exists(timer) && !fs::exists(plugin), "remove verified legacy add-on without receipt");
		utils::io::write_file(timer, "edited");
		load(both);
		select("plugin", true);
		check(!fs::exists(plugin) && utils::io::read_file(timer) == "edited", "do not bypass timer repair");
		fs::remove(timer);
		load(both);
		config::info.wanted_tools = config::tool_selections{ { "t6", { "t6_ee_plugin" } } };
		load(both);
		check(fs::exists(plugin) && fs::exists(timer), "restore legacy profile with only a plugin selection");
		select("plugin", false);
		check(fs::exists(timer) && !fs::exists(plugin), "keep implicit timer after plugin removal");

		const auto ct5 = root / "plugins/ct5.dll";
		t5_catalog = list(utils::string::replace(project("ct5", utils::string::replace(
			file("ct5.dll", "fixture"), R"("gsc")", R"("plugin")")), "t6", "t5"));
		fs::remove(cache.parent_path() / "t5.json");
		load(both);
		tools::set_wanted(*tools::get_tools("t5").front().def, true);
		check(fs::exists(timer) && fs::exists(ct5), "timer alone coexists with CT5");
		const auto t5 = std::exchange(t5_catalog, "{");
		fs::remove(cache.parent_path() / "t5.json");
		tools::refresh_catalog();
		const auto with_ct5 = config::info.wanted_tools;
		select("plugin", true);
		check(fs::exists(ct5) && !fs::exists(plugin) && config::info.wanted_tools == with_ct5,
			"an unavailable game cannot hide an installed plugin conflict");
		t5_catalog = t5;
		tools::refresh_catalog();
		review_installation = [&](const auto&, const auto& removed)
		{
			++prompts;
			check(removed.size() == 1 && removed[0].game == "t5", "cross-game plugin warning identifies game");
			return true;
		};
		select("plugin", true);
		check(prompts == 6, "cross-game replacement prompts once");
		review_installation = {};
		check(fs::exists(plugin) && !fs::exists(ct5) && fs::exists(timer), "enforce plugin-specific conflict");
		tools::set_wanted(*tools::get_tools("t5").front().def, true);
		check(!fs::exists(plugin) && fs::exists(ct5) && fs::exists(timer), "CT5 only replaces the add-on");
		tools::set_wanted(*tools::get_tools("t5").front().def, false);
		t5_catalog.clear();
		fs::remove(cache.parent_path() / "t5.json");
		select("plugin", true);
		load(child);
		select("plugin", false);
		check(!fs::exists(plugin) && fs::exists(timer), "uninstall orphaned add-on while parent is delisted");
		load(both);
		select("plugin", true);
		load("");
		select("timer", false);
		check(!fs::exists(timer) && !fs::exists(plugin) && tools::get_tools("t6").empty(), "remove delisted add-on with timer");
	}

	std::string update_to(const std::string& old, const std::string& latest, const std::string& remove,
		const std::string& variant = "")
	{
		return R"({"status":"update_available","variant":")" + variant + R"(","project":)" + old
			+ R"(,"latest":)" + latest + R"(,"remove":[)" + remove + "]}";
	}

	void merged_addon_tests()
	{
		const auto timer = project("timer", file("t6ee.gsc", "timer64"), "", "6.4");
		const auto dll = file("T6EE_Plugin.dll", "plugin64", true, "plugin");
		const auto plugin = R"({"addon_for":"timer",)" + project("plugin", dll, R"("timer")", "6.4").substr(1);
		const auto next = project("timer", file("t6ee.gsc", "timer65"), "", "6.5");
		const auto patch_update = update_to(timer, next, "");
		const auto plugin_update = update_to(plugin, next, dll);
		launcher::get()->online_ = true;
		for (bool reverse : { false, true })
		{
			root = sandbox / (reverse ? "plugin-first" : "timer-first");
			const auto script = root / "storage/t6/raw/scripts/zm/t6ee.gsc";
			const auto addon = root / "plugins/T6EE_Plugin.dll";
			config::info.wanted_tools = config::tool_selections{};
			config::info.auto_patch_updates = false;
			updates = R"({"installed":[]})";
			catalog = list(timer + "," + plugin);
			tools::refresh_catalog();
			download = "timer64";
			tools::set_wanted(*tools::get_tools("t6").at(0).def, true);
			download = "plugin64";
			tools::set_wanted(*tools::get_tools("t6").at(1).def, true);
			check(fs::exists(script) && fs::exists(addon), "install both 6.4 projects");
			catalog = list(next);
			updates = R"({"installed":[)" + (reverse ? plugin_update + "," + patch_update : patch_update + "," + plugin_update) + "]}";
			tools::refresh_catalog();
			const auto rows = tools::get_tools("t6");
			check(rows.size() == 1 && rows[0].installed_version == "6.4" && rows[0].outdated()
				&& fs::exists(addon), "one upgrade for both 6.4 projects, no removal on refresh");
			if (!reverse)
			{
				t5_catalog = list(utils::string::replace(project("ct5", file("ct5.dll", "ct5", true, "plugin")), "t6", "t5"));
				fs::remove(sandbox / "b2-v2/t5.json");
				tools::refresh_catalog();
				const auto selected = config::info.wanted_tools;
				download = "ct5";
				tools::set_wanted(*tools::get_tools("t5").at(0).def, true);
				check(config::info.wanted_tools == selected && !fs::exists(root / "plugins/ct5.dll") && fs::exists(addon),
					"a pending timer merge cannot hide the installed plugin from CT5");
				t5_catalog.clear();
				fs::remove(sandbox / "b2-v2/t5.json");
				download = "broken";
				check(!tools::reconcile(config::info, true, progress, "t6").empty()
					&& utils::io::read_file(script) == "timer64" && utils::io::read_file(addon) == "plugin64",
					"failed 6.5 download preserves both 6.4 files");
				download = "timer65";
				tools::set_wanted(*tools::get_tools("t6").at(0).def, true);
			}
			else
			{
				config::info.auto_patch_updates = true;
				download = "timer65";
				tools::refresh_catalog();
				const auto before = gets.load() + posts + downloads;
				tools::prepare_launch(config::info, progress, "t6");
				check(before == gets.load() + posts + downloads, "cached merged update makes no requests at Play");
			}
			updates = R"({"installed":[]})";
			tools::refresh_catalog();
			check(utils::io::read_file(script) == "timer65" && !fs::exists(addon)
				&& tools::get_tools("t6").size() == 1 && !tools::has_patch_update("t6"), "no stale plugin row after upgrade");
			auto profile = config::info;
			profile.wanted_tools = config::tool_selections{ { "t6", { "v2:plugin" } } };
			check(tools::reconcile(profile, false, progress).empty() && tools::get_tools("t6").at(0).wanted
				&& fs::exists(script) && !fs::exists(addon), "old add-on selection restores only the successor");
		}
		config::info.auto_patch_updates = false;
	}

	void merged_variant_tests()
	{
		const auto hud = file("b2fr_hud.gsc", "old HUD", false);
		const auto plain = file("b2fr_nohud.gsc", "old No HUD", false);
		auto old = project("fr", "", "", "3.9");
		old.resize(old.size() - 2);
		old += R"(,"variants":[{"public_id":"hud","name":"HUD","files":[)" + hud
			+ R"(]},{"public_id":"plain","name":"No HUD","files":[)" + plain + "]}]}}";
		for (const auto* mode : { "hud", "plain", "both", "reverse", "named", "current", "reuse", "edited", "v1" })
		{
			root = sandbox / mode;
			const auto scripts = root / "storage/t6/raw/scripts/zm";
			const auto first = scripts / "b2fr_hud.gsc";
			const auto second = scripts / "b2fr_nohud.gsc";
			const std::string_view scenario = mode;
			const bool named = scenario == "named";
			const bool reuse = scenario == "reuse";
			const bool edited = scenario == "edited";
			const auto target = reuse ? second : scripts / "b2fr.gsc";
			auto next = project("fr", named ? "" : file(target.filename().string(), "combined"), "", "4.0");
			if (named)
			{
				next.resize(next.size() - 2);
				next += R"(,"variants":[{"public_id":"single","name":"Combined","files":[)"
					+ file("b2fr.gsc", "combined", false) + "]}]}}";
			}
			const auto a = update_to(old, next, hud, "hud");
			const auto b = update_to(old, next, reuse ? "" : plain, "plain");
			const bool only_plain = scenario == "plain";
			const bool both = !only_plain && scenario != "hud";
			if (scenario == "v1")
			{
				fs::remove(profiles::data_directory() / "b2-v2/t6.json");
				utils::io::write_file(first, "old HUD");
				utils::io::write_file(second, "old No HUD");
				config::info.wanted_tools.reset();
				check(tools::migrate_selection(config::info), "discover legacy variants without receipts");
			}
			else
			{
				config::info.wanted_tools = config::tool_selections{};
				updates = R"({"installed":[]})";
				catalog = list(old);
				tools::refresh_catalog();
				download = only_plain ? "old No HUD" : "old HUD";
				tools::set_wanted(*tools::get_tools("t6").at(only_plain ? 1 : 0).def, true);
				if (both) utils::io::write_file(second, edited ? "player edits" : "old No HUD");
			}
			if (scenario == "current") utils::io::write_file(target, "combined");
			if (scenario == "reverse") config::info.wanted_tools = config::tool_selections{ { "t6", { "t6_b2fr_nohud" } } };
			catalog = list(next);
			auto matches = only_plain ? b : a;
			if (both) matches = scenario == "reverse" ? b + "," + a : a + "," + b;
			updates = R"({"installed":[)" + matches + "]}";
			tools::refresh_catalog();
			const auto rows = tools::get_tools("t6");
			check(rows.size() == 1 && rows[0].wanted && rows[0].outdated() && !rows[0].needs_choice,
				"merged release has one update and no variant prompt");
			download = "combined";
			const auto verify = [&]
			{
				check(!fs::exists(first) && utils::io::read_file(target) == "combined", "install combined release");
				if (edited) check(utils::io::read_file(second) == "player edits", "preserve edited branch");
				else if (!reuse) check(!fs::exists(second), "clean up secondary branch");
			};
			check(tools::reconcile(config::info, true, progress, "t6").empty(), "merge every installed variant");
			verify();
			updates = R"({"installed":[]})";
			tools::refresh_catalog();
			check(tools::get_tools("t6").size() == 1 && !tools::has_patch_update("t6"), "no retired branch after refresh");
			tools::set_wanted(*tools::get_tools("t6").at(0).def, false);
			check(!fs::exists(target), "uninstall combined release");
			auto profile = config::info;
			profile.wanted_tools = config::tool_selections{ { "t6", { only_plain ? "v2:fr:hud" : "v2:fr:plain" } } };
			check(tools::reconcile(profile, false, progress).empty(), "inactive branch restores combined release offline");
			verify();
		}
	}

	void delisted_tests(bool grouped)
	{
		root = sandbox / (grouped ? "delisted-grouped" : "delisted");
		config::info.wanted_tools->clear();
		const auto cache = profiles::data_directory() / "b2-v2/t6.json";
		const auto dir = root / "storage/t6/raw/scripts/zm";
		const auto patch = project("retired", file("original.gsc", "patch") + "," + file("edited.gsc", "patch", false));
		updates = R"({"installed":[]})";
		catalog = grouped ? R"({"groups":[{"public_id":"prior","name":"Original Name"}],"projects":[{"group":"prior",)"
			+ patch.substr(1) + "]}" : list(patch);
		fs::remove(cache);
		check(tools::reconcile(config::info, true, progress).empty(), "load soon-to-be delisted patch");
		download = "patch";
		tools::set_wanted(*tools::get_tools("t6").at(0).def, true);
		check(fs::exists(dir / "original.gsc") && fs::exists(dir / "edited.gsc"), "install patch before delisting");
		utils::io::write_file(dir / "edited.gsc", "custom");
		const auto count = downloads;
		auto blank = config::info;
		blank.wanted_tools->clear();
		const auto live = R"({"group":"g",)" + project("live", file("live.gsc", "live")).substr(1);
		const auto remaining = R"({"groups":[{"public_id":"g","name":"Practice Tools"},)"
			R"({"public_id":"prior","name":"Renamed Group"}],"projects":[)" + live + "]}";
		utils::io::write_file(cache, remaining);
		check(tools::reconcile(blank, false, progress).empty() && tools::get_tools("t6").size() == 1,
			"offline catalog cannot infer delisting");
		fs::last_write_time(cache, fs::file_time_type::clock::now() - std::chrono::hours(1));
		const auto cached_at = std::chrono::floor<std::chrono::seconds>(
			std::chrono::clock_cast<std::chrono::system_clock>(fs::last_write_time(cache)));
		catalog = "{";
		check(tools::reconcile(blank, true, progress).empty() && tools::get_tools("t6").size() == 1
			&& tools::catalog_message("t6") == localization::get(localization::entry::patches_cached), "fallback cannot infer delisting");
		check(tools::last_catalog_refresh("t6") == cached_at, "failed refresh preserves the cached catalog timestamp");
		fs::remove(cache);
		check(tools::reconcile(blank, true, progress).empty() && tools::get_tools("t6").empty(),
			"missing catalog cannot infer delisting");
		check(!tools::last_catalog_refresh("t6"), "no timestamp without a catalog");
		catalog = remaining + " ";
		updates = "{";
		for (int i = 0; i < 2; ++i)
		{
			check(tools::reconcile(blank, true, progress).empty() && tools::get_tools("t6").size() == 1
				&& tools::catalog_message("t6") == localization::get(localization::entry::patches_check_failed), "failed or pending update check cannot infer delisting");
			check(tools::last_catalog_refresh("t6") > cached_at, "successful catalog refresh advances its timestamp");
		}
		updates = R"({"installed":[]})";
		catalog = remaining;
		fs::remove(cache);
		check(tools::reconcile(blank, true, progress, "t6").empty(), "confirm delisting");
		const auto rows = tools::get_tools("t6");
		check(rows.size() == 2 && rows[1].status == tools::state::delisted && rows[1].installed
			&& rows[1].def->category.name == (grouped ? "Renamed Group" : "Practice Tools")
			&& rows[1].def->category.order == (grouped ? 1 : 0) && rows[1].def->id == "retired"
			&& utils::io::read_file(dir / "original.gsc") == "patch", "retain delisted installation across profiles");
		if (!grouped) return; // Only group resolution differs for withdrawn projects.
		tools::set_wanted(*rows[1].def, true);
		check(downloads == count && utils::io::read_file(dir / "edited.gsc") == "custom", "no delisted reinstall");
		catalog = R"({"groups":[{"public_id":"first","name":"Maps"},{"public_id":"g","name":"Practice Tools"}],"projects":[)"
			+ live + "]}";
		fs::remove(cache);
		check(tools::reconcile(config::info, true, progress).empty() && tools::get_tools("t6").at(1).def->category.id == "first",
			"removed or missing project group uses the first manifest group even if otherwise empty");
		catalog = R"({"groups":[],"projects":[)" + live + "]}";
		fs::remove(cache);
		check(tools::reconcile(config::info, true, progress).empty(), "load flat catalog");
		const auto flat = tools::get_tools("t6");
		check(flat.size() == 2 && flat[0].def->id == "live" && flat[1].status == tools::state::delisted
			&& flat[0].def->category.name.empty() && flat[1].def->category.name.empty()
			&& flat[0].def->category.order == flat[1].def->category.order, "plain list ends with delisted projects");
		catalog = list("");
		fs::remove(cache);
		check(tools::reconcile(config::info, true, progress).empty() && tools::get_tools("t6").size() == 1
			&& tools::catalog_message("t6").empty(), "empty live catalog still offers uninstall");
		tools::set_wanted(*tools::get_tools("t6").at(0).def, false);
		check(tools::get_tools("t6").empty() && !fs::exists(dir / "original.gsc")
			&& utils::io::read_file(dir / "edited.gsc") == "custom" && downloads == count,
			"delisted uninstall preserves edited files");
		check(tools::reconcile(config::info, true, progress).empty() && tools::get_tools("t6").empty()
			&& tools::catalog_message("t6") == localization::get(localization::entry::patches_empty), "delisted row removed");
	}

	// Minimal stored ZIPs keep the fixture names (including malicious ones) visible.
	std::string package_zip(const std::vector<std::pair<std::string, std::string>>& files)
	{
		std::string data, directory;
		const auto word = [](std::string& out, uint16_t n) { out.append(reinterpret_cast<const char*>(&n), 2); };
		const auto dword = [](std::string& out, uint32_t n) { out.append(reinterpret_cast<const char*>(&n), 4); };
		for (const auto& [name, bytes] : files)
		{
			const auto offset = static_cast<uint32_t>(data.size());
			dword(data, 0x04034b50);
			dword(directory, 0x02014b50);
			word(directory, 20);
			for (auto* out : { &data, &directory })
			{
				word(*out, 20);
				out->append(8, '\0');
				dword(*out, utils::crc32::from_data(bytes.data(), bytes.size()));
				dword(*out, static_cast<uint32_t>(bytes.size()));
				dword(*out, static_cast<uint32_t>(bytes.size()));
				word(*out, static_cast<uint16_t>(name.size()));
				word(*out, 0);
			}
			data += name + bytes;
			directory.append(10, '\0');
			dword(directory, offset);
			directory += name;
		}
		const auto offset = static_cast<uint32_t>(data.size());
		data += directory;
		dword(data, 0x06054b50);
		dword(data, 0);
		word(data, static_cast<uint16_t>(files.size()));
		word(data, static_cast<uint16_t>(files.size()));
		dword(data, static_cast<uint32_t>(directory.size()));
		dword(data, offset);
		word(data, 0);
		return data;
	}

	void enum_tests()
	{
		const auto parse = [](const std::string& f) { return api::parse(list(project("type", f)), "t6").front(); };
		for (const auto* name : { "main.csc", "main.lua", "main.menu", "x.ff", "x.iwd", "file.dll", "mods/x.gsc",
			"../test.gsc", "CONIN$.gsc", "x.gsc:stream", "a..b.gsc", R"(a\\b.gsc)", "LPT1.gsc" })
			check(parse(file(name, "f"))->unavailable.has_value(), "unsupported raw file or path");
		check(parse(file("x.gsc", "f", true, "raw"))->unavailable.has_value(), "no general raw placement");
		check(parse(file("f.dll", "f", true, "plugin", "folder"))->unavailable.has_value(), "no folder override");
		for (const auto* name : { "run.bat", "f.dll", "mod.json", "file.customdata" })
			check(!parse(file(name, "f", true, "mod", "zm_x"))->unavailable, "listed package files of any safe type are supported");
		for (const auto* folder : { "", ".", "..", "aux", "other/zm_x", "C:", "zm_x.", "zm_x " })
			check(parse(file("mod.ff", "f", true, "mod", folder))->unavailable.has_value(), "unsafe mod identifier");
		const auto gsc = file("patch.gsc", "f");
		const auto directed = R"({"path":"../other.gsc","install_paths":[{"game":"t6","path":"plugins/bad.dll"}],"archive_path":"x",)" + gsc.substr(1);
		check(parse(directed)->files.at(0).path == "storage/t6/raw/scripts/zm/patch.gsc", "ignore legacy instructions");
		check(parse(utils::string::replace(gsc, "install_type", "unused"))->unavailable.has_value(), "no inference without enum");
		check(parse(utils::string::replace(gsc, R"("install_type":"gsc")", R"("install_type":null)"))->unavailable.has_value(), "null enum");
		for (const auto* game : { "t4", "t5" })
		{
			const auto manifest = utils::string::replace(list(project("a", gsc)), "t6", game);
			check(api::parse(manifest, game).at(0)->files.at(0).path == fs::path("storage") / game / "raw/scripts/sp/patch.gsc",
				"single player script mapping");
		}
		check(parse(file("mod.ff", "mod", true, "mod", "zm_x"))->files[0].path == "storage/t6/mods/zm_x/mod.ff",
			"direct mod destination");
		check(parse(file("zm_x.ipak", "map", true, "usermap", "zm_x"))->files[0].path == "storage/t6/usermaps/zm_x/zm_x.ipak",
			"direct usermap destination");
		const auto map_script = parse(file("o-prac-menu.gsc", "origins", true, "map_gsc", "zm_tomb"));
		check(!map_script->unavailable && map_script->files.size() == 1
			&& map_script->files[0].kind == api::install_kind::map_gsc
			&& !map_script->files[0].packaged() && map_script->files[0].package.empty()
			&& map_script->files[0].script()
			&& map_script->files[0].path == "storage/t6/raw/scripts/zm/zm_tomb/o-prac-menu.gsc",
			"map_gsc destination and loose script semantics");
		const auto custom_map = parse(file("menu.gsc", "custom", true, "map_gsc", "sanatorium"));
		check(!custom_map->unavailable
			&& custom_map->files[0].path == "storage/t6/raw/scripts/zm/sanatorium/menu.gsc",
			"map_gsc accepts arbitrary safe map folder names");
		for (const auto* game : { "t4", "t5" })
		{
			const auto manifest = utils::string::replace(
				list(project("a", file("patch.gsc", "sp", true, "map_gsc", "sanatorium"))), "t6", game);
			check(api::parse(manifest, game).at(0)->files.at(0).path == fs::path("storage") / game / "raw/scripts/sp/sanatorium/patch.gsc",
				"single player map_gsc mapping");
		}
		for (const auto* folder : { "", ".", "..", "aux", "zm_tomb/sub", "C:", "zm_tomb.", "zm_tomb " })
			check(parse(file("o-prac-menu.gsc", "origins", true, "map_gsc", folder))->unavailable.has_value(),
				"map_gsc requires a single safe package folder and never falls back to scripts root");
		check(parse(file("patch.gsc", "f", true, "gsc", "zm_tomb"))->unavailable.has_value(),
			"gsc rejects non-null package");
		check(parse(file("o-prac-menu.lua", "f", true, "map_gsc", "zm_tomb"))->unavailable.has_value(),
			"map_gsc requires .gsc extension");
		check(parse(utils::string::replace(file("o-prac-menu.gsc", "f", true, "map_gsc", "zm_tomb"),
			R"("types":["gsc"])", R"("types":["map_gsc"])"))->unavailable.has_value(),
			"map_gsc requires gsc in types");
	}

	void interrupted_transfer_tests()
	{
		namespace install = tools::manifest_install;
		const auto home = sandbox / "interruptions";
		const auto cache = home / "files";
		const auto client = home / "client";
		const auto live = home / std::format("prefetch-{}-123", GetCurrentProcessId());
		const auto abandoned = home / "prefetch-4294967294-321";
		const auto active_install = client / std::format(".cpl-{}-{{5C98322D-06A4-48B2-8B41-0E937623FB33}}", GetCurrentProcessId());
		const auto stage = client / ".cpl-{5C98322D-06A4-48B2-8B41-0E937623FB33}";
		const auto rollback = client / ".cpl-{5C98322D-06A4-48B2-8B41-0E937623FB34}";
		const auto unknown = client / ".cpl-{5C98322D-06A4-48B2-8B41-0E937623FB35}";
		for (const auto& dir : { stage, live, abandoned, rollback, unknown, active_install })
		{
			utils::io::write_file(dir / "download-1{5C98322D-06A4-48B2-8B41-0E937623FB36}.tmp", "unfinished");
			utils::io::write_file(dir / "archive-1/0", "member");
		}
		utils::io::write_file(rollback / "old-0", "backup");
		utils::io::write_file(unknown / "notes.txt", "keep");
		install::cleanup_interrupted(client, cache);
		check(!fs::exists(stage) && !fs::exists(abandoned) && fs::exists(live / "archive-1/0")
			&& fs::exists(rollback / "archive-1/0") && fs::exists(rollback / "old-0")
			&& fs::exists(unknown / "notes.txt") && fs::exists(active_install / "archive-1/0"), "only abandoned staging cleaned");
	}

	void streaming_tests()
	{
		const auto dir = sandbox / "streams";
		const auto target = dir / "download";
		check(utils::io::write_file_atomically(target, "previous"), "existing download");
		rejects([&]
		{
			utils::io::write_stream_atomically(target, [](std::ostream& out)
			{
				out << "partial";
				throw std::runtime_error("interrupted");
			});
		});
		check(!utils::io::write_stream_atomically(target, [](std::ostream& out) { out.setstate(std::ios::badbit); }),
			"write error reported");
		check(utils::io::read_file(target) == "previous" && std::distance(fs::directory_iterator(dir), fs::directory_iterator{}) == 1,
			"failed transfers keep the previous download and clean up partial bytes");

		const std::string payload(1024 * 1024 + 17, 'x');
		const auto zip = package_zip({ {"mods/zm_x/mod.ff", payload}, {"usermaps/zm_x/map.ipak", "map"} });
		check(utils::io::write_stream_atomically(target, [&](std::ostream& out)
		{
			out.write(zip.data(), 91);
			out.write(zip.data() + 91, static_cast<std::streamsize>(zip.size() - 91));
		}), "streamed archive");
		int calls = 0;
		const auto entries = utils::manifest_archive::stage_packages(target, dir / "stage", "zm_x", [&](float)
		{
			++calls;
			return true;
		});
		check(calls > 2 && entries.size() == 2 && utils::io::read_file(entries[0].staged) == payload
			&& utils::io::read_file(entries[1].staged) == "map", "multi-chunk extraction of shared mod/map archive");
	}

	void package_tests()
	{
		root = sandbox / "package";
		const auto base = root / "storage/t6";
		const auto mod = base / "mods/zm_x";
		const auto map = base / "usermaps/zm_x";
		const auto modfile = file("mod.ff", "master", true, "mod", "zm_x") + ","
			+ file("mod.json", "metadata", false, "mod", "zm_x");
		const auto mapfile = file("zm_x.ipak", "map", false, "usermap", "zm_x");
		catalog = utils::string::replace(list(project("box", modfile + "," + mapfile)), R"("archive":false)", R"("archive":true)");
		t5_catalog.clear();
		updates = R"({"installed":[],"unknown":[]})";
		config::info = {};
		config::info.wanted_tools.emplace();
		launcher::get()->online_ = true;
		tools::refresh_catalog();
		const auto files = api::parse(catalog, "t6").front()->files;
		check(files.size() == 3, "mod/map ZIP file definitions");
		const tools::manifest_install::plan plan{ {}, files };
		for (const auto& bad : { std::string("not a ZIP"),
			package_zip({ {"a/zm_x/mod.ff", "master"}, {"a/zm_x/mod.json", "metadata"}, {"b/zm_x/mod.ff", "master"}, {"b/zm_x/mod.json", "metadata"}, {"c/zm_x/zm_x.ipak", "map"} }),
			package_zip({ {"zm_x/mod.ff", "master"}, {"zm_x/mod.json", "metadata"}, {"zm_x/../escape.ff", "escape"}, {"zm_x/zm_x.ipak", "map"} }),
			package_zip({ {"zm_x/mod.ff", "master"}, {"zm_x/mod.json", "metadata"}, {"zm_x/bad:ads.ff", "ads"}, {"zm_x/zm_x.ipak", "map"} }),
			package_zip({ {"zm_x/mod.ff", "wrong"}, {"zm_x/mod.json", "metadata"}, {"zm_x/zm_x.ipak", "map"} }) })
		{
			download = bad;
			rejects([&] { tools::manifest_install::apply(plan, root, sandbox / "bad", true, progress, [] {}); });
			check(!fs::exists(base), "ambiguous, unsafe or unverifiable ZIP leaves installation unchanged");
		}
		download = package_zip({ {"English/mods/ZM_X/mod.ff", "master"}, {"English/mods/ZM_X/data/bonus.iwd", "extra"},
			{"English/mods/ZM_X/mod.json", "metadata"}, {"English/mods/ZM_X/inject.dll", "no"}, {"English/mods/ZM_X/keep.txt", "original"},
			{"Other/mods/zm_x/mod.ff", "other language"}, {"Other/mods/zm_x/other.ff", "other"},
			{"usermaps/zm_x/assets/zm_x.ipak", "map"}, {"usermaps/zm_x/sound.sabl", "sound"}, {"evil.gsc", "skip"} });
		const auto before = downloads;
		tools::set_wanted(*tools::get_tools("t6").at(0).def, true);
		check(downloads == before + 1 && utils::io::read_file(mod / "mod.ff") == "master"
			&& utils::io::read_file(mod / "data/bonus.iwd") == "extra" && utils::io::read_file(map / "assets/zm_x.ipak") == "map"
			&& fs::exists(map / "sound.sabl") && !fs::exists(mod / "other.ff") && fs::exists(mod / "inject.dll")
			&& !fs::exists(base / "raw"), "one download, separate selected package trees, no leaked files");
		tools::refresh_catalog();
		check(last_update_request.contains("storage/t6/mods/zm_x/mod.ff")
			&& last_update_request.contains("storage/t6/usermaps/zm_x/assets/zm_x.ipak")
			&& tools::get_tools("t6").at(0).installed_version == "1", "identify nested packages using local paths");
		const auto metadata = mod / "mod.json";
		const auto timestamp = fs::last_write_time(metadata);
		const auto original_hash = api::sha256(metadata);
		check(last_update_request.contains(original_hash), "package check sends original digest");
		tools::refresh_catalog();
		check(last_update_request.contains(original_hash) && tools::get_tools("t6").at(0).installed_version == "1",
			"unchanged package is still verified after a refresh");
		utils::io::write_file(metadata, "damaged!");
		fs::last_write_time(metadata, timestamp);
		tools::refresh_catalog();
		check(tools::get_tools("t6").at(0).can_repair() && !last_update_request.contains(original_hash)
			&& last_update_request.contains(api::sha256(metadata)), "fresh check detects same-size edit even with restored mtime");
		utils::io::write_file_atomically(metadata, "metadata");
		fs::last_write_time(metadata, timestamp);
		tools::refresh_catalog();
		check(last_update_request.contains(original_hash) && tools::get_tools("t6").at(0).installed_version == "1",
			"replacement with the same timestamp is checked");
		utils::io::write_file(mod / "mod.json", "damaged");
		utils::io::write_file(mod / "keep.txt", "edited before repair");
		fs::remove(map / "assets/zm_x.ipak");
		tools::refresh_catalog();
		check(tools::get_tools("t6").at(0).status == tools::state::repair_available, "missing ZIP payload is repairable");
		tools::set_wanted(*tools::get_tools("t6").at(0).def, true);
		check(fs::exists(map / "assets/zm_x.ipak") && downloads == before + 1
			&& utils::io::read_file(mod / "mod.json") == "metadata"
			&& utils::io::read_file(mod / "keep.txt") == "edited before repair", "repair reuses verified archive and restores only declared files");
		utils::io::write_file(mod / "keep.txt", "edited");
		utils::io::write_file(mod / "user.log", "log");
		fs::create_directories(mod / "personal");
		tools::set_wanted(*tools::get_tools("t6").at(0).def, false);
		check(!fs::exists(mod / "mod.ff") && !fs::exists(mod / "data/bonus.iwd") && !fs::exists(map / "assets/zm_x.ipak")
			&& !fs::exists(map / "sound.sabl") && utils::io::read_file(mod / "keep.txt") == "edited"
			&& fs::exists(mod / "user.log"), "uninstall only unchanged package assets");
		check(!fs::exists(map) && !fs::exists(mod / "data") && fs::is_directory(mod / "personal")
			&& fs::is_directory(base / "usermaps"), "prune only empty managed paths, keeping player folders and shared roots");
	}

	void package_io_tests()
	{
		root = sandbox / "package-io";
		config::info = {};
		config::info.wanted_tools.emplace();
		config::info.auto_patch_updates = false;
		launcher::get()->online_ = true;
		updates = R"({"installed":[],"unknown":[]})";
		t5_catalog.clear();

		// Count transferred bytes rather than asserting machine-dependent timings.
		constexpr size_t mib = 1024 * 1024;
		const auto reads = [](auto work)
		{
			IO_COUNTERS before{}, after{};
			check(GetProcessIoCounters(GetCurrentProcess(), &before) != 0, "read initial process counters");
			work();
			check(GetProcessIoCounters(GetCurrentProcess(), &after) != 0, "read final process counters");
			return after.ReadTransferCount - before.ReadTransferCount;
		};
		std::string mod(2 * mib, 'm');
		const std::string map(2 * mib, 'a');
		const auto package = [&](const std::string& version)
		{
			auto data = project("large", file("mod.ff", mod, true, "mod", "zm_io") + ","
				+ file("map.ipak", map, false, "usermap", "zm_io"), "", version);
			return utils::string::replace(data, R"("archive":false)", R"("archive":true)");
		};
		const auto zip = [&] { return package_zip({ {"mods/zm_io/mod.ff", mod}, {"usermaps/zm_io/map.ipak", map} }); };
		const auto script = project("independent", file("only.gsc", "tiny"));
		const auto original = package("io1");
		catalog = list(original + "," + script);
		download = zip();
		const auto click = [](size_t index, bool wanted) { tools::set_wanted(*tools::get_tools("t6").at(index).def, wanted); };
		const auto installed = [] { return tools::get_tools("t6").at(0).installed_version; };
		tools::refresh_catalog();
		check(reads([&] { click(0, true); }) < 10 * mib && installed() == "io1", "single archive read and installed-file check");
		// Invalidate the in-memory snapshot by switching to another install.
		const auto client = std::exchange(root, sandbox / "other-install");
		tools::refresh_catalog();
		root = client;
		check(reads([] { tools::prepare_launch(config::info, progress, "t6"); }) < mib,
			"cold shortcut leaves an independent current map out of the launch transaction");
		check(reads([] { tools::refresh_catalog(); }) < 6 * mib && installed() == "io1", "refresh reads installed map once");
		download = "tiny";
		check(reads([&] { click(1, true); }) < mib && installed() == "io1" && tools::get_tools("t6").at(1).installed,
			"independent script action leaves map untouched and preserves order");
		check(reads([] { tools::prepare_launch(config::info, progress, "t6"); }) < mib, "no map scan at Play after reconcile");
		const auto live = std::exchange(catalog, "{");
		tools::refresh_catalog();
		check(reads([] { tools::prepare_launch(config::info, progress, "t6"); }) < mib,
			"a failed catalog refresh does not force Play to rehash an unchanged map");
		catalog = live;
		tools::refresh_catalog();
		click(1, false);

		mod.front() = 'x';
		const auto next = package("io2");
		download = zip();
		catalog = list(next + "," + script);
		updates = R"({"installed":[)" + update_to(original, next, "") + "]}";
		config::info.auto_patch_updates = true;
		const auto valid = std::exchange(download, package_zip({ {"zm_io/mod.ff", "wrong release"} }));
		const auto attempts = downloads;
		tools::refresh_catalog();
		tools::queue_reconcile();
		tools::run_queued();
		check(downloads == attempts + 1 && installed() == "io1", "automatic checks skip a rejected archive");
		download = valid;
		const auto before = downloads;
		tools::refresh_catalog();
		check(downloads == before + 1 && installed() == "io1", "manual refresh retries one archive for mod and map");
		check(reads([] { tools::refresh_catalog(); }) < 6 * mib && downloads == before + 1,
			"repeated refresh does not fetch or unpack a prepared archive");
		check(reads([&] { click(0, true); }) < 12 * mib && downloads == before + 1 && installed() == "io2",
			"manual update reuses prefetch and checks unchanged members once");

		updates = R"({"installed":[],"unknown":[]})";
		const auto ff = root / "storage/t6/mods/zm_io/mod.ff";
		const auto first = api::parse(catalog, "t6").front()->files.front();
		const auto key = first.release + "\n" + first.url;
		const auto cached = sandbox / "b2-v2/files" / ("arc-" + api::sha256_bytes({ reinterpret_cast<const uint8_t*>(key.data()), key.size() }));
		check(fs::is_regular_file(cached) && utils::io::write_file(cached, "broken"), "damage prepared archive");
		utils::io::write_file(ff, "damaged");
		tools::refresh_catalog();
		click(0, true);
		check(downloads == before + 2 && installed() == "io2" && utils::io::read_file(ff) == mod,
			"reject a corrupt cached archive and retry exactly once");
		const auto with_map = config::info;
		check(reads([&] { click(0, false); }) < 6 * mib && !fs::exists(ff), "uninstall reads each managed file once");

		const auto archive = api::parse(catalog, "t6").front()->files;
		const auto warmed = downloads;
		tools::prepare_launch(with_map, progress, "t6");
		check(downloads == warmed && utils::io::read_file(ff) == mod,
			"offline Play restores the selected package from the release archive");
		const auto oversized = sandbox / "large-prefetch" / "files";
		reported_size = 256 * mib;
		transfer_aborted = false;
		tools::manifest_install::prefetch(archive, oversized, progress);
		check(!transfer_aborted && tools::manifest_install::prepared(archive.front(), oversized),
			"prepare archives above the old cache limit");
		const auto prepared = downloads;
		const auto manual = sandbox / "large-manual";
		tools::manifest_install::apply({ {}, archive }, manual, oversized, false, progress, [] {});
		reported_size = 0;
		check(downloads == prepared && utils::io::read_file(manual / archive.front().path) == mod,
			"large prepared package installs offline without another transfer");
	}

	void guarded_uninstall_test()
	{
		root = sandbox / "guarded";
		config::info = {};
		config::info.wanted_tools.emplace();
		launcher::get()->online_ = true;
		updates = R"({"installed":[],"unknown":[]})";
		const auto files = file("mod.ff", "original", true, "mod", "zm_guarded") + ","
			+ file("mod.json", "original", false, "mod", "zm_guarded");
		catalog = utils::string::replace(list(project("guarded", files)), R"("archive":false)", R"("archive":true)");
		download = package_zip({ {"zm_guarded/mod.ff", "original"}, {"zm_guarded/mod.json", "original"} });
		tools::refresh_catalog();
		tools::set_wanted(*tools::get_tools("t6").at(0).def, true);
		const auto folder = root / "storage/t6/mods/zm_guarded";
		const auto unchanged = folder / "mod.ff";
		const auto edited = folder / "mod.json";
		const auto open_writer = [](const fs::path& path)
		{
			return CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
				OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		};
		// A writer already has one file open when verification starts.
		auto writer = open_writer(edited);
		check(writer != INVALID_HANDLE_VALUE, "open package edit fixture");
		const auto cleanup = utils::finally([&]
		{
			on_post = {};
			if (writer != INVALID_HANDLE_VALUE) CloseHandle(writer);
		});
		bool blocked = false;
		on_post = [&](const std::string& body)
		{
			if (!body.contains("zm_guarded/mod.ff")) return;
			// The updater receives both checksums after the scan, before commit.
			const auto other = open_writer(unchanged);
			blocked = other == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION;
			if (other != INVALID_HANDLE_VALUE) CloseHandle(other);
			DWORD written = 0;
			WriteFile(writer, "modified", 8, &written, nullptr);
			CloseHandle(writer);
			writer = INVALID_HANDLE_VALUE;
		};
		tools::set_wanted(*tools::get_tools("t6").at(0).def, false);
		check(blocked && !fs::exists(unchanged), "locked package member verified and removed");
		check(utils::io::read_file(edited) == "modified", "recheck unlocked file and retain edit made after scan");
	}

	void progressive_check_test()
	{
		root = sandbox / "progressive";
		config::info = {};
		config::info.wanted_tools.emplace();
		launcher::get()->online_ = true;
		catalog = list(project("map", file("mod.ff", "payload", true, "mod", "zm_check")) + ","
			+ project("script", file("fast.gsc", "script")) + ","
			+ project("dependent", file("dependent.gsc", "extra"), "\"map\""));
		t5_catalog.clear();
		updates = R"({"installed":[],"unknown":[]})";
		check(utils::io::write_file(root / "storage/t6/mods/zm_check/mod.ff", "payload"), "write map fixture");
		check(utils::io::write_file(root / "storage/t6/raw/scripts/zm/fast.gsc", "script"), "write script fixture");

		std::promise<void> checking, release;
		auto started = checking.get_future();
		auto resume = release.get_future();
		bool saw_script = false;
		on_post = [&](const std::string& body)
		{
			if (!body.contains("zm_check/mod.ff"))
			{
				saw_script |= body.contains(api::sha256(root / "storage/t6/raw/scripts/zm/fast.gsc"));
				return;
			}
			checking.set_value();
			resume.wait_for(std::chrono::seconds(5));
		};
		auto refresh = std::async(std::launch::async, tools::refresh_catalog);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		bool early = false;
		if (started.wait_until(deadline) == std::future_status::ready)
		{
			while (std::chrono::steady_clock::now() < deadline)
			{
				const auto rows = tools::get_tools("t6");
				if (rows.size() == 3 && rows[0].def->id == "map" && rows[0].status == tools::state::loading
					&& rows[1].status == tools::state::ready && rows[1].installed
					&& rows[2].status == tools::state::loading)
				{
					tools::set_wanted(*rows[0].def, true);
					tools::set_wanted(*rows[2].def, true);
					const bool blocked = !foreground;
					tools::set_wanted(*rows[1].def, false);
					early = blocked && foreground && checking_patches;
					break;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
		}
		// Release the stalled transport on cancellation, as the real HTTP callback does.
		bool interrupted = false;
		on_interrupt = [&]
		{
			interrupted = true;
			release.set_value();
		};
		if (early) foreground(progress);
		else release.set_value();
		refresh.get();
		foreground = {};
		on_post = {};
		on_interrupt = {};
		check(saw_script && early, "script unlocks before map response while map dependencies wait");
		const auto rows = tools::get_tools("t6");
		check(rows.size() == 3 && rows.front().installed && std::ranges::all_of(rows,
			[](const auto& item) { return item.status == tools::state::ready; }), "map and dependent unlock after check");
		check(interrupted && !fs::exists(root / "storage/t6/raw/scripts/zm/fast.gsc")
			&& fs::exists(root / "storage/t6/mods/zm_check/mod.ff"), "early action supersedes stale check and removes only script");
	}

	void localized_package_tests()
	{
		root = sandbox / "localized";
		config::info = {};
		config::info.wanted_tools.emplace();
		launcher::get()->online_ = true;
		updates = R"({"installed":[],"unknown":[]})";
		t5_catalog.clear();
		const auto release = [](const std::string& version)
		{
			const auto variant = [&](const std::string& language)
			{
				return R"({"public_id":")" + language + R"(","name":")" + language + R"(","files":[)"
					+ file("mod.ff", language + version, false, "mod", "zm_test") + ","
					+ file("mod.iwd", "shared", false, "mod", "zm_test") + "]}";
			};
			auto data = project("localized", "", "", version);
			data.resize(data.size() - 2);
			return utils::string::replace(data, R"("archive":false)", R"("archive":true)")
				+ R"(,"variants":[)" + variant("en") + "," + variant("es") + "]}}";
		};
		const auto archive = [](const std::string& prefix, const std::string& bytes)
		{
			return package_zip({ {prefix + "mod.ff", bytes}, {prefix + "mod.iwd", "shared"},
				{prefix + "mod.json", bytes}, {prefix + "scriptdata/loadouts/a.loadout", bytes},
				{prefix + "scriptdata/loadouts/.example.loadout", "sample"}, {prefix + "scriptdata/loadouts/empty.loadout", ""},
				{prefix + "assets/unusual.customdata", bytes}, {prefix + "readme.txt", "same"},
				{prefix + "evil.CMD", "unsafe"}, {prefix + "evil.lnk", "unsafe"}, {prefix + "evil.dll", "unsafe"} });
		};
		const auto rows = [] { return tools::get_tools("t6"); };
		const auto mod = root / "storage/t6/mods/zm_test";
		const auto loadout = mod / "scriptdata/loadouts/a.loadout";
		const auto extra = mod / "assets/unusual.customdata";
		const auto json = mod / "mod.json";
		const auto ff = mod / "mod.ff";
		const auto iwd = mod / "mod.iwd";
		catalog = list(release("1"));
		utils::io::write_file(iwd, "shared");
		tools::refresh_catalog();
		check(rows().size() == 2 && !rows()[0].installed && !rows()[1].installed, "shared IWD identifies no language");
		const tools::manifest_install::plan plan{ {}, rows()[0].def->files };
		for (const auto& bad : {
			package_zip({ {"en/mod.ff", "en1"}, {"es/mod.iwd", "shared"} }),
			package_zip({ {"mod.ff", "en1"}, {"other/mod.ff", "en1"}, {"mod.iwd", "shared"} }),
			package_zip({ {"mod.ff", "en1"}, {"mod.iwd", "shared"}, {"../escape.txt", "oops"} }),
			package_zip({ {"mod.ff", "wrong"}, {"mod.iwd", "shared"} }) })
		{
			download = bad;
			rejects([&] { tools::manifest_install::apply(plan, root, sandbox / "bad-layout", true, progress, [] {}); });
			check(!fs::exists(ff), "ambiguous or unsafe archive root rejected");
		}
		download = archive("zm_test/", "en1");
		tools::set_wanted(*rows()[0].def, true);
		check(rows()[0].installed && !rows()[1].installed && utils::io::read_file(loadout) == "en1"
			&& utils::io::read_file(json) == "en1" && utils::io::read_file(extra) == "en1"
			&& utils::io::read_file(loadout.parent_path() / ".example.loadout") == "sample"
			&& fs::file_size(loadout.parent_path() / "empty.loadout") == 0
			&& utils::io::read_file(mod / "evil.CMD") == "unsafe" && utils::io::read_file(mod / "evil.lnk") == "unsafe"
			&& utils::io::read_file(mod / "evil.dll") == "unsafe", "full package data installed as shipped");
		utils::io::write_file(loadout, "player");
		download = archive("MyMod-1.0/", "es1");
		tools::set_wanted(*rows()[1].def, true);
		check(!rows()[0].installed && rows()[1].installed && utils::io::read_file(ff) == "es1"
			&& utils::io::read_file(json) == "es1" && utils::io::read_file(loadout) == "player"
			&& utils::io::read_file(extra) == "es1", "switch language with shared IWD and renamed wrapper");
		const auto guessed = [](const std::string& version)
		{
			return R"({"installed":[{"status":"up_to_date","variant":"en","project":)" + version
				+ R"(,"latest":)" + version + R"(,"remove":[]}],"unknown":[]})";
		};
		updates = guessed(release("1"));
		utils::io::write_file(ff, "damaged");
		tools::refresh_catalog();
		check(!rows()[0].installed && !rows()[1].installed && rows()[1].can_repair()
			&& !rows()[0].can_repair(), "damaged FF allows explicit profile repair without claiming a language");
		check(tools::reconcile(config::info, true, progress).empty() && utils::io::read_file(ff) == "damaged",
			"no automatic repair from a shared file");
		tools::set_wanted(*rows()[1].def, true);
		check(utils::io::read_file(ff) == "es1" && rows()[1].installed, "restore selected language from profile");
		fs::remove(extra);
		fs::remove(iwd);
		updates = R"({"installed":[{"status":"up_to_date","variant":"es","project":)" + release("1")
			+ R"(,"latest":)" + release("1") + R"(,"remove":[]}],"unknown":[]})";
		tools::refresh_catalog();
		check(!rows()[0].installed && rows()[1].can_repair(), "updater identifies a damaged language");
		download = archive("", "es1");
		tools::set_wanted(*rows()[1].def, true);
		check(fs::exists(iwd) && fs::exists(extra) && utils::io::read_file(loadout) == "player", "repair preserves edits");
		catalog = list(release("2"));
		updates = R"({"installed":[)" + update_to(release("1"), release("2"), "", "es") + "]}";
		download = archive("", "es2");
		tools::refresh_catalog();
		check(rows()[1].outdated() && !rows()[0].installed, "updater identifies the old language");
		tools::set_wanted(*rows()[1].def, true);
		check(utils::io::read_file(json) == "es2" && utils::io::read_file(ff) == "es2"
			&& utils::io::read_file(loadout) == "player", "update from archive root preserves edits");
		updates = R"({"installed":[],"unknown":[]})";
		tools::set_wanted(*rows()[1].def, false);
		check(!fs::exists(ff) && !fs::exists(extra) && !fs::exists(json) && fs::exists(loadout), "only remove managed defaults");

		utils::io::write_file(ff, "es1");
		utils::io::write_file(iwd, "shared");
		utils::io::write_file(json, "manual");
		utils::io::write_file(mod / "readme.txt", "same");
		updates = R"({"installed":[)" + update_to(release("1"), release("2"), "", "es") + "]}";
		tools::refresh_catalog();
		tools::set_wanted(*rows()[1].def, true);
		check(utils::io::read_file(ff) == "es2" && utils::io::read_file(json) == "manual" && fs::exists(extra),
			"first update preserves manual defaults");
		updates = R"({"installed":[],"unknown":[]})";
		tools::set_wanted(*rows()[1].def, false);
		check(fs::exists(json) && fs::exists(mod / "readme.txt") && !fs::exists(extra) && fs::exists(loadout),
			"never adopt identical or changed pre-existing extras");

		utils::io::write_file(iwd, "shared");
		utils::io::write_file(ff, "unknown");
		updates = guessed(release("2"));
		tools::refresh_catalog();
		check(!rows()[0].installed && !rows()[1].installed && rows()[0].can_repair() && rows()[1].can_repair(),
			"shared bytes without a selected language require an explicit choice");
		check(tools::reconcile(config::info, true, progress).empty() && utils::io::read_file(ff) == "unknown",
			"no automatic repair of an ambiguous manual install");
		tools::set_wanted(*rows()[1].def, true);
		check(rows()[1].installed && !rows()[0].installed && !rows()[0].can_repair()
			&& utils::io::read_file(ff) == "es2" && utils::io::read_file(json) == "manual",
			"manual repair uses chosen variant and preserves extras");
	}

	void archive_format_tests()
	{
		// Each fixture contains mods/zm_x/mod.ff with the bytes "master".
		// TGZ and TAR.GZ are two names for the same wire format.
		const auto mod = file("mod.ff", "master", true, "mod", "zm_x");
		const auto loose = file("fixture.gsc", "master", false);
		for (const std::string ext : { "zip", "7z", "rar", "tar", "tar.gz", "tgz" })
		{
			const auto folder = sandbox / ("archive-" + ext);
			auto json = utils::string::replace(list(project("box", mod + "," + loose)), R"("archive":false)", R"("archive":true)");
			json = utils::string::replace(json, "example.org/package", "example.org/package." + ext);
			const auto files = api::parse(json, "t6").front()->files;
			download = utils::io::read_file("tests/fixtures/mod." + (ext == "tgz" ? "tar.gz" : ext));
			const auto before = downloads;
			tools::manifest_install::apply({ {}, files }, folder, folder / "cache", true, progress, [] {});
			check(downloads == before + 1 && files.size() == 2 && api::matches(folder / files[0].path, files[0])
				&& api::matches(folder / files[1].path, files[1]), "package and loose payload from one archive");
			const tools::manifest_install::plan remove{ files };
			rejects([&] { tools::manifest_install::apply(remove, folder, folder / "cache", false, progress,
				[] { throw std::runtime_error("metadata write failed"); }); });
			check(api::matches(folder / files[0].path, files[0]), "failed uninstall restores package files");
			tools::manifest_install::apply(remove, folder, folder / "cache", false, progress, [] {});
			check(!fs::exists(folder / files[0].package) && fs::is_directory(folder / files[0].package.parent_path())
				&& fs::is_directory(folder / files[1].path.parent_path()), "remove empty mod folder but keep mods and loose script folders");
		}
	}

	void script_to_mod_tests()
	{
		const auto old_file = file("original.gsc", "untracked-v1");
		const auto next = utils::string::replace(project("successor", file("mod.ff", "mod-v2", true, "mod", "zm_upgrade"), "", "2"),
			R"("archive":false)", R"("archive":true)");
		catalog = list(next);
		t5_catalog.clear();
		launcher::get()->online_ = true;
		launcher::get()->headless_ = false;
		for (bool automatic : { false, true })
		{
			// Cover both an in-place release and a replacement with a new project ID.
			const auto old = project(automatic ? "old" : "successor", old_file);
			root = sandbox / (automatic ? "auto-convert" : "manual-convert");
			config::info = {};
			config::info.wanted_tools.emplace();
			config::info.auto_patch_updates = automatic;
			const auto raw = root / "storage/t6/raw/scripts/zm";
			const auto script = raw / "nested/renamed.GSC";
			const auto duplicate = root / "storage/t6/scripts/zm/copied.gsc";
			if (automatic) utils::io::write_file(duplicate, "untracked-v1");
			const auto other = raw / "other.gsc";
			const auto mod = root / "storage/t6/mods/zm_upgrade/mod.ff";
			utils::io::write_file(script, "untracked-v1");
			utils::io::write_file(other, "unrelated");
			updates = R"({"installed":[)" + update_to(old, next, old_file) + "]}";
			const auto archive = package_zip({ {"mods/zm_upgrade/mod.ff", "mod-v2"} });
			download = automatic ? archive : "broken";
			tools::refresh_catalog();
			const auto row = [] { return tools::get_tools("t6").at(0); };
			check(last_update_request.contains(api::sha256(script)) && !last_update_request.contains("renamed")
				&& row().installed_version == "1" && row().outdated() && tools::has_patch_update("t6")
				&& fs::exists(script) && !fs::exists(mod), "untracked GSC warns even when its successor is an optional mod");
			if (automatic)
			{
				const auto requests = gets.load() + posts + downloads;
				tools::prepare_launch(config::info, progress, "t6");
				check(requests == gets.load() + posts + downloads, "converted package is prepared before Play");
			}
			else
			{
				tools::set_wanted(*row().def, true);
				check(fs::exists(script) && !fs::exists(mod), "bad archive preserves untracked script");
				download = archive;
				utils::io::write_file(script, "edited-since-scan");
				tools::set_wanted(*row().def, true);
				check(utils::io::read_file(script) == "edited-since-scan" && !fs::exists(mod),
					"stale update does not replace a changed script or leave two tools installed");
				utils::io::write_file(script, "untracked-v1");
				tools::refresh_catalog();
				tools::set_wanted(*row().def, true);
			}
			check(!fs::exists(script) && !fs::exists(duplicate) && utils::io::read_file(other) == "unrelated" && utils::io::read_file(mod) == "mod-v2"
				&& row().installed_version == "2" && !tools::has_patch_update("t6"), "remove only verified predecessors with the new mod");
			const auto key = utils::string::to_lower(utils::io::path_to_utf8(fs::weakly_canonical(root)));
			const auto id = utils::crc32::from_data(key.data(), key.size());
			const auto cache = sandbox / "b2-v2";
			check(!fs::exists(cache / std::format("installed-{:08x}.json", id)), "no installation database for mods");
			const auto metadata = cache / std::format("catalog-metadata-{:08x}.json", id);
			check(!utils::io::read_file(metadata).contains("mod.ff"), "listed archive members require no local record");
			utils::io::write_file(metadata, "{");
			updates = R"({"installed":[]})";
			tools::refresh_catalog();
			check(row().installed_version == "2" && !row().outdated(), "fresh scan recognizes the converted mod even with broken metadata");
			tools::prepare_launch(config::info, progress, "t6");
			check(fs::exists(mod), "second Play keeps the converted mod");
			fs::remove(mod);
			tools::refresh_catalog();
			check(!row().installed && row().installed_version.empty(), "a missing mod is never inferred from past updates");
		}
		launcher::get()->headless_ = true;
	}

	void legacy_script_tests()
	{
		root = sandbox / "legacy-script";
		for (const std::string game : { "t4", "t5" })
		{
			const auto tree = root / "storage" / game / "scripts";
			utils::io::write_file(tree / "sp/nested/game.Gsc", "sp");
			utils::io::write_file(tree / "zm/other.gsc", "zm");
			utils::io::write_file(tree / "sp/menu.lua", "lua");
			std::vector<fs::path> scanned;
			check(quarantine::scan(root, game, api::script_tree::legacy, progress,
				[&](const auto& script) { scanned.push_back(script); }) && scanned.size() == 1
				&& scanned.front() == tree / "sp/nested/game.Gsc", "T4 and T5 scan only the old SP GSC tree");
		}
		root = sandbox / "legacy-t6";
		const auto base = root / "storage/t6";
		const auto legacy = base / "scripts/zm";
		const auto path = legacy / "t6ee.gsc";
		const auto renamed = legacy / "nested/renamed.GSC";
		const auto current = base / "raw/scripts/zm/t6ee.gsc";
		const auto old = project("timer", file("t6ee.gsc", "legacy-old"));
		const auto next = project("timer", file("t6ee.gsc", "legacy-new"), "", "2");
		config::info = {};
		config::info.auto_patch_updates = false;
		t5_catalog.clear();
		launcher::get()->online_ = true;
		catalog = list(next);
		updates = R"({"installed":[)" + update_to(old, next, "") + "]}";
		check(utils::io::write_file(path, "legacy-old") && utils::io::write_file(renamed, "legacy-old")
			&& tools::migrate_selection(config::info), "legacy migration fixture");
		tools::refresh_catalog();
		const auto row = tools::get_tools("t6").at(0);
		check(row.installed && row.wanted && row.installed_version == "1" && row.status == tools::state::update_available
			&& last_update_request.contains(api::sha256(path)) && !last_update_request.contains("renamed"), "legacy update detection");
		download = "corrupt";
		check(!tools::reconcile(config::info, true, progress, "t6").empty() && fs::exists(path)
			&& fs::exists(renamed) && !fs::exists(current), "bad update preserves old copies");
		download = "legacy-new";
		check(tools::reconcile(config::info, true, progress, "t6").empty() && !fs::exists(path) && !fs::exists(renamed)
			&& utils::io::read_file(current) == download, "update moves verified scripts to raw only");
		utils::io::write_file(path, "legacy-old");
		tools::refresh_catalog();
		check(tools::get_tools("t6").at(0).outdated() && tools::reconcile(config::info, true, progress, "t6").empty()
			&& !fs::exists(path) && fs::exists(current), "current raw and stale old copy");
		updates = R"({"installed":[],"unknown":[]})";
		fs::rename(current, renamed);
		utils::io::write_file(path, "user edits");
		tools::refresh_catalog();
		check(tools::get_tools("t6").at(0).installed_version == "2" && !fs::exists(current), "legacy-only current version");
		tools::set_wanted(*tools::get_tools("t6").at(0).def, false);
		check(!fs::exists(renamed) && utils::io::read_file(path) == "user edits", "legacy uninstall preserves unrelated bytes");
		const auto edited = legacy / "nested/t6ee.gsc";
		fs::rename(path, edited);
		tools::refresh_catalog();
		check(!tools::get_tools("t6").at(0).installed, "no filename-only match in arbitrary subfolders");
		tools::set_wanted(*tools::get_tools("t6").at(0).def, true);
		check(utils::io::read_file(current) == download && utils::io::read_file(edited) == "user edits"
			&& !fs::exists(renamed), "fresh install uses raw only");
		utils::io::write_file(renamed, "legacy-old");
		updates = R"({"installed":[)" + update_to(old, next, "") + "]}";
		tools::refresh_catalog();
		tools::set_wanted(*tools::get_tools("t6").at(0).def, false);
		check(!fs::exists(renamed) && !fs::exists(current) && utils::io::read_file(edited) == "user edits",
			"uninstall removes both current and outdated copies");
	}

	void legacy_repair_tests()
	{
		root = sandbox / "legacy-repair";
		config::info = {};
		config::info.wanted_tools.emplace();
		const auto old = root / "storage/t6/scripts/zm/Example.GSC";
		const auto target = root / "storage/t6/raw/scripts/zm/example.gsc";
		const auto duplicate = old.parent_path() / "nested/copy.gsc";
		const auto backup = root / "repair-backups";
		const auto row = [] { return tools::get_tools("t6").at(0); };
		catalog = list(project("repair", file("example.gsc", "valid-legacy")));
		updates = R"({"installed":[],"unknown":[]})";
		utils::io::write_file(old, "valid-legacy");
		utils::io::write_file(duplicate, "valid-legacy");
		tools::refresh_catalog();
		check(row().can_repair() && !row().wanted && row().installed_version == "1"
			&& !row().outdated() && !fs::exists(target), "repair offered on unmanaged verified legacy scripts");
		const auto before = downloads;
		launcher::get()->online_ = false;
		tools::set_wanted(*row().def, true);
		check(downloads == before && utils::io::read_file(target) == "valid-legacy" && !fs::exists(old)
			&& !fs::exists(duplicate) && !fs::exists(backup) && row().status == tools::state::ready,
			"verified legacy scripts relocate offline without a download");
		launcher::get()->online_ = true;
		utils::io::write_file(old, "valid-legacy");
		tools::refresh_catalog();
		check(row().can_repair() && fs::exists(old), "duplicate at the old location can be repaired");
		tools::set_wanted(*row().def, true);
		check(downloads == before && !fs::exists(old) && fs::exists(target) && !row().can_repair(), "duplicate cleanup");
		tools::set_wanted(*row().def, false);
		catalog = list(project("repair", file("example.gsc", "replacement")));
		utils::io::write_file(old, "damaged");
		utils::io::write_file(duplicate, "unrelated");
		tools::refresh_catalog();
		check(row().can_repair() && row().installed_version.empty() && !row().wanted, "repair damaged legacy file");
		download = "bad";
		tools::set_wanted(*row().def, true);
		check(utils::io::read_file(old) == "damaged" && !fs::exists(target) && !fs::exists(backup),
			"failed repair leaves damaged original in place");
		download = "replacement";
		check(tools::reconcile(config::info, true, progress).empty() && row().can_repair() && !fs::exists(target),
			"reconcile cannot silently repair unknown legacy bytes");
		tools::set_wanted(*row().def, true);
		check(utils::io::read_file(target) == download && !fs::exists(old) && utils::io::read_file(duplicate) == "unrelated"
			&& row().status == tools::state::ready && utils::io::read_file(fs::directory_iterator(backup)->path()
				/ old.lexically_relative(root)) == "damaged", "explicit repair backs up damaged legacy file and installs under raw");

		// Force the inventory commit to fail after both moves, then verify rollback.
		const auto rollback = sandbox / "repair-rollback";
		const auto relative = old.lexically_relative(root);
		utils::io::write_file(rollback / relative, "original");
		tools::manifest_install::plan plan{ {}, row().def->files };
		plan.preserve.push_back({ relative, {}, {}, api::sha256(rollback / relative) });
		bool commit_attempted = false;
		rejects([&] { tools::manifest_install::apply(plan, rollback, sandbox / "repair-cache", true, progress, [&]
		{
			commit_attempted = true;
			throw std::runtime_error("inventory write failed");
		}); });
		check(commit_attempted && utils::io::read_file(rollback / relative) == "original"
			&& !fs::exists(rollback / target.lexically_relative(root)), "failed repair commit restores legacy original");
		utils::io::write_file(rollback / relative, "edited after scan");
		rejects([&] { tools::manifest_install::apply(plan, rollback, sandbox / "repair-cache", true, progress, [] {}); });
		check(utils::io::read_file(rollback / relative) == "edited after scan"
			&& !fs::exists(rollback / target.lexically_relative(root)), "repair cannot move a file edited after scanning");
	}

	void duplicate_package_name_and_asset_type_tests()
	{
		// Parser: allow duplicate package/name for packaged archives, keep rejecting direct duplicates and wrong loose types.
		const auto direct_dup = project("direct", file("README.md", "a", true, "mod", "zm_dup") + ","
			+ file("README.md", "b", true, "mod", "zm_dup"));
		check(api::parse(list(direct_dup), "t6").front()->unavailable.has_value(),
			"direct non-archive mod rejects duplicate package/name");
		const auto archive_dup = utils::string::replace(direct_dup, R"("archive":false)", R"("archive":true)");
		const auto parsed_dup = api::parse(list(archive_dup), "t6").front();
		check(!parsed_dup->unavailable && parsed_dup->files.size() == 2,
			"packaged archive allows duplicate package/name with different contents");
		const auto archive_same = utils::string::replace(project("same",
			file("README.md", "same", true, "mod", "zm_dup") + ","
			+ file("README.md", "same", true, "mod", "zm_dup")), R"("archive":false)", R"("archive":true)");
		const auto parsed_same = api::parse(list(archive_same), "t6").front();
		check(!parsed_same->unavailable && parsed_same->files.size() == 2,
			"packaged archive preserves multiplicity for identical duplicate-name files");
		check(api::parse(list(project("badgsc", file("run.bat", "echo", true, "gsc"))), "t6").front()->unavailable.has_value()
			&& api::parse(list(project("badmap", file("run.bat", "echo", true, "map_gsc", "zm_tomb"))), "t6").front()->unavailable.has_value()
			&& api::parse(list(project("badplug", file("run.bat", "echo", true, "plugin"))), "t6").front()->unavailable.has_value(),
			"loose gsc, map_gsc and plugin still enforce file extensions");

		root = sandbox / "dup-package";
		config::info = {};
		config::info.wanted_tools.emplace();
		launcher::get()->online_ = true;
		updates = R"({"installed":[],"unknown":[]})";
		catalog = list("");

		const auto t5_mod = [](const std::string& id, const std::string& files, const std::string& version = "1")
		{
			auto data = utils::string::replace(project(id, files, "", version), R"("games":["t6"])", R"("games":["t5"])");
			return utils::string::replace(data, R"("archive":false)", R"("archive":true)");
		};
		const auto rows = [] { return tools::get_tools("t5"); };

		// 1. Two listed files with the same name and different contents in different folders.
		const auto mod_dir = root / "storage/t5/mods/Strat_Tester";
		const auto ff_v1 = file("mod.ff", "ff-v1", true, "mod", "Strat_Tester");
		const auto gsc_root = file("_zombiemode.gsc", "gsc-root", true, "mod", "Strat_Tester");
		const auto gsc_sub = file("_zombiemode.gsc", "gsc-sub", true, "mod", "Strat_Tester");
		const auto readme_root = file("README.md", "readme-root-v1", true, "mod", "Strat_Tester");
		const auto readme_sub = file("README.md", "readme-sub-v1", true, "mod", "Strat_Tester");
		const auto v1 = t5_mod("strat", ff_v1 + "," + gsc_root + "," + gsc_sub + "," + readme_root + "," + readme_sub, "1");
		t5_catalog = list(v1);
		tools::refresh_catalog();
		download = package_zip({
			{"Strat_Tester/mod.ff", "ff-v1"},
			{"Strat_Tester/maps/_zombiemode.gsc", "gsc-root"},
			{"Strat_Tester/Strat_Tester_common_zombie_patch/maps/_zombiemode.gsc", "gsc-sub"},
			{"Strat_Tester/README.md", "readme-root-v1"},
			{"Strat_Tester/docs/README.md", "readme-sub-v1"}
		});
		tools::set_wanted(*rows().at(0).def, true);
		check(rows()[0].installed && rows()[0].status == tools::state::ready
			&& utils::io::read_file(mod_dir / "mod.ff") == "ff-v1"
			&& utils::io::read_file(mod_dir / "maps/_zombiemode.gsc") == "gsc-root"
			&& utils::io::read_file(mod_dir / "Strat_Tester_common_zombie_patch/maps/_zombiemode.gsc") == "gsc-sub"
			&& utils::io::read_file(mod_dir / "README.md") == "readme-root-v1"
			&& utils::io::read_file(mod_dir / "docs/README.md") == "readme-sub-v1",
			"install duplicate-name files with different contents to their real paths");

		// Edit one nested duplicate-name file -> repair restores only that copy.
		utils::io::write_file(mod_dir / "docs/README.md", "edited-sub");
		tools::refresh_catalog();
		check(rows()[0].installed && rows()[0].status == tools::state::repair_available && rows()[0].can_repair(),
			"editing one duplicate-name file makes package incomplete");
		tools::set_wanted(*rows()[0].def, true);
		check(rows()[0].installed && rows()[0].status == tools::state::ready
			&& utils::io::read_file(mod_dir / "README.md") == "readme-root-v1"
			&& utils::io::read_file(mod_dir / "docs/README.md") == "readme-sub-v1",
			"repair restores edited nested duplicate-name file at its real path");

		// Update: replace root README, remove docs/README, keep both _zombiemode.gsc.
		const auto readme_root_v2 = file("README.md", "readme-root-v2", true, "mod", "Strat_Tester");
		const auto v2 = t5_mod("strat", ff_v1 + "," + gsc_root + "," + gsc_sub + "," + readme_root_v2, "2");
		t5_catalog = list(v2);
		updates = R"({"installed":[)" + update_to(v1, v2, readme_sub) + R"(],"unknown":[]})";
		tools::refresh_catalog();
		check(rows()[0].installed && rows()[0].outdated(), "update check recognizes duplicate-name package");
		download = package_zip({
			{"Strat_Tester/mod.ff", "ff-v1"},
			{"Strat_Tester/maps/_zombiemode.gsc", "gsc-root"},
			{"Strat_Tester/Strat_Tester_common_zombie_patch/maps/_zombiemode.gsc", "gsc-sub"},
			{"Strat_Tester/README.md", "readme-root-v2"}
		});
		tools::set_wanted(*rows()[0].def, true);
		updates = R"({"installed":[],"unknown":[]})";
		tools::refresh_catalog();
		check(rows()[0].installed && rows()[0].status == tools::state::ready
			&& utils::io::read_file(mod_dir / "README.md") == "readme-root-v2"
			&& !fs::exists(mod_dir / "docs/README.md") && !fs::exists(mod_dir / "docs")
			&& utils::io::read_file(mod_dir / "maps/_zombiemode.gsc") == "gsc-root"
			&& utils::io::read_file(mod_dir / "Strat_Tester_common_zombie_patch/maps/_zombiemode.gsc") == "gsc-sub",
			"update replaces changed duplicate-name file and removes retired copy");

		// Uninstall removes all remaining listed copies and prunes empty folders.
		tools::set_wanted(*rows()[0].def, false);
		check(!fs::exists(mod_dir), "uninstall removes duplicate-name files and prunes package folder");

		// 2. Two listed files with the same name and same contents.
		const auto same_gsc = file("_zombiemode.gsc", "same-gsc", true, "mod", "Same_Mod");
		const auto same_mod_dir = root / "storage/t5/mods/Same_Mod";
		t5_catalog = list(t5_mod("same_mod", same_gsc + "," + same_gsc, "1"));
		tools::refresh_catalog();
		download = package_zip({
			{"Same_Mod/maps/_zombiemode.gsc", "same-gsc"},
			{"Same_Mod/patch/maps/_zombiemode.gsc", "same-gsc"}
		});
		tools::set_wanted(*rows().at(0).def, true);
		check(rows()[0].installed && rows()[0].status == tools::state::ready
			&& utils::io::read_file(same_mod_dir / "maps/_zombiemode.gsc") == "same-gsc"
			&& utils::io::read_file(same_mod_dir / "patch/maps/_zombiemode.gsc") == "same-gsc",
			"install both identical-content copies from one archive");
		fs::remove(same_mod_dir / "patch/maps/_zombiemode.gsc");
		tools::refresh_catalog();
		check(rows()[0].installed && rows()[0].status == tools::state::repair_available && rows()[0].can_repair(),
			"missing one of two identical-content copies marks package incomplete and offers repair");
		tools::set_wanted(*rows()[0].def, true);
		check(rows()[0].installed && rows()[0].status == tools::state::ready
			&& utils::io::read_file(same_mod_dir / "patch/maps/_zombiemode.gsc") == "same-gsc",
			"repair restores missing identical-content copy");
		tools::set_wanted(*rows()[0].def, false);
		check(!fs::exists(same_mod_dir), "uninstall removes both identical-content copies");

		// 3. One listed copy + one unlisted config copy + one unlisted empty copy with the same name.
		const auto cfg_listed = file("config.cfg", "listed-cfg", true, "mod", "Cfg_Mod");
		const auto cfg_dir = root / "storage/t5/mods/Cfg_Mod";
		t5_catalog = list(t5_mod("cfg_mod", cfg_listed, "1"));
		tools::refresh_catalog();
		download = package_zip({
			{"Cfg_Mod/config.cfg", "default-cfg"},
			{"Cfg_Mod/sub/config.cfg", "listed-cfg"},
			{"Cfg_Mod/empty/config.cfg", ""}
		});
		tools::set_wanted(*rows().at(0).def, true);
		check(rows()[0].installed && rows()[0].status == tools::state::ready
			&& utils::io::read_file(cfg_dir / "config.cfg") == "default-cfg"
			&& utils::io::read_file(cfg_dir / "sub/config.cfg") == "listed-cfg"
			&& fs::file_size(cfg_dir / "empty/config.cfg") == 0,
			"listed copy matched by checksum while unlisted and empty copies install as supplemental");
		utils::io::write_file(cfg_dir / "config.cfg", "player-cfg");
		tools::refresh_catalog();
		check(rows()[0].installed && rows()[0].status == tools::state::ready,
			"editing unlisted copy with same name does not mark package incomplete");
		utils::io::write_file(cfg_dir / "sub/config.cfg", "broken-listed");
		tools::refresh_catalog();
		check(rows()[0].status == tools::state::repair_available && rows()[0].can_repair(),
			"editing listed copy offers repair even when unlisted copy exists at root");
		tools::set_wanted(*rows()[0].def, true);
		check(rows()[0].installed && rows()[0].status == tools::state::ready
			&& utils::io::read_file(cfg_dir / "sub/config.cfg") == "listed-cfg"
			&& utils::io::read_file(cfg_dir / "config.cfg") == "player-cfg",
			"repair restores listed copy and protects player edits to unlisted same-name copy");
		tools::set_wanted(*rows()[0].def, false);
		check(!fs::exists(cfg_dir / "sub/config.cfg") && !fs::exists(cfg_dir / "empty/config.cfg")
			&& utils::io::read_file(cfg_dir / "config.cfg") == "player-cfg",
			"uninstall removes listed and unchanged empty copies while preserving edited unlisted copy");

		// 4. Mod with listed and unlisted .bat files (T5 Strat Tester v2.4 shape).
		const auto bat_dir = root / "storage/t5/mods/Strat_24";
		const auto bat_mod = t5_mod("strat24",
			file("mod.ff", "ff-24", true, "mod", "Strat_24") + ","
			+ file("mod.json", "{\"name\":\"Strat\"}", true, "mod", "Strat_24") + ","
			+ file("start.bat", "@echo off\r\n", true, "mod", "Strat_24"), "2.4");
		t5_catalog = list(bat_mod);
		tools::refresh_catalog();
		// Path escape is still refused even for .bat files.
		const tools::manifest_install::plan escape_plan{ {}, rows().at(0).def->files };
		download = package_zip({
			{"mod.ff", "ff-24"},
			{"mod.json", "{\"name\":\"Strat\"}"},
			{"start.bat", "@echo off\r\n"},
			{"../escape.bat", "nope"}
		});
		rejects([&] { tools::manifest_install::apply(escape_plan, root, sandbox / "bat-escape", true, progress, [] {}); });
		check(!fs::exists(bat_dir / "start.bat") && !fs::exists(bat_dir.parent_path() / "escape.bat"),
			"path escape outside package folder is still refused");

		download = package_zip({
			{"Strat_24/mod.ff", "ff-24"},
			{"Strat_24/mod.json", "{\"name\":\"Strat\"}"},
			{"Strat_24/start.bat", "@echo off\r\n"},
			{"Strat_24/helper.bat", "echo helper\r\n"}
		});
		tools::set_wanted(*rows().at(0).def, true);
		check(rows()[0].installed && rows()[0].status == tools::state::ready
			&& utils::io::read_file(bat_dir / "mod.ff") == "ff-24"
			&& utils::io::read_file(bat_dir / "mod.json") == "{\"name\":\"Strat\"}"
			&& utils::io::read_file(bat_dir / "start.bat") == "@echo off\r\n"
			&& utils::io::read_file(bat_dir / "helper.bat") == "echo helper\r\n",
			"mod installs listed and unlisted .bat files as shipped");
		utils::io::write_file(bat_dir / "helper.bat", "echo custom\r\n");
		fs::remove(bat_dir / "start.bat");
		tools::refresh_catalog();
		check(rows()[0].installed && rows()[0].status == tools::state::repair_available && rows()[0].can_repair(),
			"missing listed .bat marks mod incomplete and offers repair");
		tools::set_wanted(*rows()[0].def, true);
		check(rows()[0].installed && rows()[0].status == tools::state::ready
			&& utils::io::read_file(bat_dir / "start.bat") == "@echo off\r\n"
			&& utils::io::read_file(bat_dir / "helper.bat") == "echo custom\r\n",
			"repair restores missing listed .bat and preserves edited unlisted .bat");
		tools::set_wanted(*rows()[0].def, false);
		check(!fs::exists(bat_dir / "mod.ff") && !fs::exists(bat_dir / "mod.json") && !fs::exists(bat_dir / "start.bat")
			&& utils::io::read_file(bat_dir / "helper.bat") == "echo custom\r\n",
			"uninstall removes listed .bat and preserves edited unlisted .bat");
		t5_catalog.clear();
	}

	void map_gsc_tests()
	{
		root = sandbox / "map-gsc";
		config::info = {};
		config::info.wanted_tools.emplace();
		config::info.auto_patch_updates = false;
		t5_catalog.clear();
		launcher::get()->online_ = true;

		const auto scripts = root / "storage/t6/raw/scripts/zm";
		const auto misplaced = scripts / "o-prac-menu.gsc";
		const auto target = scripts / "zm_tomb/o-prac-menu.gsc";
		const auto sibling = scripts / "zm_tomb/other.gsc";
		const auto row = [] { return tools::get_tools("t6").at(0); };

		// Misplaced copy in scripts/zm/ with matching checksum and up_to_date response triggers repair.
		catalog = list(project("prac", file("o-prac-menu.gsc", "prac-v1", true, "map_gsc", "zm_tomb")));
		updates = R"({"installed":[],"unknown":[]})";
		utils::io::write_file(misplaced, "prac-v1");
		tools::refresh_catalog();
		check(row().installed && row().can_repair() && row().installed_version == "1"
			&& !row().outdated() && !fs::exists(target),
			"misplaced map_gsc in scripts/zm offers repair");

		const auto before = downloads;
		launcher::get()->online_ = false;
		tools::set_wanted(*row().def, true);
		check(downloads == before && !fs::exists(misplaced)
			&& utils::io::read_file(target) == "prac-v1"
			&& row().status == tools::state::ready && row().installed && !row().can_repair(),
			"repair relocates misplaced map_gsc into map folder offline and removes scripts/zm copy");

		// Duplicate misplaced copy alongside the correct map folder copy also offers repair.
		launcher::get()->online_ = true;
		utils::io::write_file(misplaced, "prac-v1");
		tools::refresh_catalog();
		check(row().can_repair() && fs::exists(misplaced) && fs::exists(target),
			"duplicate misplaced map_gsc offers repair");
		tools::set_wanted(*row().def, true);
		check(downloads == before && !fs::exists(misplaced)
			&& utils::io::read_file(target) == "prac-v1" && !row().can_repair(),
			"repair removes duplicate misplaced map_gsc");

		// Uninstall removes only the map_gsc file and preserves the map folder and sibling scripts.
		utils::io::write_file(sibling, "keep-sibling");
		tools::set_wanted(*row().def, false);
		check(!fs::exists(target) && fs::is_directory(target.parent_path())
			&& utils::io::read_file(sibling) == "keep-sibling",
			"map_gsc uninstall preserves map folder and other scripts");

		// Installing from an archive extracts only the listed file by checksum into the map folder.
		catalog = utils::string::replace(catalog, R"("archive":false)", R"("archive":true)");
		download = package_zip({ { "nested/renamed.gsc", "prac-v1" }, { "nested/extra.txt", "ignore" } });
		tools::set_wanted(*row().def, true);
		check(utils::io::read_file(target) == "prac-v1"
			&& !fs::exists(target.parent_path() / "extra.txt")
			&& utils::io::read_file(sibling) == "keep-sibling",
			"map_gsc archive install extracts only matched script into map folder");

		// Quarantine exempts catalog-offered map_gsc files.
		client_manifest = std::make_shared<const updater::pluto::verified_install>(root, updater::pluto_cdn_info{ "test", 5371, "", {} });
		fs::remove(sibling);
		const auto target_crc = utils::crc32::to_readable_string(utils::crc32::from_data("prac-v1", 7));
		const auto target_sha = api::sha256(target);
		const api::checksum_results quarantine_answers{
			{ target_crc, api::recognition::unknown },
			{ target_sha, api::recognition::unknown }
		};
		const auto parsed = api::parse(catalog, "t6");
		config::info.quarantine_unknown_scripts = true;
		check(quarantine::apply(config::info, "t6", progress, quarantine_answers, parsed)
			&& fs::exists(target), "quarantine does not move offered map_gsc");
		config::info.quarantine_unknown_scripts = false;

		// Version upgrade from gsc in scripts/zm/ to map_gsc in scripts/zm/zm_tomb/.
		tools::set_wanted(*row().def, false);
		const auto old_file = file("o-prac-menu.gsc", "prac-old");
		const auto old_proj = project("prac", old_file);
		const auto new_proj = project("prac", file("o-prac-menu.gsc", "prac-new", true, "map_gsc", "zm_tomb"), "", "2");
		catalog = list(new_proj);
		updates = R"({"installed":[)" + update_to(old_proj, new_proj, old_file) + "]}";
		utils::io::write_file(misplaced, "prac-old");
		tools::refresh_catalog();
		check(row().installed && row().installed_version == "1" && row().status == tools::state::update_available,
			"gsc to map_gsc version upgrade detected");
		download = "prac-new";
		on_download = [&](const std::string&) { updates = R"({"installed":[],"unknown":[]})"; };
		tools::set_wanted(*row().def, true);
		on_download = {};
		check(!fs::exists(misplaced) && utils::io::read_file(target) == "prac-new"
			&& row().status == tools::state::ready && row().installed_version == "2",
			"gsc to map_gsc upgrade installs in map folder and removes old scripts/zm copy");

		// Same map_gsc script listed for multiple maps in one version.
		root = sandbox / "map-gsc-multi";
		config::info = {};
		config::info.wanted_tools.emplace();
		config::info.auto_patch_updates = false;
		launcher::get()->online_ = true;
		const auto multi_scripts = root / "storage/t6/raw/scripts/zm";
		const auto multi_misplaced = multi_scripts / "prac.gsc";
		const auto buried = multi_scripts / "zm_buried/prac.gsc";
		const auto transit = multi_scripts / "zm_transit/prac.gsc";
		const auto buried_sibling = multi_scripts / "zm_buried/keep.gsc";
		const auto multi_files = file("prac.gsc", "multi-v1", true, "map_gsc", "zm_buried")
			+ "," + file("prac.gsc", "multi-v1", true, "map_gsc", "zm_transit");
		catalog = list(project("multi-prac", multi_files));
		updates = R"({"installed":[],"unknown":[]})";
		const auto parsed_multi = api::parse(catalog, "t6");
		check(parsed_multi.size() == 1 && !parsed_multi[0]->unavailable && parsed_multi[0]->files.size() == 2,
			"multi-map map_gsc version parses without ambiguity");

		// 1. Single download installs both copies; neither is treated as misplaced.
		download = "multi-v1";
		const auto multi_dl_before = downloads;
		tools::refresh_catalog();
		tools::set_wanted(*row().def, true);
		check(downloads == multi_dl_before + 1
			&& utils::io::read_file(buried) == "multi-v1"
			&& utils::io::read_file(transit) == "multi-v1"
			&& row().installed && row().status == tools::state::ready && !row().can_repair(),
			"multi-map map_gsc installs both copies from one download without false repair");

		// 2. Missing either copy offers repair even when B2 reports up_to_date.
		fs::remove(transit);
		tools::refresh_catalog();
		check(row().installed && row().status == tools::state::repair_available && row().can_repair(),
			"missing second map_gsc copy offers repair");
		tools::set_wanted(*row().def, true);
		check(utils::io::read_file(buried) == "multi-v1" && utils::io::read_file(transit) == "multi-v1"
			&& row().status == tools::state::ready && !row().can_repair(),
			"repair restores missing second map_gsc copy");

		// Also check missing first copy (and unmanaged profile) offers repair.
		config::info.wanted_tools.emplace();
		fs::remove(buried);
		tools::refresh_catalog();
		check(row().installed && !row().wanted && row().status == tools::state::repair_available && row().can_repair(),
			"missing first map_gsc copy offers repair even when unmanaged");
		tools::set_wanted(*row().def, true);
		check(utils::io::read_file(buried) == "multi-v1" && utils::io::read_file(transit) == "multi-v1"
			&& row().status == tools::state::ready && !row().can_repair(),
			"repair restores missing first map_gsc copy");

		// 3. Uninstall removes both copies and preserves map folders/siblings.
		utils::io::write_file(buried_sibling, "keep");
		tools::set_wanted(*row().def, false);
		check(!fs::exists(buried) && !fs::exists(transit)
			&& fs::is_directory(buried.parent_path()) && fs::is_directory(transit.parent_path())
			&& utils::io::read_file(buried_sibling) == "keep",
			"multi-map map_gsc uninstall removes both copies and keeps folders");

		// Misplaced copy straight in scripts/zm/ relocates into both map folders offline.
		utils::io::write_file(multi_misplaced, "multi-v1");
		tools::refresh_catalog();
		check(row().installed && row().can_repair() && !fs::exists(buried) && !fs::exists(transit),
			"misplaced scripts/zm copy for multi-map map_gsc offers repair");
		const auto multi_relocate_before = downloads;
		launcher::get()->online_ = false;
		tools::set_wanted(*row().def, true);
		launcher::get()->online_ = true;
		check(downloads == multi_relocate_before && !fs::exists(multi_misplaced)
			&& utils::io::read_file(buried) == "multi-v1"
			&& utils::io::read_file(transit) == "multi-v1"
			&& row().status == tools::state::ready && !row().can_repair(),
			"repair relocates scripts/zm copy into both map folders offline and removes misplaced copy");
	}

	void verify_client_fixture()
	{
		const auto ranked = "storage/t6/raw/scripts/zm/ranked.gsc";
		const auto mp = "storage/t6/raw/scripts/mp/ranked.gsc";
		utils::io::write_file(root / ranked, "official zm");
		utils::io::write_file(root / mp, "official mp");
		client_manifest = std::make_shared<const updater::pluto::verified_install>(root, updater::pluto_cdn_info{
			"test", 5371, "", { { ranked, SHA1::from_file(root / ranked) }, { mp, SHA1::from_file(root / mp) } }
		});
	}

	void vendor_quarantine_tests()
	{
		root = sandbox / "vendor-client";
		client_manifest.reset();
		config::info = {};
		config::info.quarantine_unknown_scripts = true;
		config::info.auto_patch_updates = false;
		const auto raw = root / "storage/t6/raw/scripts";
		const auto ranked = raw / "zm/ranked.gsc";
		const auto mp = raw / "mp/ranked.gsc";
		const auto copy = raw / "zm/nested/ranked.gsc";
		const auto legacy = root / "storage/t6/scripts/zm/ranked.gsc";
		const auto mark_unknown = [](const fs::path& path)
		{
			return api::checksum_results{
				{ api::sha256(path), api::recognition::unknown },
				{ utils::crc32::to_readable_string(*utils::crc32::from_file(path)), api::recognition::unknown }
			};
		};
		utils::io::write_file(ranked, "official zm");
		auto unknown = mark_unknown(ranked);
		const auto launch = [&] { return quarantine::apply(config::info, "t6", progress, unknown, {}); };
		check(!launch() && fs::exists(ranked), "no vendor metadata cannot authorize moving an unknown script");
		verify_client_fixture();
		unknown.merge(mark_unknown(mp));
		utils::io::write_file(copy, "official zm");
		utils::io::write_file(legacy, "official zm");
		check(launch() && fs::exists(ranked) && fs::exists(mp) && !fs::exists(copy) && !fs::exists(legacy),
			"vendor exemption requires both official content and the original installation path");
		check(quarantine::apply(config::info, "t6", progress, {}, {}), "vendor-only install works with B2 offline");
		utils::io::write_file(ranked, "modified");
		check(!launch() && fs::exists(ranked), "unclassified edit at a vendor path stays in place");
		unknown.merge(mark_unknown(ranked));
		const auto packaged = api::parse(list(project("map", file("mod.ff", "modified", true, "mod", "zm_test"))), "t6");
		check(quarantine::apply(config::info, "t6", progress, unknown, packaged) && !fs::exists(ranked) && fs::exists(mp),
			"a package digest cannot exempt a modified raw script");
		client_manifest = std::make_shared<const updater::pluto::verified_install>(sandbox / "other", client_manifest->manifest);
		check(!launch() && fs::exists(mp), "a different install cannot authorize vendor file removal");
		client_manifest.reset();
		check(!launch() && fs::exists(mp), "failed client retry leaves unknown files alone");
	}

	void quarantine_tests()
	{
		root = sandbox / "quarantine-client";
		verify_client_fixture();
		config::info = {};
		config::info.auto_patch_updates = false;
		catalog = list("");
		t5_catalog.clear();
		const auto raw = root / "storage/t6/raw";
		const auto gsc = raw / "scripts/zm/unlisted.GsC";
		const auto lua = raw / "ui/mod/overlay.LUA";
		const auto duplicate = raw / "unlisted.GsC";
		const auto previous = raw / "old.gsc";
		const auto other = root / "storage/t5/raw/script.lua";
		const auto folder = root / "quarantine/t6";
		check(utils::io::write_file(gsc, "unknown") && utils::io::write_file(duplicate, "unknown")
			&& utils::io::write_file(lua, "lua script") && utils::io::write_file(previous, "known")
			&& utils::io::write_file(raw / "keep.csc", "other") && utils::io::write_file(raw / "test.gsc.bak", "backup")
			&& utils::io::write_file(root / "storage/t6/mods/keep.lua", "mod"), "write quarantine fixtures");

		const auto crc = [](const fs::path& path) { return utils::crc32::to_readable_string(*utils::crc32::from_file(path)); };
		const auto pair = [&](const fs::path& path) { return std::format(R"("{}","{}")", crc(path), api::sha256(path)); };
		const auto before = posts;
		tools::refresh_catalog();
		check(!config::info.quarantine_unknown_scripts && posts == before + 1 && last_update_request.contains(api::sha256(gsc))
			&& !last_update_request.contains(api::sha256(lua)) && tools::prepare_launch(config::info, progress, "t6")
			&& fs::exists(gsc) && !fs::exists(folder), "raw GSC discovery is independent of quarantine");
		const auto legacy = root / "storage/t6/scripts/zm";
		utils::io::write_file(legacy / "unlisted.GsC", "legacy-unknown");
		utils::io::write_file(legacy / "keep.gsc", "known");
		utils::io::write_file(legacy / "keep.lua", "legacy-lua");
		utils::io::write_file(legacy.parent_path() / "mp/keep.gsc", "mp");
		config::info.quarantine_unknown_scripts = true;
		config::user_config restored;
		const auto saved = JS::serializeStruct(config::info);
		JS::ParseContext context(saved);
		check(context.parseTo(restored) == JS::Error::NoError && restored.quarantine_unknown_scripts, "profile persists opt-in");

		const auto old = project("timer", file("old.gsc", "known"));
		const auto next = project("timer", file("timer.gsc", "latest"), "", "2");
		catalog = list(next);
		const auto valid = R"({"installed":[{"status":"update_available","project":)" + old + R"(,"latest":)" + next
			+ R"(,"remove":[],"checksums":[")" + crc(previous) + R"("]}],"unknown":[")" + api::sha256(previous)
			+ R"(",)" + pair(gsc) + "," + pair(lua) + "]}";
		updates = valid.substr(0, valid.size() - 2) + "," + pair(legacy / "unlisted.GsC") + "]}";
		tools::refresh_catalog();
		check(posts == before + 2 && last_update_request.contains(api::sha256(lua)) && last_update_request.contains(crc(gsc))
			&& !last_update_request.contains(api::sha256(raw / "scripts/zm/ranked.gsc"))
			&& !last_update_request.contains("unlisted") && !last_update_request.contains(crc(raw / "keep.csc"))
			&& !last_update_request.contains(crc(root / "storage/t6/mods/keep.lua")) && fs::exists(gsc) && !fs::exists(folder),
			"one updater check includes raw GSC and Lua digests without paths or moves");
		utils::io::write_file(other, "unknown");
		check(tools::prepare_launch(config::info, progress, "t6") && posts == before + 2, "no network on Play");
		check(!fs::exists(gsc) && !fs::exists(duplicate) && !fs::exists(lua) && fs::exists(previous) && fs::exists(other)
			&& fs::exists(raw / "test.gsc.bak") && fs::exists(raw / "keep.csc") && fs::exists(root / "storage/t6/mods/keep.lua"),
			"quarantine only updater-unknown raw scripts for the chosen game, preserving old releases");
		fs::path session, old_session;
		for (const auto& entry : fs::directory_iterator(folder))
			(entry.path().string().ends_with("-legacy") ? old_session : session) = entry.path();
		check(!fs::exists(legacy / "unlisted.GsC") && fs::exists(legacy / "keep.gsc") && fs::exists(legacy / "keep.lua")
			&& fs::exists(legacy.parent_path() / "mp/keep.gsc")
			&& utils::io::read_file(old_session / "scripts/zm/unlisted.GsC") == "legacy-unknown", "separate legacy quarantine");
		check(utils::io::read_file(session / "scripts/zm/unlisted.GsC") == "unknown"
			&& utils::io::read_file(session / "unlisted.GsC") == "unknown"
			&& utils::io::read_file(session / "ui/mod/overlay.LUA") == "lua script", "recoverable relative paths");
		fs::remove(other);
		utils::io::write_file(gsc, "unknown");
		utils::io::write_file(lua, "lua script");
		for (const auto& broken : { std::string("{"), std::string(R"({"installed":[],"unknown":[]})"),
			utils::string::replace(valid, api::sha256(previous), crc(previous)) })
		{
			updates = broken;
			tools::refresh_catalog();
			check(!tools::prepare_launch(config::info, progress, "t6") && fs::exists(gsc) && fs::exists(lua),
				"failed, incomplete or contradictory response cannot reuse an old quarantine decision");
		}
		updates = valid;
		tools::refresh_catalog();
		utils::io::write_file(lua, "new bytes");
		config::info.quarantine_unknown_scripts = false;
		check(tools::prepare_launch(config::info, progress, "t6") && fs::exists(gsc), "opt-out takes effect at launch");
		config::info.quarantine_unknown_scripts = true;
		check(!tools::prepare_launch(config::info, progress, "t6") && utils::io::read_file(lua) == "new bytes"
			&& !fs::exists(gsc) && fs::exists(session / "scripts/zm/unlisted.GsC"), "changed files stay put, existing backups survive");

		root = sandbox / "quarantine-shortcut";
		verify_client_fixture();
		const auto script = root / "storage/t6/raw/ui.lua";
		utils::io::write_file(script, "shortcut");
		updates = R"({"installed":[],"unknown":[)" + pair(script) + "]}";
		tools::warm_shortcut(config::info, "t6");
		{
			const utils::io::file_lock lock(sandbox / "tool-files.lock", "other launcher");
			check(!tools::prepare_launch(config::info, progress, "t6") && fs::exists(script),
				"quarantine skips a concurrent file transaction without waiting");
		}
		check(fs::exists(script) && tools::prepare_launch(config::info, progress, "t6") && !fs::exists(script),
			"shortcut checks raw even with automatic updates disabled and no selections");

		utils::io::write_file(script, "shortcut");
		updates = R"({"installed":[{"status":"update_available","project":)" + old + R"(,"latest":)" + next
			+ R"(,"remove":[],"checksums":[")" + api::sha256(script) + R"("]}],"unknown":[")" + crc(script) + R"("]})";
		tools::refresh_catalog();
		check(tools::prepare_launch(config::info, progress, "t6") && fs::exists(script), "SHA-only updater match is enough");
		updates = R"({"installed":[],"unknown":[)" + pair(script) + "]}";
		tools::refresh_catalog();
		cancelled = true;
		check(!tools::prepare_launch(config::info, progress, "t6") && fs::exists(script), "cancelled launch leaves raw untouched");
		cancelled = false;
		check(tools::reconcile(config::info, false, progress).empty()
			&& !tools::prepare_launch(config::info, progress, "t6") && fs::exists(script), "offline scans never infer unknown");
	}

	// Opt in with CPL_LARGE_ARCHIVE_TEST=1. The transfer and extraction use
	// just over 4 GiB of temporary disk and never allocate a map-sized buffer.
	bool large_archive = false;
	void write_large_map(const fs::path& path)
	{
		auto* writer = archive_write_new();
		check(writer != nullptr, "create archive writer");
		const auto cleanup = utils::finally([&] { archive_write_free(writer); });
		check(archive_write_set_format_pax_restricted(writer) == ARCHIVE_OK
			&& archive_write_open_filename_w(writer, path.c_str()) == ARCHIVE_OK, "open large map fixture");
		const auto member = [&](const std::string& name, const std::string& bytes, size_t count)
		{
			auto* entry = archive_entry_new();
			const auto release = utils::finally([&] { archive_entry_free(entry); });
			archive_entry_set_pathname(entry, name.c_str());
			archive_entry_set_filetype(entry, AE_IFREG);
			archive_entry_set_size(entry, bytes.size() * count);
			check(archive_write_header(writer, entry) == ARCHIVE_OK, "write map header");
			for (size_t n = 0; n < count; ++n)
				check(archive_write_data(writer, bytes.data(), bytes.size()) == static_cast<la_ssize_t>(bytes.size()), "write map member");
		};
		member("mods/zm_world/mod.ff", "world3", 1);
		const std::string block(1024 * 1024, 'x');
		for (int i = 0; i < 4; ++i) member(std::format("mods/zm_world/data{}.iwd", i), block, 512);
		check(archive_write_close(writer) == ARCHIVE_OK && fs::file_size(path) > (2ull << 30), "finish 2 GiB map");
	}

	void independent_update_tests()
	{
		root = sandbox / "independent";
		config::info = {};
		config::info.wanted_tools = config::tool_selections{ { "t6", { "v2:world", "v2:broken", "v2:good" } } };
		launcher::get()->headless_ = false;
		launcher::get()->online_ = true;
		t5_catalog.clear();
		const auto release = [](const std::string& id, const std::string& version)
		{
			const auto payload = id + version;
			const auto asset = id == "world" ? file("mod.ff", payload, true, "mod", "zm_world") : file(id + ".gsc", payload);
			auto item = project(id, asset, "", version);
			if (id == "world") item = utils::string::replace(item, R"("archive":false)", R"("archive":true)");
			return utils::string::replace(item, "example.org/package", "example.org/" + id);
		};
		const auto script = root / "storage/t6/raw/scripts/zm";
		const auto map = root / "storage/t6/mods/zm_world/mod.ff";
		const auto good = script / "good.gsc";
		const auto broken = script / "broken.gsc";
		utils::io::write_file(map, "world1");
		utils::io::write_file(good, "good1");
		utils::io::write_file(broken, "broken1");
		const auto change = [&](const std::string& id) { return update_to(release(id, "1"), release(id, "2"), ""); };
		catalog = list(release("world", "2") + "," + release("broken", "2") + "," + release("good", "2"));
		updates = R"({"installed":[)" + change("world") + "," + change("broken") + "," + change("good") + "]}";
		const auto required = utils::string::replace(release("world", "2"), R"("description":null)", R"("mandatory":true)");
		check(api::parse(list(required), "t6").front()->affects_launch()
			&& !api::parse(catalog, "t6").front()->affects_launch(), "manifest controls required package warning");

		std::vector<std::string> order;
		bool interrupted = false, launched = false, offline = false;
		on_interrupt = [&] { interrupted = true; };
		on_download = [&](const std::string& url)
		{
			const auto id = url.substr(url.rfind('/') + 1);
			order.push_back(id);
			if (id == "broken") throw std::runtime_error("unreachable");
			if (id == "good") { download = "good2"; return; }
			// Pause inside the HTTP callback with the patches slot still busy.
			const auto before = posts + gets.load() + downloads;
			launched = tools::prepare_launch(config::info, progress, "t6");
			offline = before == posts + gets.load() + downloads;
			throw std::runtime_error("interrupted map transfer");
		};
		reported_size = 4ull * 1024 * 1024 * 1024 + 512;
		tools::refresh_catalog();
		on_interrupt = {};
		on_download = {};
		reported_size = 0;
		check(order == std::vector<std::string>{ "broken", "good", "world" }, "prepare scripts before map despite failed download");
		check(launched && interrupted && offline && utils::io::read_file(good) == "good2"
			&& utils::io::read_file(broken) == "broken1" && utils::io::read_file(map) == "world1",
			"Play applies the ready script while an independent map transfer is in progress");
		check(tools::has_patch_update("t6") && tools::get_tools("t6").at(2).installed_version == "2",
			"only the failed script still needs review");

		// Commit a ready map even when a script's replacement still fails.
		updates = R"({"installed":[)" + change("world") + "," + change("broken") + "]}";
		download = package_zip({ {"mods/zm_world/mod.ff", "world2"} });
		tools::refresh_catalog();
		const auto before = downloads;
		tools::prepare_launch(config::info, progress, "t6");
		check(downloads == before && utils::io::read_file(map) == "world2" && utils::io::read_file(broken) == "broken1"
			&& tools::get_tools("t6").at(0).installed_version == "2", "cached map update survives failed script");
		check(!tools::manifest_install::prepared(api::parse(catalog, "t6").front()->files.front(), sandbox / "b2-v2/files"),
			"successful automatic map update releases its private download");

		// With the launcher left open, a map can finish preparing after Play.
		config::info.close_on_launch = false;
		config::info.background_updates = true;
		catalog = list(release("world", "3") + "," + release("broken", "2") + "," + release("good", "2"));
		updates = R"({"installed":[)" + update_to(release("world", "2"), release("world", "3"), "") + "]}";
		download = package_zip({ {"mods/zm_world/mod.ff", "world3"} });
		large_archive = GetEnvironmentVariableW(L"CPL_LARGE_ARCHIVE_TEST", nullptr, 0) > 0;
		interrupted = launched = false;
		on_interrupt = [&] { interrupted = true; };
		on_download = [&](const std::string&)
		{
			launched = !tools::has_patch_update("t6") && tools::prepare_launch(config::info, progress, "t6");
		};
		tools::refresh_catalog();
		on_interrupt = {};
		on_download = {};
		check(launched && !interrupted && utils::io::read_file(map) == "world2"
			&& tools::manifest_install::prepared(api::parse(catalog, "t6").front()->files.front(), sandbox / "b2-v2/files"),
			"optional map finishes in cache without a warning or a write during play");
		tools::prepare_launch(config::info, progress, "t6");
		check(utils::io::read_file(map) == "world3", "next Play uses the prepared map");
		if (large_archive)
		{
			for (int i = 0; i < 4; ++i)
				check(fs::file_size(map.parent_path() / std::format("data{}.iwd", i)) == (512ull << 20), "installed full large map");
			check(!tools::manifest_install::prepared(api::parse(catalog, "t6").front()->files.front(), sandbox / "b2-v2/files"),
				"2 GiB automatic download released after commit");
			puts("2 GiB automatic update passed");
			large_archive = false;
		}
		updates = R"({"installed":[]})";
		tools::refresh_catalog();
		check(tools::get_tools("t6").at(1).installed_version != "2", "failed update is not reported by a later commit");

		// Isolate loose checks from the preceding map's package response.
		root = sandbox / "independent-scripts";
		const auto scripts = root / "storage/t6/raw/scripts/zm";
		// An unavailable dependency must not leave the add-on half-updated.
		config::info.wanted_tools = config::tool_selections{ { "t6", { "v2:parent", "v2:child", "v2:solo" } } };
		const auto child = [&](const std::string& version)
		{
			return utils::string::replace(release("child", version), R"("requires":[])", R"("requires":["parent"],"addon_for":"parent")");
		};
		for (const auto* id : { "parent", "child", "solo" })
			utils::io::write_file(scripts / (std::string(id) + ".gsc"), std::string(id) + "1");
		catalog = list(release("parent", "2") + "," + child("2") + "," + release("solo", "2"));
		updates = R"({"installed":[)" + change("parent") + "," + update_to(child("1"), child("2"), "") + "," + change("solo") + "]}";
		on_download = [&](const std::string& url)
		{
			if (url.ends_with("/child")) throw std::runtime_error("missing child");
			download = url.ends_with("/parent") ? "parent2" : "solo2";
		};
		tools::refresh_catalog();
		on_download = {};
		tools::prepare_launch(config::info, progress, "t6");
		check(utils::io::read_file(scripts / "parent.gsc") == "parent1" && utils::io::read_file(scripts / "child.gsc") == "child1"
			&& utils::io::read_file(scripts / "solo.gsc") == "solo2", "dependent group stays atomic and unrelated update commits");

		// The first Play changed solo's digest. The pending group must still use
		// its own verified matches when the child finishes before the next Play.
		download = "child2";
		tools::manifest_install::prefetch(api::parse(catalog, "t6").at(1)->files, sandbox / "b2-v2/files", progress);
		const auto requests = gets.load() + posts + downloads;
		tools::prepare_launch(config::info, progress, "t6");
		check(requests == gets.load() + posts + downloads && utils::io::read_file(scripts / "parent.gsc") == "parent2"
			&& utils::io::read_file(scripts / "child.gsc") == "child2" && !tools::has_patch_update("t6"),
			"second Play applies the prepared group despite an unrelated script update");

		catalog = list(release("parent", "2") + "," + child("2") + "," + release("solo", "3"));
		updates = R"({"installed":[)" + update_to(release("solo", "2"), release("solo", "3"), "") + "]}";
		download = "solo3";
		tools::refresh_catalog();
		updates = "{";
		tools::refresh_catalog();
		check(tools::has_patch_update("t6") && tools::catalog_message("t6") == localization::get(localization::entry::patches_check_failed),
			"a failed update check keeps the warning for a verified older release");
		tools::prepare_launch(config::info, progress, "t6");
		check(utils::io::read_file(scripts / "solo.gsc") == "solo3" && !tools::has_patch_update("t6"),
			"a failed recheck does not strand a prepared update");
		updates = R"({"installed":[]})";
		launcher::get()->headless_ = true;
	}

	void background_update_tests()
	{
		root = sandbox / "in-game";
		launcher::get()->headless_ = false;
		launcher::get()->online_ = true;
		config::info = {};
		auto& settings = config::info;
		settings.close_on_launch = false;
		check(!settings.allow_background_updates(), "staying open does not opt in");
		config::user_config legacy;
		JS::ParseContext old_settings(R"({"auto_patch_updates":true,"close_on_launch":false})");
		check(old_settings.parseTo(legacy) == JS::Error::NoError && !legacy.allow_background_updates(),
			"existing profiles default to no background downloads");
		settings.background_updates = true;
		const auto saved = JS::serializeStruct(settings);
		config::user_config loaded;
		JS::ParseContext context(saved);
		check(context.parseTo(loaded) == JS::Error::NoError && loaded.allow_background_updates(), "profile persists background updates");
		loaded.auto_patch_updates = false;
		check(!loaded.allow_background_updates(), "manual updates remain manual");
		settings.close_on_launch = true;
		check(!settings.allow_background_updates(), "close on launch overrides stored opt-in");

		const auto script = root / "storage/t6/raw/scripts/zm/background.gsc";
		const auto first = project("playing", file("background.gsc", "playing1"));
		const auto second = project("playing", file("background.gsc", "playing2"), "", "2");
		catalog = list(second);
		updates = R"({"installed":[)" + update_to(first, second, "") + "]}";
		utils::io::write_file(script, "playing1");
		settings.wanted_tools = config::tool_selections{ { "t6", { "v2:playing" } } };
		playing = true;
		download = "playing2";
		fs::remove(sandbox / "b2-v2/t6.json");
		const auto before = downloads;
		tools::queue_reconcile();
		tools::run_queued();
		check(downloads == before && tools::has_patch_update("t6"), "reopened launcher checks metadata only by default");
		settings.close_on_launch = false;
		settings.background_updates = false;
		tools::refresh_catalog();
		check(downloads == before, "no automatic transfer without opt-in");
		const auto profile = settings.wanted_tools;
		tools::set_wanted(*tools::get_tools("t6").front().def, false);
		check(settings.wanted_tools == profile && fs::exists(script), "manual removal cannot change a live game or profile");

		settings.background_updates = true;
		tools::update_download_settings(false);
		tools::run_queued();
		check(downloads == before + 1 && utils::io::read_file(script) == "playing1", "active game permits opted-in cache only");
		tools::prepare_launch(settings, progress, "t6");
		check(utils::io::read_file(script) == "playing1", "another Play while already running cannot install");
		playing = false;
		tools::prepare_launch(settings, progress, "t6");
		check(downloads == before + 1 && utils::io::read_file(script) == "playing2", "next launch applies cached update");

		playing = true;
		settings.wanted_tools.emplace();
		updates = R"({"installed":[]})";
		tools::queue_reconcile();
		tools::run_queued();
		check(fs::exists(script), "switching profiles while playing defers removal");
		playing = false;
		tools::prepare_launch(settings, progress, "t6");
		check(!fs::exists(script) && !tools::get_tools("t6").front().installed,
			"next launch reconciles deferred profile removal on disk and in the GUI");

		// A game launched by another process during a manual download must win.
		const auto fresh = api::parse(list(project("race", file("race.gsc", "race-bytes"))), "t6").front();
		download = "race-bytes";
		on_download = [](const auto&) { playing = true; };
		bool committed = false;
		rejects([&] { tools::manifest_install::apply({ {}, fresh->files }, root, sandbox / "race-cache",
			true, progress, [&] { committed = true; }); });
		on_download = {};
		check(playing && !committed && !fs::exists(root / fresh->files.front().path), "process recheck before commit");
		playing = false;
		launcher::get()->headless_ = true;
		config::info = {};
	}

	void launch_tests()
	{
		auto* app = launcher::get();
		app->online_ = true;
		app->headless_ = false;
		config::info = {};
		root = sandbox / "launch";
		const auto path = root / "storage/t6/raw/scripts/zm/start.gsc";
		const auto cache = profiles::data_directory() / "b2-v2/t6.json";
		const auto old = project("start", file("start.gsc", "installed"));
		const auto latest = project("start", file("start.gsc", "prepared"), "", "2");
		catalog = list(latest);
		updates = R"({"installed":[{"status":"update_available","project":)" + old
			+ R"(,"latest":)" + latest + R"(,"remove":[]}]})";
		config::info.wanted_tools = config::tool_selections{ { "t6", { "v2:start" } } };
		utils::io::write_file(path, "installed");
		fs::remove(cache);
		const auto transfers = [] { return gets.load() + posts + downloads; };
		const auto cold = transfers();
		tools::prepare_launch(config::info, progress, "t6");
		check(transfers() == cold && utils::io::read_file(path) == "installed", "cold Play never needs B2");
		download = "prepared";
		const auto before = downloads;
		config::info.auto_patch_updates = false;
		tools::queue_reconcile();
		tools::run_queued();
		check(downloads == before && tools::get_tools("t6").at(0).status == tools::state::update_available,
			"manual mode never prefetches");
		check(tools::has_patch_update("t6") && !tools::has_patch_update("t5"), "Play warning follows selected game");
		const auto requests = gets.load();
		const auto checks = posts;
		tools::refresh_catalog();
		check(gets == requests + 3 && posts == checks + 1 && downloads == before
			&& tools::has_patch_update("t6") && utils::io::read_file(path) == "installed",
			"manual refresh bypasses both caches without applying updates");
		catalog = "{";
		tools::refresh_catalog();
		check(tools::catalog_message("t6") == localization::get(localization::entry::patches_cached) && tools::has_patch_update("t6")
			&& utils::io::read_file(cache) == list(latest), "failed refresh retains catalog and update warning");
		localization::set_language("es");
		check(tools::catalog_message("t6") == localization::get(localization::entry::patches_cached),
			"cached status follows language without refreshing");
		localization::set_language("en");
		catalog = list(latest);
		tools::refresh_catalog();
		check(tools::catalog_message("t6").empty() && posts == checks + 2, "manual retry skips the cache");
		config::info.auto_patch_updates = true;
		tools::queue_reconcile();
		tools::run_queued();
		check(downloads == before + 1 && utils::io::read_file(path) == "installed", "refresh prepares update without applying");
		const auto warm = transfers();
		launcher::get()->headless_ = false;
		tools::prepare_launch(config::info, progress, "t6");
		launcher::get()->headless_ = true;
		check(transfers() == warm && utils::io::read_file(path) == "prepared", "Play uses verified cache without requests");
		check(!tools::has_patch_update("t6") && tools::get_tools("t6")[0].installed_version == "2",
			"automatic update clears the warning and refreshes the installed version");
		const auto next = project("start", file("start.gsc", "shortcut"), "", "3");
		catalog = list(next);
		updates = R"({"installed":[{"status":"update_available","project":)" + latest
			+ R"(,"latest":)" + next + R"(,"remove":[]}]})";
		download = "shortcut";
		fs::remove(cache);
		tools::warm_shortcut(config::info, "t6");
		check(downloads == before + 2 && utils::io::read_file(path) == "prepared", "shortcut warms cache only");
		const auto shortcut = transfers();
		tools::prepare_launch(config::info, progress, "t6");
		check(transfers() == shortcut && utils::io::read_file(path) == "shortcut", "shortcut applies cached patch");
		catalog = "{";
		app->headless_ = false;
		tools::refresh_catalog();
		const auto offline = transfers();
		auto blank = config::info;
		blank.wanted_tools = config::tool_selections{};
		tools::prepare_launch(blank, progress, "t6");
		check(!fs::exists(path) && transfers() == offline, "cached Play removes the previous profile during an outage");

		// Keep the HTTP worker stalled even after cancellation. Play must be able to
		// take the file lock and restore the active profile before transport teardown.
		std::promise<void> checking, release;
		auto started = checking.get_future();
		auto resume = release.get_future();
		on_catalog = [&] { checking.set_value(); resume.wait_for(5s); };
		fs::last_write_time(cache, fs::file_time_type::clock::now() - 15min);
		app->headless_ = true;
		auto warmup = std::async(std::launch::async, [&] { tools::warm_shortcut(config::info, "t6"); });
		const bool waiting = started.wait_for(3s) == std::future_status::ready;
		tools::prepare_launch(config::info, progress, "t6");
		const bool restored = utils::io::read_file(path) == "shortcut" && checking_patches;
		release.set_value();
		warmup.get();
		on_catalog = {};
		check(waiting && restored && cancel_patches, "shortcut applies cached profile during a stalled check");
		fs::remove(cache);
		launcher::get()->headless_ = false;
		tools::queue_reconcile();
		tools::run_queued();
		const auto failed = transfers();
		check(tools::catalog_status("t6") == tools::catalog_state::unavailable, "unavailable without a catalog");
		tools::prepare_launch(config::info, progress, "t6");
		check(transfers() == failed && utils::io::read_file(path) == "shortcut", "Play bypasses failed service");
		launcher::get()->headless_ = true;
		updates = R"({"installed":[]})";
	}

	void migration_tests()
	{
		root = sandbox / "preview";
		config::info.wanted_tools->clear();
		updates = R"({"installed":[]})";
		const auto cache = profiles::data_directory() / "b2-v2/t6.json";
		const auto path = root / "storage/t6/raw/scripts/zm/b2fr_hud.gsc";
		const auto hud = file("b2fr_hud.gsc", "preview", false);
		catalog = list(project("old", hud));
		fs::remove(cache);
		check(tools::reconcile(config::info, true, progress).empty(), "load old preview");
		download = "preview";
		tools::set_wanted(*tools::get_tools("t6")[0].def, true);
		const auto old_profile = config::info;
		check(fs::exists(path), "old preview patch");

		auto next = project("new", "");
		next.resize(next.size() - 2);
		next += R"(,"variants":[{"public_id":"first","name":"First","files":[)" + hud
			+ R"(]},{"public_id":"second","name":"Second","files":[)"
			+ file("b2fr_hud.gsc", "different", false) + R"(]}]}})";
		// In this same-path fixture only the first variant has the legacy payload.
		catalog = list(next);
		fs::remove(cache);
		check(tools::reconcile(config::info, true, progress).empty(), "load revised catalog");
		const auto rows = tools::get_tools("t6");
		check(rows[0].wanted && rows[0].installed && !rows[1].wanted && !rows[1].installed, "migrate profile by matching the old catalog");
		download = "different";
		tools::set_wanted(*rows[1].def, true);
		check(utils::io::read_file(path) == "different" && !tools::get_tools("t6")[0].installed, "same-path variant");
		check(tools::reconcile(old_profile, false, progress).empty() && utils::io::read_file(path) == "preview",
			"previous preview profile restores only the migrated variant");

		root = sandbox / "inactive";
		config::info.wanted_tools->clear();
		check(utils::io::write_file(cache, list(project("old", hud))), "seed pre-variant catalog");
		fs::last_write_time(cache, fs::file_time_type::clock::now() - std::chrono::hours(1));
		check(tools::reconcile(config::info, true, progress).empty(), "refresh without an active selection");
		const auto restored = root / "storage/t6/raw/scripts/zm/b2fr_hud.gsc";
		check(!fs::exists(restored) && tools::reconcile(old_profile, false, progress).empty()
			&& utils::io::read_file(restored) == "preview", "inactive profile migrates without a receipt");
	}

	void public_project_tests()
	{
		const auto cache = profiles::data_directory() / "b2-v2";
		const auto plugin = file("ct5.dll", "ct5", true, "plugin");
		const auto timer = file("t6ee.gsc", "timer");
		const auto load = [&](const std::string& prefix)
		{
			t5_catalog = list(utils::string::replace(project(prefix + "plugin", plugin), "t6", "t5"));
			catalog = list(project(prefix + "timer", timer));
			fs::remove(cache / "t5.json");
			fs::remove(cache / "t6.json");
		};
		root = sandbox / "copies";
		config::info.wanted_tools->clear();
		load("copy");
		check(tools::reconcile(config::info, true, progress).empty(), "load preview copies");
		download = "ct5";
		tools::set_wanted(*tools::get_tools("t5").front().def, true);
		download = "timer";
		tools::set_wanted(*tools::get_tools("t6").front().def, true);
		const auto profile = config::info;
		const auto before = downloads;
		const auto verify = [&]
		{
			for (const auto& game : { "t5", "t6" })
			{
				const auto rows = tools::get_tools(game);
				check(rows.size() == 1 && rows[0].def->id.starts_with("public") && rows[0].wanted
					&& rows[0].installed && downloads == before, "public project keeps old selection");
			}
		};
		load("public");
		check(tools::reconcile(profile, true, progress).empty(), "refresh using the previous catalog and files on disk");
		verify();
		config::info.wanted_tools->clear();
		check(tools::reconcile(config::info, false, progress).empty() && !fs::exists(root / "plugins/ct5.dll")
			&& !fs::exists(root / "storage/t6/raw/scripts/zm/t6ee.gsc"), "disable migrated projects");
		check(tools::reconcile(profile, false, progress).empty(), "restore from migrated selections");
		verify();

		root = sandbox / "inactive-copies";
		load("copy");
		check(tools::reconcile(config::info, true, progress).empty(), "cache copies without receipts");
		const auto expired = fs::file_time_type::clock::now() - std::chrono::hours(1);
		fs::last_write_time(cache / "t5.json", expired);
		fs::last_write_time(cache / "t6.json", expired);
		t5_catalog = utils::string::replace(t5_catalog, "copyplugin", "publicplugin");
		catalog = utils::string::replace(catalog, "copytimer", "publictimer");
		check(tools::reconcile(config::info, true, progress).empty(), "replace cached copies");
		check(tools::reconcile(profile, false, progress).empty(), "restore inactive preview selections");
		verify();
		fs::last_write_time(cache / "t6.json", expired);
		catalog = "{";
		check(tools::reconcile(profile, true, progress).empty() && tools::catalog_message("t6") == localization::get(localization::entry::patches_cached),
			"interrupted catalog response falls back to the last good copy");
		verify();
		check(tools::reconcile(profile, false, progress).empty() && tools::catalog_message("t6") == localization::get(localization::entry::patches_offline),
			"cached catalog stays usable offline");
		verify();
	}
}

// Synchronous overlay and fixture transport. No launcher, network, or real profiles.
namespace launcher
{
	launcher* get() { static launcher instance{ .headless_ = true }; return &instance; }
	std::vector<game*> launcher::get_supported_games()
	{
		static game a{ "t4" }, b{ "t5" }, c{ "t6" };
		return { &a, &b, &c };
	}
}
namespace config
{
	user_config info;
	bool save() { ++profile_writes; return allow_save; }
	const std::string& save_error() { static std::string empty; return empty; }
}
namespace profiles
{
	const fs::path& data_directory() { return sandbox; }
	std::vector<config::user_config> read_all_settings(bool) { return { config::info }; }
}
namespace updater::pluto
{
	std::shared_ptr<const verified_install> verified_client() { return client_manifest; }
	bool needs_recovery() { return false; }
}
namespace utils::plutonium
{
	fs::path get_install_path(const config::user_config&) { return root; }
	bool game_running(const fs::path& path) { return playing && path == root; }
	io::file_lock lock_game_files() { return io::file_lock(sandbox / "game-files.lock", "game files"); }
	const char* install_path_error(const config::user_config&) { return nullptr; }
}
namespace overlay
{
	bool progress::operator()(const std::string&, float) const { return true; }
	bool progress::cancelled() const { return ::cancelled || (slot_ == task_slot::patches && cancel_patches); }
	bool progress::wait(float) const { return true; }
	bool progress::review_install(std::string target, std::vector<tool_removal> removals, std::function<void()> save) const
	{
		if (!removals.empty() && review_installation && !review_installation(target, removals)) return false;
		if (save) save();
		return true;
	}
	bool busy(task_slot slot) { return slot == task_slot::patches && checking_patches; }
	void cancel(task_slot slot)
	{
		if (slot != task_slot::patches) return;
		cancel_patches = true;
		if (on_interrupt) on_interrupt();
	}
	bool run_task(std::string, std::function<void(const progress&)> work, const options& opts)
	{
		if (opts.slot == task_slot::foreground && checking_patches)
		{
			foreground = std::move(work);
			return true;
		}
		if (opts.slot == task_slot::patches)
		{
			cancel_patches = false;
			checking_patches = true;
		}
		work(progress(opts.slot));
		if (opts.slot == task_slot::patches) checking_patches = false;
		return true;
	}
}
namespace utils::http
{
	std::string http_get(const std::string& url, const progress_callback&, std::chrono::milliseconds)
	{
		check(url.starts_with("https://b2.wtf/api/gsc/v2/launcher?game="), "catalog endpoint");
		++gets;
		if (url.ends_with("?game=t6") && on_catalog) on_catalog();
		if (url.ends_with("?game=t5") && !t5_catalog.empty()) return t5_catalog;
		return url.ends_with("?game=t6") ? catalog : list("");
	}
	std::string http_post(const std::string& url, const std::string& body, const std::vector<std::string>&, const progress_callback&)
	{
		static std::mutex post_mutex;
		const std::lock_guard lock(post_mutex);
		check(url == "https://b2.wtf/api/gsc/v2/launcher/updates" && (body.contains("\"game\":\"t6\"")
			|| body.contains("\"game\":\"t5\"")), "updates request");
		++posts;
		last_update_request = body;
		if (on_post) on_post(body);
		return updates;
	}
	void download_file(const std::string& url, const fs::path& path, const progress_callback& callback)
	{
		++downloads;
		if (reported_size && callback && !callback(0, reported_size))
		{
			transfer_aborted = true;
			throw std::runtime_error("transfer aborted");
		}
		if (on_download) on_download(url);
		if (large_archive) return write_large_map(path);
		check(utils::io::write_file(path, download), "write fixture");
	}
}

int main()
{
	sandbox = fs::temp_directory_path() / std::format("cpl-tests-{}", GetCurrentProcessId());
	root = sandbox / "client";
	if (!fs::create_directory(sandbox)) return 1;
	const auto cleanup = utils::finally([] { std::error_code ec; fs::remove_all(sandbox, ec); });
	try
	{
		parser_tests();
		group_tests();
		documentation_tests();
		installation_tests();
		profile_tests();
		branch_tests();
		withdrawn_variant_test();
		plugin_case_test();
		addon_tests();
		merged_addon_tests();
		merged_variant_tests();
		delisted_tests(false);
		delisted_tests(true);
		launch_tests();
		independent_update_tests();
		background_update_tests();
		migration_tests();
		public_project_tests();
		quarantine_tests();
		vendor_quarantine_tests();
		enum_tests();
		streaming_tests();
		interrupted_transfer_tests();
		package_tests();
		package_io_tests();
		guarded_uninstall_test();
		progressive_check_test();
		localized_package_tests();
		archive_format_tests();
		script_to_mod_tests();
		legacy_script_tests();
		legacy_repair_tests();
		duplicate_package_name_and_asset_type_tests();
		map_gsc_tests();
		puts("Manifest tests passed");
		return 0;
	}
	catch (const std::exception& e)
	{
		fprintf(stderr, "FAILED: %s\n", e.what());
		return 1;
	}
}
