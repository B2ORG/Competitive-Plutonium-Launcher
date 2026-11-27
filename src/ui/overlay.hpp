#pragma once

namespace overlay
{
	class progress
	{
	public:
		bool operator()(const std::string& status, float fraction) const;
		bool cancelled() const;
		bool wait(float seconds) const;
	};

	struct options
	{
		ImU32 accent = IM_COL32(59, 130, 246, 255);
		float show_after = 0.0f;
	};

	bool run_task(std::string title, std::function<void(const progress&)> work, const options& opts = {});
	bool busy();
	void draw();
	void shutdown();
}
