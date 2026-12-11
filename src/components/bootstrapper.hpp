#pragma once

namespace bootstrapper
{
	void restore_name();
	bool can_launch(const launcher::game& game);
	bool has_client(const std::filesystem::path& install_path);
	void run();
}
