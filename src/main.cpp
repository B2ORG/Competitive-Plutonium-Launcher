#include <std_include.hpp>

#include "components/pluto_updater.hpp"
#include "components/bootstrapper.hpp"

int main()
{
	// don't error out when the updater fails
	try
	{
		components::pluto_updater::run();
	}
	catch (const std::exception& e)
	{
		printf("Failed to check for Competitive Plutonium updates: %s\n", e.what());
	}

	try
	{
		components::bootstrapper::rename();
		components::bootstrapper::run();
	}
	catch (const std::exception& e)
	{
		MessageBoxA(NULL, e.what(), "Error", MB_OK | MB_ICONERROR);
	}

	return 0;
}
