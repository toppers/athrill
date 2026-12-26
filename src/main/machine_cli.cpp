#include "machine_cli.h"

#include <cstdio>
#include <cstring>

bool has_machine_groups(int argc, const char *argv[])
{
	for (int i = 1; i < argc; i++) {
		if (std::strcmp(argv[i], "--machine") == 0) {
			return true;
		}
	}
	return false;
}

#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && defined(ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
#include "machine_modules.h"

bool machine_groups_supported()
{
	return true;
}

int run_machine_groups(int argc, const char *argv[])
{
	return run_machine_modules(argc, argv);
}
#else
bool machine_groups_supported()
{
	return false;
}

int run_machine_groups(int, const char *[])
{
	std::fputs("ERROR: --machine requires a build with ATHRILL_ENABLE_MULTI_INSTANCE=ON "
		"and a target declaring ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE\n", stderr);
	return 1;
}
#endif
