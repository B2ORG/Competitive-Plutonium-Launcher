#pragma once

namespace settings
{
	class setting
	{
	public:
		virtual ~setting() = default;
		virtual void draw([[maybe_unused]] const ImVec2 pos) {}
		virtual float control_area_width() const;

	protected:
		setting(const std::string name, const std::string description)
			: name_(name), description_(description)
		{
		}

	public:
		std::string name_;
		std::string description_;
		bool (*hide_when_)() = nullptr;
	};

	class toggle_setting final : public setting
	{
	public:
		toggle_setting(const std::string name, const std::string description, bool* var)
			: setting(name, description), var_(var)
		{
		}

		void draw(const ImVec2 pos) override;
		float control_area_width() const override;

	public:
		bool* var_;
	};

	class directory_setting final : public setting
	{
	public:
		// reset, when given, shows a RESET button next to BROWSE while the value is set.
		directory_setting(const std::string name, const std::string description, std::string* var,
			std::function<void()> browse = {}, std::string empty_label = {}, std::function<void()> reset = {})
			: setting(name, description), var_(var), browse_(std::move(browse)), empty_label_(std::move(empty_label)),
			reset_(std::move(reset))
		{
		}

		void draw(const ImVec2 pos) override;

	public:
		std::string* var_;

	private:
		std::function<void()> browse_;
		std::string empty_label_;
		std::function<void()> reset_;
	};

	class text_setting final : public setting
	{
	public:
		text_setting(const std::string name, const std::string description, std::string* var)
			: setting(name, description), var_(var)
		{
		}

		void draw(const ImVec2 pos) override;

	public:
		std::string* var_;
	};

	class button_setting : public setting
	{
	public:
		button_setting(const std::string name, const std::string description,
			const std::string text, std::function<void()> on_click)
			: setting(name, description), text_(text), on_click_(on_click)
		{
		}

		void draw(ImVec2 pos) override;
		float control_area_width() const override;

	private:
		std::string text_;
		std::function<void()> on_click_;
	};

	class choice_setting final : public setting
	{
	public:
		struct option
		{
			std::string label, value;
		};

		// var == nullptr draws the control disabled.
		choice_setting(const std::string name, const std::string description,
			std::vector<option> options, std::string* var, std::function<void()> on_change = {})
			: setting(name, description), options_(std::move(options)), var_(var), on_change_(std::move(on_change))
		{
		}

		void draw(const ImVec2 pos) override;

	private:
		std::vector<option> options_;
		std::string* var_;
		std::function<void()> on_change_;
	};

	struct settings_page
	{
		std::string id, title;
		std::vector<setting*> settings{};
	};

	void open_settings();
	void close_settings();
	bool is_open();
	void open_game_settings(const launcher::game& game);
	void draw();
}
