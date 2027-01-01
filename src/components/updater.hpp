#pragma once

namespace updater
{
	struct file_info
	{
		std::string name;
		std::string hash;
	};

	// used for cdn.plutoniummod.com
	struct pluto_cdn_info
	{
		std::string product;
		unsigned int revision;
		std::string base_url;
		std::vector<file_info> files{};
	};

	// used for b2.wtf
	struct self_cdn_info
	{
		std::string version, sha1;
		size_t size;
		std::string url, released_at;
	};

	using progress_callback = std::function<bool(const std::string& status, float fraction)>;

	namespace pluto
	{
#ifdef CPL_MANIFEST_TOOLS
		struct verified_install
		{
			std::filesystem::path root;
			pluto_cdn_info manifest;
		};

		std::shared_ptr<const verified_install> verified_client();
		bool deferred();
#endif
		bool should_ignore(const std::string& name);
		pluto_cdn_info parse_cdn_info(const std::string& data);
		void start(bool blocking = false);
		bool updating();
		bool failed();
		bool needs_recovery();

		// Plutonium core revision of the install (e.g. 5369), 0 while unknown.
		unsigned int revision();
	}

	namespace self
	{
#ifdef CPL_MANIFEST_TOOLS
		void start_check();
		void finish_check();
#endif
		void update_self(const self_cdn_info* info, utils::nt::library& self, const progress_callback& progress = {});
		self_cdn_info* parse_cdn_info(const std::string& data);
		void run(const progress_callback& progress = {});
	}
}
