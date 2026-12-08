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

#define WIN32_NO_RENAME

#include <sys/types.h>

#include <ctype.h>
#include <dirent.h>
#include <fnmatch.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>

#include "compat.h"
#include "win32-internal.h"

/*
 * Small pieces of libc for native Windows: users, the environment, time,
 * uname and glob. Strings are UTF-8 throughout: the program's manifest makes
 * that the code page for the C runtime and for the "A" Windows functions.
 */

char	**environ;

/*
 * The environment. Windows names are not case sensitive but tmux's are, and
 * it looks for PATH, which Windows usually spells Path. Rename it once so
 * tmux and Windows agree on one variable.
 */
void
win32_environ_init(void)
{
	char	*path, *copy;

	if (getenv("PATH") != NULL) {
		path = getenv("PATH");
		if ((copy = strdup(path)) != NULL) {
			_putenv_s("PATH", "");
			_putenv_s("PATH", copy);
			free(copy);
		}
	}
	environ = _environ;
}

int
win32_setenv(const char *name, const char *value, int overwrite)
{
	errno_t	error;

	if (name == NULL || *name == '\0' || strchr(name, '=') != NULL) {
		errno = EINVAL;
		return (-1);
	}
	if (!overwrite && getenv(name) != NULL)
		return (0);
	/*
	 * An empty value removes a variable on Windows, so a variable cannot
	 * be set to the empty string here. tmux does not rely on that.
	 */
	error = _putenv_s(name, value);
	environ = _environ;
	if (error != 0) {
		errno = error;
		return (-1);
	}
	return (0);
}

int
win32_unsetenv(const char *name)
{
	if (name == NULL || *name == '\0' || strchr(name, '=') != NULL) {
		errno = EINVAL;
		return (-1);
	}
	_putenv_s(name, "");
	environ = _environ;
	return (0);
}

/*
 * Users. The user ID is the last part of the user's security identifier
 * (1001 and so on), which is what makes one account different from another
 * on the same machine or domain.
 */
/* Who nobody is: no file or process ever has this owner. */
#define WIN32_UID_NOBODY	((uid_t)0xfffffffe)

static TOKEN_USER	*win32_user;

static void
win32_user_init(void)
{
	static int	 done;
	HANDLE		 token;
	DWORD		 size = 0;

	if (done)
		return;
	done = 1;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
		return;
	GetTokenInformation(token, TokenUser, NULL, 0, &size);
	if (size != 0 && (win32_user = malloc(size)) != NULL &&
	    !GetTokenInformation(token, TokenUser, win32_user, size, &size)) {
		free(win32_user);
		win32_user = NULL;
	}
	CloseHandle(token);
}

/*
 * The user ID for a security identifier. Ours is the last number of our own
 * identifier. Another account's is its last number too, but two accounts
 * from different machines or domains can end with the same number, and
 * those must never be taken for one another.
 */
uid_t
win32_sid_uid(void *sid)
{
	uid_t	uid, mine;

	win32_user_init();
	if (win32_user == NULL || sid == NULL || !IsValidSid(sid))
		return (WIN32_UID_NOBODY);
	mine = *GetSidSubAuthority(win32_user->User.Sid,
	    *GetSidSubAuthorityCount(win32_user->User.Sid) - 1);
	if (EqualSid(sid, win32_user->User.Sid))
		return (mine);
	uid = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
	if (uid == mine)
		uid ^= 0x80000000;
	return (uid);
}

uid_t
getuid(void)
{
	win32_user_init();
	if (win32_user == NULL)
		return (WIN32_UID_NOBODY);
	return (win32_sid_uid(win32_user->User.Sid));
}

uid_t
geteuid(void)
{
	return (getuid());
}

gid_t
getgid(void)
{
	return (getuid());
}

gid_t
getegid(void)
{
	return (getuid());
}

struct passwd *
getpwuid(uid_t uid)
{
	static struct passwd	 pw;
	static char		 name[256], dir[PATH_MAX], shell[PATH_MAX];
	const char		*s;
	char			*path;
	DWORD			 size = sizeof name;

	if (uid != getuid())
		return (NULL);

	if (!GetUserNameA(name, &size))
		strlcpy(name, "unknown", sizeof name);

	if ((s = getenv("USERPROFILE")) == NULL || *s == '\0')
		s = "C:/";
	strlcpy(dir, s, sizeof dir);
	win32_path_out(dir);

	/* The command interpreter is the one shell that is always there. */
	if ((path = win32_path_in("/bin/sh", win32_path_env)) != NULL) {
		strlcpy(shell, path, sizeof shell);
		free(path);
	}
	win32_path_out(shell);

	pw.pw_name = name;
	pw.pw_uid = uid;
	pw.pw_gid = uid;
	pw.pw_dir = dir;
	pw.pw_shell = shell;
	return (&pw);
}

struct passwd *
getpwnam(const char *name)
{
	struct passwd	*pw;

	if ((pw = getpwuid(getuid())) == NULL)
		return (NULL);
	if (_stricmp(pw->pw_name, name) != 0)
		return (NULL);
	return (pw);
}

struct group *
getgrgid(__unused gid_t gid)
{
	return (NULL);
}

struct group *
getgrnam(__unused const char *name)
{
	return (NULL);
}

/*
 * tmux takes it from LC_ALL, LC_CTYPE or LANG whether its terminal is a UTF-8
 * one. Nothing sets them on Windows, where the answer is always yes: the
 * console is written as UTF-16 whatever its code page is. So when none of
 * the three is set LANG reads as a UTF-8 locale. Only tmux is told this, it
 * is not put into the environment for the programs tmux starts, some of
 * which would change the language of their messages.
 */
char *
win32_getenv(const char *name)
{
	static char		 lang[] = "C.UTF-8";
	static const char	*others[] = { "LC_ALL", "LC_CTYPE" };
	char			*value;
	u_int			 i;

	value = getenv(name);
	if (strcmp(name, "LANG") != 0 || (value != NULL && *value != '\0'))
		return (value);
	for (i = 0; i < nitems(others); i++) {
		if ((value = getenv(others[i])) != NULL && *value != '\0')
			return (NULL);
	}
	return (lang);
}

/*
 * getenv() with the type win32_path_in() wants, and one name that is not
 * a variable: the directory the program is in.
 */
const char *
win32_path_env(const char *name)
{
	static char	 program[PATH_MAX];
	char		*slash;
	DWORD		 n;

	if (strcmp(name, ":program") != 0)
		return (getenv(name));
	if (*program == '\0') {
		n = GetModuleFileNameA(NULL, program, sizeof program);
		if (n == 0 || n >= sizeof program ||
		    (slash = strrchr(program, '\\')) == NULL) {
			*program = '\0';
			return (NULL);
		}
		*slash = '\0';
	}
	return (program);
}

/*
 * Time.
 */
struct tm *
win32_localtime_r(const time_t *t, struct tm *tm)
{
	if (localtime_s(tm, t) != 0)
		return (NULL);
	return (tm);
}

struct tm *
win32_gmtime_r(const time_t *t, struct tm *tm)
{
	if (gmtime_s(tm, t) != 0)
		return (NULL);
	return (tm);
}

char *
win32_ctime_r(const time_t *t, char *buf)
{
	if (ctime_s(buf, 26, t) != 0)
		return (NULL);
	return (buf);
}

/*
 * The system.
 */
int
uname(struct utsname *u)
{
	typedef LONG (WINAPI *rtl_get_version)(OSVERSIONINFOW *);
	rtl_get_version	 fn;
	OSVERSIONINFOW	 vi;
	SYSTEM_INFO	 si;
	DWORD		 size = sizeof u->nodename;

	memset(u, 0, sizeof *u);
	strlcpy(u->sysname, "Windows", sizeof u->sysname);
	if (!GetComputerNameA(u->nodename, &size))
		strlcpy(u->nodename, "localhost", sizeof u->nodename);

	/* GetVersionEx() lies to programs without a manifest entry. */
	memset(&vi, 0, sizeof vi);
	vi.dwOSVersionInfoSize = sizeof vi;
	fn = (rtl_get_version)(void *)GetProcAddress(
	    GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
	if (fn != NULL && fn(&vi) == 0) {
		snprintf(u->release, sizeof u->release, "%lu.%lu",
		    vi.dwMajorVersion, vi.dwMinorVersion);
		snprintf(u->version, sizeof u->version, "%lu",
		    vi.dwBuildNumber);
	}

	GetNativeSystemInfo(&si);
	switch (si.wProcessorArchitecture) {
	case PROCESSOR_ARCHITECTURE_ARM64:
		strlcpy(u->machine, "arm64", sizeof u->machine);
		break;
	case PROCESSOR_ARCHITECTURE_AMD64:
		strlcpy(u->machine, "x86_64", sizeof u->machine);
		break;
	default:
		strlcpy(u->machine, "unknown", sizeof u->machine);
		break;
	}
	return (0);
}

char *
nl_langinfo(__unused int item)
{
	static char	codeset[] = "UTF-8";

	return (codeset);
}

int
getpagesize(void)
{
	SYSTEM_INFO	si;

	GetSystemInfo(&si);
	return (si.dwPageSize);
}

char *
strsignal(int signo)
{
	static const struct {
		int		 signo;
		const char	*name;
	} names[] = {
		{ SIGHUP, "Hangup" },
		{ SIGINT, "Interrupt" },
		{ SIGQUIT, "Quit" },
		{ SIGKILL, "Killed" },
		{ SIGSEGV, "Segmentation fault" },
		{ SIGPIPE, "Broken pipe" },
		{ SIGTERM, "Terminated" },
		{ SIGABRT, "Abort" }
	};
	static char	buf[32];
	u_int		i;

	for (i = 0; i < sizeof names / sizeof names[0]; i++) {
		if (names[i].signo == signo) {
			strlcpy(buf, names[i].name, sizeof buf);
			return (buf);
		}
	}
	snprintf(buf, sizeof buf, "Signal %d", signo);
	return (buf);
}

/*
 * glob(). Only what tmux asks of it: no flags and no error function.
 *
 * A backslash quotes the next character, as it should, except in a pattern
 * that tmux has joined onto a directory even though it is an absolute
 * Windows path ("C\:/Users/me/C:\conf\*.conf", see win32-path.c). What
 * follows the last drive letter is then exactly what the user typed, where a
 * backslash can only be meant to separate directories.
 */
static int
win32_glob_add(glob_t *g, const char *path)
{
	char	**pathv;

	pathv = reallocarray(g->gl_pathv, g->gl_pathc + 2, sizeof *pathv);
	if (pathv == NULL)
		return (GLOB_NOSPACE);
	g->gl_pathv = pathv;
	if ((g->gl_pathv[g->gl_pathc] = strdup(path)) == NULL)
		return (GLOB_NOSPACE);
	g->gl_pathv[++g->gl_pathc] = NULL;
	return (0);
}

static int
win32_glob_has_magic(const char *s, size_t len)
{
	size_t	i;

	for (i = 0; i < len; i++) {
		if (s[i] == '\\' && i + 1 < len)
			i++;
		else if (s[i] == '*' || s[i] == '?' || s[i] == '[')
			return (1);
	}
	return (0);
}

/* Remove the backslashes that quote characters. */
static void
win32_glob_unquote(char *s)
{
	char	*out = s;

	for (; *s != '\0'; s++) {
		if (*s == '\\' && s[1] != '\0')
			s++;
		*out++ = *s;
	}
	*out = '\0';
}

static int
win32_glob_compare(const void *a, const void *b)
{
	return (strcmp(*(char *const *)a, *(char *const *)b));
}

/* Expand the pattern from its next component, under the directory so far. */
static int
win32_glob_walk(glob_t *g, const char *dir, const char *pattern)
{
	const char	*end, *next;
	char		*name = NULL, *path = NULL;
	struct dirent	*de;
	DIR		*d;
	struct win32_stat sb;
	size_t		 len;
	int		 error = 0;

	while (*pattern == '/')
		pattern++;
	if (*pattern == '\0')
		return (win32_glob_add(g, dir));
	if ((end = strchr(pattern, '/')) == NULL)
		end = pattern + strlen(pattern);
	len = end - pattern;
	next = end;

	if ((name = strndup(pattern, len)) == NULL)
		return (GLOB_NOSPACE);

	if (!win32_glob_has_magic(pattern, len)) {
		win32_glob_unquote(name);
		if (asprintf(&path, "%s%s%s", dir,
		    *dir == '\0' || dir[strlen(dir) - 1] == '/' ? "" : "/",
		    name) == -1) {
			free(name);
			return (GLOB_NOSPACE);
		}
		if (*next != '\0' || win32_stat(path, &sb) == 0)
			error = win32_glob_walk(g, path, next);
		free(path);
		free(name);
		return (error);
	}

	/* The directory may be one of the Unix paths, such as /tmp. */
	if ((path = win32_path_in(*dir == '\0' ? "." : dir,
	    win32_path_env)) == NULL) {
		free(name);
		return (GLOB_NOSPACE);
	}
	d = opendir(path);
	free(path);
	if (d == NULL) {
		free(name);
		return (0);
	}
	while (error == 0 && (de = readdir(d)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 ||
		    strcmp(de->d_name, "..") == 0)
			continue;
		if (fnmatch(name, de->d_name, FNM_PERIOD|FNM_CASEFOLD) != 0)
			continue;
		if (asprintf(&path, "%s%s%s", dir,
		    *dir == '\0' || dir[strlen(dir) - 1] == '/' ? "" : "/",
		    de->d_name) == -1) {
			error = GLOB_NOSPACE;
			break;
		}
		if (*next == '\0' ||
		    (win32_stat(path, &sb) == 0 && S_ISDIR(sb.st_mode)))
			error = win32_glob_walk(g, path, next);
		free(path);
	}
	closedir(d);
	free(name);
	return (error);
}

int
glob(const char *pattern, __unused int flags,
    __unused int (*errfunc)(const char *, int), glob_t *g)
{
	const char	*cp, *start = pattern;
	char		*copy, *p, *dir;
	size_t		 skip = 0;
	int		 error;

	memset(g, 0, sizeof *g);

	/* A drive letter further along is where the pattern really starts. */
	for (cp = pattern + strlen(pattern); cp > pattern; cp--) {
		if ((cp[-1] == '/' || cp[-1] == '\\') &&
		    isalpha((u_char)cp[0]) && cp[1] == ':' &&
		    (cp[2] == '\0' || cp[2] == '/' || cp[2] == '\\')) {
			start = cp;
			break;
		}
	}
	if ((copy = strdup(start)) == NULL)
		return (GLOB_NOSPACE);
	if (start != pattern) {
		for (p = copy; *p != '\0'; p++) {
			if (*p == '\\')
				*p = '/';
		}
	}

	/*
	 * The directory to start from: "C:/", "//", "/" or none. tmux quotes
	 * the colon of a directory it joins on ("C\:/").
	 */
	p = copy;
	if (isalpha((u_char)p[0]) && p[1] == '\\' && p[2] == ':')
		memmove(p + 1, p + 2, strlen(p + 2) + 1);
	if (isalpha((u_char)p[0]) && p[1] == ':')
		skip = 2;
	while (p[skip] == '/')
		skip++;
	if ((dir = strndup(p, skip)) == NULL) {
		free(copy);
		return (GLOB_NOSPACE);
	}

	error = win32_glob_walk(g, dir, p + skip);
	free(dir);
	free(copy);

	if (error != 0) {
		globfree(g);
		return (error);
	}
	if (g->gl_pathc == 0)
		return (GLOB_NOMATCH);
	qsort(g->gl_pathv, g->gl_pathc, sizeof *g->gl_pathv,
	    win32_glob_compare);
	return (0);
}

void
globfree(glob_t *g)
{
	size_t	i;

	for (i = 0; i < g->gl_pathc; i++)
		free(g->gl_pathv[i]);
	free(g->gl_pathv);
	memset(g, 0, sizeof *g);
}
