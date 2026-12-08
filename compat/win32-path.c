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

#include <sys/types.h>

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/*
 * Path translation for native Windows. This file is plain C with no Windows
 * calls so that it can be tested anywhere.
 *
 * tmux is given paths in Windows form with forward slashes ("C:/Users/me").
 * Going the other way, a path from tmux may be:
 *
 * - any Windows form, with either kind of slash;
 * - one of the few Unix paths tmux has compiled in, see win32_unix_paths;
 * - a Windows absolute path which tmux took for a relative one, because it
 *   does not start with a slash, and joined to a directory:
 *   "C:/Users/me/D:/src" means "D:/src". A drive letter can only be the
 *   first component of a path, so this cannot be anything else.
 */

char	*win32_path_in(const char *, const char *(*)(const char *));
void	 win32_path_out(char *);
int	 win32_path_is_absolute(const char *);

static const struct {
	const char	*unix_path;
	int		 prefix;	/* also matches anything below it */
	const char	*variable;	/* environment variable, or NULL */
	const char	*suffix;	/* appended to the variable's value */
	const char	*fallback;	/* used if the variable is not set */
} win32_unix_paths[] = {
	{ "/dev/null", 0, NULL, NULL, "NUL" },
	{ "/dev/tty", 0, NULL, NULL, "CON" },
	{ "/bin/sh", 0, "ComSpec", "", "C:/Windows/System32/cmd.exe" },
	{ "/tmp", 1, "TEMP", "", "C:/Windows/Temp" },
	/*
	 * The system configuration file is beside the program, which can be
	 * trusted as far as the program itself can. Not C:/etc or a
	 * directory in %ProgramData%: any user may create those if they are
	 * not there, and plant a file for every other user's tmux to load.
	 * The name is not a variable: the lookup function knows it.
	 */
	{ "/etc", 1, ":program", "/etc", "C:/Windows/System32/tmux/etc" }
};

static int
win32_is_slash(int ch)
{
	return (ch == '/' || ch == '\\');
}

/* Is this the start of "X:" followed by a slash or the end? */
static int
win32_is_drive(const char *s)
{
	return (isalpha((unsigned char)s[0]) && s[1] == ':' &&
	    (s[2] == '\0' || win32_is_slash(s[2])));
}

/* Is this path absolute for Windows: "X:/...", "//server/..." or "/..."? */
int
win32_path_is_absolute(const char *path)
{
	return (win32_is_drive(path) || win32_is_slash(path[0]));
}

/*
 * Translate a path from tmux into one for Windows. The result is allocated.
 * The lookup function is getenv(), or a stand-in for tests.
 */
char *
win32_path_in(const char *path, const char *(*lookup)(const char *))
{
	const char	*cp, *value, *rest, *base, *suffix;
	char		*out;
	size_t		 len, i;

	/* A drive letter further along is where the path really starts. */
	for (cp = path + strlen(path); cp > path; cp--) {
		if (win32_is_slash(cp[-1]) && win32_is_drive(cp)) {
			path = cp;
			break;
		}
	}

	for (i = 0; i < sizeof win32_unix_paths / sizeof win32_unix_paths[0];
	    i++) {
		len = strlen(win32_unix_paths[i].unix_path);
		if (strncmp(path, win32_unix_paths[i].unix_path, len) != 0)
			continue;
		rest = path + len;
		if (*rest != '\0' &&
		    (!win32_unix_paths[i].prefix || *rest != '/'))
			continue;

		value = NULL;
		if (win32_unix_paths[i].variable != NULL)
			value = lookup(win32_unix_paths[i].variable);
		if (value != NULL && *value != '\0') {
			base = value;
			suffix = win32_unix_paths[i].suffix;
		} else {
			base = win32_unix_paths[i].fallback;
			suffix = "";
		}

		/* The variable's value may end with a slash, as TEMP does. */
		len = strlen(base);
		while (len > 3 && win32_is_slash(base[len - 1]))
			len--;
		out = malloc(len + strlen(suffix) + strlen(rest) + 1);
		if (out == NULL)
			return (NULL);
		memcpy(out, base, len);
		strcpy(out + len, suffix);
		strcat(out, rest);
		return (out);
	}

	return (strdup(path));
}

/* Change a path from Windows into the form tmux is given, in place. */
void
win32_path_out(char *path)
{
	char	*cp;

	/* "\\?\C:\x" is "C:\x" and "\\?\UNC\server\x" is "\\server\x". */
	if (strncmp(path, "\\\\?\\UNC\\", 8) == 0) {
		memmove(path + 2, path + 8, strlen(path + 8) + 1);
	} else if (strncmp(path, "\\\\?\\", 4) == 0 && win32_is_drive(path + 4))
		memmove(path, path + 4, strlen(path + 4) + 1);

	for (cp = path; *cp != '\0'; cp++) {
		if (*cp == '\\')
			*cp = '/';
	}
	if (win32_is_drive(path))
		path[0] = toupper((unsigned char)path[0]);
}
