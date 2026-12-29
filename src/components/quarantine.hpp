#pragma once

#ifdef CPL_MANIFEST_TOOLS
#include <ui/overlay.hpp>
#include <utils/tool_manifest.hpp>

namespace quarantine
{
	bool scan(const std::filesystem::path& root, const std::string& game, utils::tool_manifest::script_tree tree,
		const overlay::progress& progress,
		const std::function<void(const std::filesystem::path&)>& visit);

	// Recheck the selected game's files after patch updates. False means some scripts remain unchecked.
	bool apply(const config::user_config& settings, const std::string& game, const overlay::progress& progress,
		const utils::tool_manifest::checksum_results& checksums, const utils::tool_manifest::catalog& projects);
}
#endif
