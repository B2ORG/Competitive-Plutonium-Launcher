#include <std_include.hpp>

#include "launcher.hpp"
#include "components/headless.hpp"

int main()
{
	// Steam shortcuts pass the game and profile to headless mode.
	for (auto i = 1; i < __argc; ++i)
	{
		if (!std::strcmp(__argv[i], "--headless"))
		{
			return headless::run(__argc - i - 1, __argv + i + 1);
		}
	}

	auto* l = launcher::get();

	if (!l->on_startup())
	{
		return -1;
	}

	l->on_shutdown();

	return 0;
}

int __stdcall WinMain(HINSTANCE, HINSTANCE, PSTR, int)
{
	return main();
}
