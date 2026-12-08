/*
 * Unit test for compat/win32-path.c. Plain C: builds and runs anywhere.
 * cc -o path-test regress/win32/path-test.c compat/win32-path.c && ./path-test
 */
#include <sys/types.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char	*win32_path_in(const char *, const char *(*)(const char *));
void	 win32_path_out(char *);
int	 win32_path_is_absolute(const char *);

static int	failed;

static const char *
env_set(const char *name)
{
	if (strcmp(name, "ComSpec") == 0)
		return ("C:\\WINDOWS\\system32\\cmd.exe");
	if (strcmp(name, "TEMP") == 0)
		return ("C:\\Users\\me\\AppData\\Local\\Temp\\");
	if (strcmp(name, ":program") == 0)
		return ("C:\\Program Files\\tmux");
	return (NULL);
}

static const char *
env_empty(const char *name)
{
	(void)name;
	return (NULL);
}

static void
check_in(const char *path, const char *(*lookup)(const char *),
    const char *want)
{
	char	*got = win32_path_in(path, lookup);

	if (got == NULL || strcmp(got, want) != 0) {
		printf("FAIL in  %-34s got %s, want %s\n", path,
		    got == NULL ? "(null)" : got, want);
		failed++;
	}
	free(got);
}

static void
check_out(const char *path, const char *want)
{
	char	buf[256];

	snprintf(buf, sizeof buf, "%s", path);
	win32_path_out(buf);
	if (strcmp(buf, want) != 0) {
		printf("FAIL out %-34s got %s, want %s\n", path, buf, want);
		failed++;
	}
}

static void
check_abs(const char *path, int want)
{
	if (win32_path_is_absolute(path) != want) {
		printf("FAIL abs %s, want %d\n", path, want);
		failed++;
	}
}

int
main(void)
{
	/* Windows forms pass through untouched. */
	check_in("C:/Users/me", env_set, "C:/Users/me");
	check_in("C:\\Users\\me", env_set, "C:\\Users\\me");
	check_in("relative/file", env_set, "relative/file");
	check_in("file.txt", env_set, "file.txt");
	check_in("", env_set, "");
	check_in("//server/share/x", env_set, "//server/share/x");
	check_in("C:", env_set, "C:");

	/* An absolute path that tmux joined to a directory. */
	check_in("C:/Users/me/D:/src", env_set, "D:/src");
	check_in("C:/Users/me/D:\\src\\x", env_set, "D:\\src\\x");
	check_in("C:\\cwd/c:/a/b", env_set, "c:/a/b");
	check_in("C:/a/D:/b/E:/c", env_set, "E:/c");
	check_in("C:/Users/me/D:", env_set, "D:");
	/* Not drive letters: more than one letter, or not a whole component. */
	check_in("C:/a/file:stream", env_set, "C:/a/file:stream");
	check_in("C:/a/xD:/b", env_set, "C:/a/xD:/b");
	check_in("C:/a/D:b", env_set, "C:/a/D:b");

	/* The Unix paths tmux has compiled in. */
	check_in("/dev/null", env_set, "NUL");
	check_in("/dev/tty", env_set, "CON");
	check_in("/dev/nullx", env_set, "/dev/nullx");
	check_in("/dev/null/x", env_set, "/dev/null/x");
	check_in("/bin/sh", env_set, "C:\\WINDOWS\\system32\\cmd.exe");
	check_in("/bin/sh", env_empty, "C:/Windows/System32/cmd.exe");
	check_in("/bin/shx", env_set, "/bin/shx");
	check_in("/tmp", env_set, "C:\\Users\\me\\AppData\\Local\\Temp");
	check_in("/tmp/", env_set, "C:\\Users\\me\\AppData\\Local\\Temp/");
	check_in("/tmp/tmux-1001/default", env_set,
	    "C:\\Users\\me\\AppData\\Local\\Temp/tmux-1001/default");
	check_in("/tmp/x", env_empty, "C:/Windows/Temp/x");
	check_in("/tmpx", env_set, "/tmpx");
	check_in("/etc/tmux.conf", env_set,
	    "C:\\Program Files\\tmux/etc/tmux.conf");
	check_in("/etc/tmux.conf", env_empty,
	    "C:/Windows/System32/tmux/etc/tmux.conf");
	check_in("/etcetera", env_set, "/etcetera");
	check_in("/usr/bin/vi", env_set, "/usr/bin/vi");

	/* What tmux is given. */
	check_out("C:\\Users\\me", "C:/Users/me");
	check_out("c:\\Users\\me", "C:/Users/me");
	check_out("C:/Users/me", "C:/Users/me");
	check_out("\\\\?\\C:\\Users\\me", "C:/Users/me");
	check_out("\\\\server\\share\\x", "//server/share/x");
	check_out("\\\\?\\UNC\\server\\share", "//server/share");
	check_out("relative\\x", "relative/x");
	check_out("", "");

	check_abs("C:/x", 1);
	check_abs("C:\\x", 1);
	check_abs("C:", 1);
	check_abs("/x", 1);
	check_abs("\\\\server\\x", 1);
	check_abs("x", 0);
	check_abs("x/y", 0);
	check_abs("C:x", 0);
	check_abs("", 0);

	printf("path-test: %s (%d failed)\n", failed ? "FAILED" : "ok", failed);
	return (failed != 0);
}
