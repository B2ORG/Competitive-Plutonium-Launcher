#pragma once

namespace settings
{
	class setting
	{
	public:
		virtual ~setting() = default;
		virtual void draw([[maybe_unused]] const ImVec2 pos) {}

	protected:
		setting(const std::string name, const std::string description)
			: name_(name), description_(description)
		{
		}

	public:
		std::string name_;
		std::string description_;
	};

	class toggle_setting final : public setting
	{
	public:
		toggle_setting(const std::string name, const std::string description, bool* var)
			: setting(name, description), var_(var)
		{
		}

		void draw(const ImVec2 pos) override;

	public:
		bool* var_;
	};

	class directory_setting final : public setting
	{
	public:
		directory_setting(const std::string name, const std::string description, std::string* var)
			: setting(name, description), var_(var)
		{
		}

		void draw(const ImVec2 pos) override;

	public:
		std::string* var_;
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

	struct settings_page
	{
		std::string id, title;
		std::vector<setting*> settings{};
	};

	void open_settings();
	void open_game_settings(const launcher::game& game);
	void draw();
}
