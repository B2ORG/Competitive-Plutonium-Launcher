#pragma once

namespace overlay
{
	enum class task_slot
	{
		foreground,
		background,
#ifdef CPL_MANIFEST_TOOLS
		patches,
		launcher_check,
#endif
	};

#ifdef CPL_MANIFEST_TOOLS
	struct tool_removal
	{
		std::string name, game;
	};
#endif

	class progress
	{
	public:
		explicit progress(task_slot slot) : slot_(slot) {}
		bool operator()(const std::string& status, float fraction) const;
		bool cancelled() const;
		bool wait(float seconds) const;
#ifdef CPL_MANIFEST_TOOLS
		// Commit the profile on the UI thread, after approval if other tools will be removed.
		bool review_install(std::string target, std::vector<tool_removal> removals, std::function<void()> save) const;
		bool confirm_quarantine() const;
#endif

	private:
		task_slot slot_;
	};

	struct options
	{
		ImU32 accent = IM_COL32(59, 130, 246, 255);
		float show_after = 0.0f;
		task_slot slot = task_slot::foreground;
	};

	// called for every progress report, used to print progress without a window
	void set_listener(std::function<void(const std::string& status, float fraction)> listener);

	bool run_task(std::string title, std::function<void(const progress&)> work, const options& opts = {});
	bool busy(task_slot slot = task_slot::foreground);
#ifdef CPL_MANIFEST_TOOLS
	void cancel(task_slot slot);
#endif
	void draw();
	void draw_background(ImVec2 position, float width);
	void shutdown();
}
