/*
 * Copyright (c) 2026 Aditya Merchant <adityamerchant08@gmail.com>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING
 * OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/*
 * Test of compat/win32-misc.c on Windows: users, the environment, time,
 * uname and glob.
 */

#include <ctype.h>
#include <glob.h>
#include <langinfo.h>
#include <pwd.h>
#include <sys/utsname.h>
#include <time.h>

#include "win-test.h"

extern char	**environ;

/* As cmd_source_file_quote_for_glob() in cmd-source-file.c. */
static char *
quote_for_glob(const char *path)
{
	char		*quoted = malloc(2 * strlen(path) + 1), *q = quoted;
	const char	*p = path;

	while (*p != '\0') {
		if ((u_char)*p < 128 && !isalnum((u_char)*p) && *p != '/')
			*q++ = '\\';
		*q++ = *p++;
	}
	*q = '\0';
	return (quoted);
}

static void
touch(const char *dir, const char *name)
{
	char	 path[PATH_MAX];
	FILE	*f;

	snprintf(path, sizeof path, "%s/%s", dir, name);
	if ((f = fopen(path, "wb")) == NULL) {
		CHECK(0, "create %s: %s", path, strerror(errno));
		return;
	}
	fclose(f);
}

static const char *
base(const char *path)
{
	const char	*slash = strrchr(path, '/');

	return (slash == NULL ? path : slash + 1);
}

/* Check that a pattern gives exactly these names, in this order. */
static void
check_glob(const char *what, const char *pattern, int want, ...)
{
	glob_t		 g;
	va_list		 ap;
	const char	*name;
	size_t		 i;
	int		 result, ok = 1;

	result = glob(pattern, 0, NULL, &g);
	if (result != want) {
		CHECK(0, "glob %s: %s gave %d, want %d", what, pattern, result,
		    want);
		if (result == 0)
			globfree(&g);
		return;
	}
	if (result != 0) {
		CHECK(1, "glob %s: no match", what);
		return;
	}
	va_start(ap, want);
	for (i = 0; (name = va_arg(ap, const char *)) != NULL; i++) {
		if (i >= g.gl_pathc || strcmp(base(g.gl_pathv[i]), name) != 0)
			ok = 0;
	}
	va_end(ap);
	if (i != g.gl_pathc)
		ok = 0;
	CHECK(ok, "glob %s: %s gave %u paths", what, pattern,
	    (u_int)g.gl_pathc);
	if (!ok) {
		for (i = 0; i < g.gl_pathc; i++)
			NOTE("  got %s", g.gl_pathv[i]);
	}
	/* Every path found must be one that can be opened as it is. */
	for (i = 0; i < g.gl_pathc; i++) {
		if (access(g.gl_pathv[i], F_OK) != 0)
			CHECK(0, "glob %s: cannot reach %s", what,
			    g.gl_pathv[i]);
	}
	globfree(&g);
}

static void
test_glob(void)
{
	const char	*dir = test_dir("misc");
	char		 native[PATH_MAX], pattern[PATH_MAX * 2], *quoted, *cp;
	char		 backslashed[PATH_MAX];

	CHECK(mkdir(dir, 0700) == 0, "mkdir %s", dir);
	CHECK(realpath(dir, native) != NULL, "realpath %s is %s", dir, native);
	touch(dir, "a.conf");
	touch(dir, "b.conf");
	touch(dir, "c.txt");
	touch(dir, ".hidden.conf");
	touch(dir, "with space.conf");
	snprintf(pattern, sizeof pattern, "%s/sub", dir);
	CHECK(mkdir(pattern, 0755) == 0, "mkdir sub");
	touch(pattern, "d.conf");

	snprintf(pattern, sizeof pattern, "%s/*.conf", dir);
	check_glob("unix path", pattern, 0, "a.conf", "b.conf",
	    "with space.conf", NULL);
	snprintf(pattern, sizeof pattern, "%s/*.conf", native);
	check_glob("native path", pattern, 0, "a.conf", "b.conf",
	    "with space.conf", NULL);
	snprintf(pattern, sizeof pattern, "%s/*.CONF", native);
	check_glob("case", pattern, 0, "a.conf", "b.conf", "with space.conf",
	    NULL);
	snprintf(pattern, sizeof pattern, "%s/*/d.conf", native);
	check_glob("directory wildcard", pattern, 0, "d.conf", NULL);
	snprintf(pattern, sizeof pattern, "%s/[ab].c?nf", native);
	check_glob("class and ?", pattern, 0, "a.conf", "b.conf", NULL);
	snprintf(pattern, sizeof pattern, "%s/.*.conf", native);
	check_glob("leading dot", pattern, 0, ".hidden.conf", NULL);
	snprintf(pattern, sizeof pattern, "%s/a.conf", native);
	check_glob("no wildcard", pattern, 0, "a.conf", NULL);
	snprintf(pattern, sizeof pattern, "%s/missing.conf", native);
	check_glob("no wildcard, missing", pattern, GLOB_NOMATCH);
	snprintf(pattern, sizeof pattern, "%s/z*", native);
	check_glob("no match", pattern, GLOB_NOMATCH);
	snprintf(pattern, sizeof pattern, "%s/nodir/*", native);
	check_glob("missing directory", pattern, GLOB_NOMATCH);

	/* What tmux makes of "source *.conf" in that directory. */
	quoted = quote_for_glob(native);
	snprintf(pattern, sizeof pattern, "%s/*.conf", quoted);
	check_glob("quoted directory", pattern, 0, "a.conf", "b.conf",
	    "with space.conf", NULL);
	snprintf(pattern, sizeof pattern, "%s/with\\ space.conf", quoted);
	check_glob("quoted name", pattern, 0, "with space.conf", NULL);

	/* And of "source C:\dir\*.conf": joined onto the directory. */
	strlcpy(backslashed, native, sizeof backslashed);
	for (cp = backslashed; *cp != '\0'; cp++) {
		if (*cp == '/')
			*cp = '\\';
	}
	snprintf(pattern, sizeof pattern, "%s/%s\\*.conf", quoted,
	    backslashed);
	check_glob("joined, backslashes", pattern, 0, "a.conf", "b.conf",
	    "with space.conf", NULL);
	snprintf(pattern, sizeof pattern, "%s/%s/sub/*.conf", quoted, native);
	check_glob("joined, slashes", pattern, 0, "d.conf", NULL);
	free(quoted);

	/* Relative to the current directory. */
	CHECK(chdir(dir) == 0, "chdir %s", dir);
	check_glob("relative", "*.txt", 0, "c.txt", NULL);
	check_glob("relative directory", "sub/*", 0, "d.conf", NULL);
	CHECK(chdir("/tmp") == 0, "chdir /tmp");
}

int
main(__unused int argc, char **argv)
{
	struct passwd	*pw;
	struct utsname	 u;
	struct stat	 sb;
	struct tm	 tm;
	time_t		 t = 0;
	char		 buf[64], buf2[PATH_MAX], **ep, *cp;
	FILE		*f;
	int		 upper = 0, other = 0;
	uid_t		 uid;

	test_self = argv[0];
	setvbuf(stdout, NULL, _IONBF, 0);

	CHECK(GetACP() == 65001, "code page is UTF-8 (%u)", GetACP());

	uid = getuid();
	CHECK(uid != 0 && uid != (uid_t)-1, "getuid is %u", uid);
	CHECK(geteuid() == uid && getgid() == uid, "geteuid and getgid");

	pw = getpwuid(uid);
	CHECK(pw != NULL, "getpwuid");
	if (pw != NULL) {
		NOTE("name %s, home %s, shell %s", pw->pw_name, pw->pw_dir,
		    pw->pw_shell);
		CHECK(*pw->pw_name != '\0', "user name");
		CHECK(strchr(pw->pw_dir, '\\') == NULL &&
		    stat(pw->pw_dir, &sb) == 0 && S_ISDIR(sb.st_mode),
		    "home is a directory with forward slashes");
		CHECK(strchr(pw->pw_shell, '\\') == NULL &&
		    stat(pw->pw_shell, &sb) == 0 && S_ISREG(sb.st_mode) &&
		    (sb.st_mode & S_IXUSR), "shell is a program (mode %o)",
		    sb.st_mode);
		CHECK(access(pw->pw_shell, X_OK) == 0, "shell passes access");
		CHECK(getpwnam(pw->pw_name) != NULL, "getpwnam of own name");
	}
	CHECK(getpwuid(uid + 1) == NULL, "getpwuid of another user");
	CHECK(getpwnam("no-such-user-here") == NULL, "getpwnam of nobody");

	for (ep = environ; *ep != NULL; ep++) {
		if (strncmp(*ep, "PATH=", 5) == 0)
			upper++;
		else if (_strnicmp(*ep, "PATH=", 5) == 0)
			other++;
	}
	CHECK(upper == 1 && other == 0, "PATH is spelled PATH (%d, %d)",
	    upper, other);
	CHECK(getenv("PATH") != NULL && *getenv("PATH") != '\0', "getenv PATH");

	CHECK(setenv("TMUX_TEST_A", "one", 1) == 0 &&
	    strcmp(getenv("TMUX_TEST_A"), "one") == 0, "setenv");
	CHECK(setenv("TMUX_TEST_A", "two", 0) == 0 &&
	    strcmp(getenv("TMUX_TEST_A"), "one") == 0, "setenv, no overwrite");
	CHECK(setenv("TMUX_TEST_A", "two", 1) == 0 &&
	    strcmp(getenv("TMUX_TEST_A"), "two") == 0, "setenv, overwrite");
	upper = 0;
	for (ep = environ; *ep != NULL; ep++) {
		if (strcmp(*ep, "TMUX_TEST_A=two") == 0)
			upper++;
	}
	CHECK(upper == 1, "setenv shows in environ");
	CHECK(unsetenv("TMUX_TEST_A") == 0 && getenv("TMUX_TEST_A") == NULL,
	    "unsetenv");
	CHECK(setenv("A=B", "x", 1) == -1 && errno == EINVAL, "setenv A=B");

	/* With no locale set, tmux is told that its terminal is UTF-8. */
	unsetenv("LC_ALL");
	unsetenv("LC_CTYPE");
	unsetenv("LANG");
	CHECK(getenv("LANG") != NULL && strcmp(getenv("LANG"), "C.UTF-8") == 0,
	    "LANG with no locale set");
	CHECK(getenv("LC_ALL") == NULL && getenv("LC_CTYPE") == NULL,
	    "LC_ALL and LC_CTYPE with no locale set");
	CHECK(GetEnvironmentVariableA("LANG", NULL, 0) == 0 &&
	    GetLastError() == ERROR_ENVVAR_NOT_FOUND,
	    "LANG is not put into the environment");
	setenv("LC_CTYPE", "C", 1);
	CHECK(getenv("LANG") == NULL, "LANG when LC_CTYPE is set");
	unsetenv("LC_CTYPE");
	setenv("LC_ALL", "C", 1);
	CHECK(getenv("LANG") == NULL, "LANG when LC_ALL is set");
	unsetenv("LC_ALL");
	setenv("LANG", "fr_FR", 1);
	CHECK(strcmp(getenv("LANG"), "fr_FR") == 0, "LANG when it is set");
	unsetenv("LANG");

	CHECK(uname(&u) == 0, "uname");
	NOTE("uname: %s %s %s %s %s", u.sysname, u.nodename, u.release,
	    u.version, u.machine);
	CHECK(strcmp(u.sysname, "Windows") == 0 && *u.nodename != '\0' &&
	    atoi(u.release) >= 10 && atoi(u.version) > 10000 &&
	    strcmp(u.machine, "unknown") != 0, "uname fields");

	CHECK(gmtime_r(&t, &tm) == &tm && tm.tm_year == 70 && tm.tm_mday == 1,
	    "gmtime_r");
	t = 86400 * 365;
	CHECK(localtime_r(&t, &tm) == &tm && tm.tm_year == 71, "localtime_r");
	CHECK(ctime_r(&t, buf) == buf && strlen(buf) == 25 && buf[24] == '\n',
	    "ctime_r");
	CHECK(strcmp(nl_langinfo(CODESET), "UTF-8") == 0, "nl_langinfo");
	CHECK(getpagesize() >= 4096, "getpagesize is %d", getpagesize());
	CHECK(strcmp(strsignal(SIGHUP), "Hangup") == 0 &&
	    strcmp(strsignal(SIGTERM), "Terminated") == 0, "strsignal");

	CHECK(fnmatch("*.conf", "a.conf", 0) == 0 &&
	    fnmatch("*.conf", "a.txt", 0) == FNM_NOMATCH &&
	    fnmatch("A*", "abc", FNM_CASEFOLD) == 0, "fnmatch");

	/* The system configuration file is beside the program. */
	if (GetModuleFileNameA(NULL, buf2, sizeof buf2) != 0 &&
	    (cp = strrchr(buf2, '\\')) != NULL) {
		strlcpy(cp, "\\etc", sizeof buf2 - (cp - buf2));
		CHECK(access("/etc/tmux.conf", F_OK) == -1 && errno == ENOENT,
		    "no /etc/tmux.conf to begin with");
		CreateDirectoryA(buf2, NULL);
		strlcat(buf2, "\\tmux.conf", sizeof buf2);
		if ((f = fopen(buf2, "wb")) != NULL)
			fclose(f);
		CHECK(access("/etc/tmux.conf", F_OK) == 0,
		    "/etc/tmux.conf is etc/tmux.conf beside the program");
		unlink(buf2);
	}

	test_glob();
	return (test_done());
}
