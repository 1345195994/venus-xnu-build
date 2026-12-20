/*
 * libvenus-boot.dylib: minimal root launcher injected into configd by XNU
 * (0221-venus-wireless-debug-support.patch) when present at
 * /usr/local/lib/libvenus-boot.dylib.
 *
 * Immediately clears DYLD_INSERT_LIBRARIES so neither child processes nor
 * venus-debugd inherit it, then spawns /usr/local/bin/venus-debugd detached
 * and returns without affecting configd.
 */
#include <fcntl.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char **environ;
extern const char *getprogname(void);

#define VENUS_DEBUGD_PATH "/usr/local/bin/venus-debugd"

__attribute__((constructor))
static void
venus_boot_init(void)
{
	const char *prog = getprogname();
	if (prog == NULL || strcmp(prog, "configd") != 0) {
		return;
	}
	unsetenv("DYLD_INSERT_LIBRARIES");
	if (access(VENUS_DEBUGD_PATH, X_OK) != 0) {
		return;
	}

	posix_spawnattr_t attr;
	posix_spawn_file_actions_t fa;
	if (posix_spawnattr_init(&attr) != 0) {
		return;
	}
	(void)posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);

	int have_fa = (posix_spawn_file_actions_init(&fa) == 0);
	if (have_fa) {
		(void)posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
		(void)posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
		(void)posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
	}

	char *argv[] = { (char *)VENUS_DEBUGD_PATH, NULL };
	pid_t pid = 0;
	(void)posix_spawn(&pid, VENUS_DEBUGD_PATH, have_fa ? &fa : NULL, &attr, argv, environ);

	if (have_fa) {
		posix_spawn_file_actions_destroy(&fa);
	}
	posix_spawnattr_destroy(&attr);
}
