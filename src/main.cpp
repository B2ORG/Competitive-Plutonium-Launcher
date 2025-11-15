#include <std_include.hpp>

#include "components/pluto_updater.hpp"
#include "components/bootstrapper.hpp"

int main()
{
	try
	{
		components::pluto_updater::run();
		components::bootstrapper::rename();
		components::bootstrapper::run();
	}
	catch (const std::exception& e)
	{
		MessageBoxA(NULL, e.what(), "Error", MB_OK | MB_ICONERROR);
	}

	return 0;
}
