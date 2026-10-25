#include <std_include.hpp>

#include "launcher.hpp"

int main()
{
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
