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
 * Test of compat/win32-proc.c on Windows: starting programs on sockets and
 * in pseudo consoles, waitpid, kill, signals through libevent and starting
 * the server.
 *
 *	proc-test			the tests
 *	proc-test args ...		print the arguments, one to a line
 *	proc-test echo			copy standard input to standard output
 *	proc-test exit N		exit with N
 *	proc-test sleep			wait to be killed
 *	proc-test ppid			print the parent process ID
 *	proc-test server path lock	(from win32_spawn_server) be the server
 */

#include "win-test.h"

#include <shellapi.h>

extern char	**environ;
char		 *win32_proc_command_line(char *const *);
int		  win32_proc_runtime(const char *);

static char	  dir[PATH_MAX];

/* Start a program with its input and output on a new socket pair. */
static pid_t
start(struct win32_spawn *sp, int *fd, int with_err)
{
	int	p[2];
	pid_t	pid;

	if (socketpair(AF_UNIX, SOCK_STREAM, PF_UNSPEC, p) != 0)
		return (-1);
	sp->in = sp->out = p[1];
	sp->err = with_err ? p[1] : -1;
	pid = win32_spawn(sp, NULL, NULL, 0);
	close(p[1]);
	if (pid == -1) {
		close(p[0]);
		return (-1);
	}
	*fd = p[0];
	return (pid);
}

/* Read all the output of a program, to the end of the file. */
static char *
output(int fd)
{
	static char	buf[65536];
	ssize_t		n;

	n = test_read_all(fd, buf, sizeof buf - 1, 30000);
	buf[n < 0 ? 0 : n] = '\0';
	return (buf);
}

/* Wait for a child to exit; its status, or -1 after 30 seconds. */
static int
reap(pid_t pid)
{
	int	status = -1, tries;

	for (tries = 0; tries < 3000; tries++) {
		if (waitpid(pid, &status, WNOHANG) == pid)
			return (status);
		Sleep(10);
	}
	return (-1);
}

static int
child(int argc, char **argv)
{
	char	buf[4096];
	int	i, n;

	_setmode(1, _O_BINARY);
	if (strcmp(argv[1], "args") == 0) {
		for (i = 2; i < argc; i++)
			printf("[%s]\n", argv[i]);
		return (0);
	}
	if (strcmp(argv[1], "echo") == 0) {
		fprintf(stderr, "to stderr\n");
		while ((n = _read(0, buf, sizeof buf)) > 0)
			_write(1, buf, n);
		return (0);
	}
	if (strcmp(argv[1], "exit") == 0 && argc == 3)
		return (atoi(argv[2]));
	if (strcmp(argv[1], "sleep") == 0) {
		printf("ready\n");
		fflush(stdout);
		Sleep(60000);
		return (0);
	}
	if (strcmp(argv[1], "ppid") == 0) {
		printf("%ld\n", (long)getppid());
		return (0);
	}
	return (13);
}

/*
 * Arguments that are hard to get through a Windows command line whole.
 */
static const char *hard[] = {
	"plain",
	"two words",
	"",
	"quote\"inside",
	"back\\slash",
	"trailing\\",
	"trailing space\\",
	"\\\\server\\share",
	"a\\\"b",
	"a\\\\\"b",
	"tab\there",
	"%PATH%",
	"^caret&and|pipe<less>more",
	"\303\251\346\227\245",
	"'single'",
	"*.c",
	NULL
};

static void
test_quoting(void)
{
	struct win32_spawn	 sp;
	char			*argv[32], *line, *got, want[4096];
	WCHAR			 wide[8192], **wargv;
	char			 back[1024];
	int			 wargc, i, n = 0, ok = 1, fd;
	pid_t			 pid;

	argv[n++] = test_self;
	argv[n++] = (char *)"args";
	for (i = 0; hard[i] != NULL; i++)
		argv[n++] = (char *)hard[i];
	argv[n] = NULL;

	/* First against the system's own parser. */
	line = win32_proc_command_line(argv);
	CHECK(line != NULL, "command line made");
	MultiByteToWideChar(CP_UTF8, 0, line, -1, wide, nitems(wide));
	wargv = CommandLineToArgvW(wide, &wargc);
	if (wargv == NULL || wargc != n)
		ok = 0;
	for (i = 0; ok && i < n; i++) {
		WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, back,
		    sizeof back, NULL, NULL);
		if (strcmp(back, argv[i]) != 0) {
			NOTE("argument %d: [%s] came back as [%s]", i, argv[i],
			    back);
			ok = 0;
		}
	}
	CHECK(ok, "CommandLineToArgvW gives the arguments back (%d of %d)",
	    wargc, n);
	free(line);

	/* Then against a real program. */
	memset(&sp, 0, sizeof sp);
	sp.argv = argv;
	pid = start(&sp, &fd, 0);
	CHECK(pid > 0, "start a program with arguments");
	if (pid <= 0)
		return;
	got = output(fd);
	*want = '\0';
	for (i = 0; hard[i] != NULL; i++) {
		strlcat(want, "[", sizeof want);
		strlcat(want, hard[i], sizeof want);
		strlcat(want, "]\n", sizeof want);
	}
	CHECK(strcmp(got, want) == 0, "the program gets them all");
	if (strcmp(got, want) != 0)
		NOTE("got: %s", got);
	close(fd);
	CHECK(reap(pid) == 0, "and exits with 0");
}

/*
 * Programs built on Cygwin or MSYS2 read their command line by rules of
 * their own. The shell that comes with Git is one, and a likely choice of
 * shell for tmux.
 */
static void
test_quoting_msys(void)
{
	static const char	*more[] = {
		"[abc]", "@plain", "~", "{a,b}", "back\\\\twice", "$HOME",
		"\\", "a\\ b", "C:\\Program Files\\a file.txt", "c:\\\"x\"",
		"D:plain", "x:\\", "'", "a'b\"c", "\\n%s\\n", "\\a\"*",
		"\\\\\\", "\\x y\\", NULL
	};
	static char		 print[] =
	    "C:/Program Files/Git/usr/bin/printf.exe";
	static char		 shell[] =
	    "C:/Program Files/Git/usr/bin/sh.exe";
	static char		 launcher[] = "C:/Program Files/Git/bin/sh.exe";
	static char		 format[] = "[%s]\n";
	struct win32_spawn	 sp;
	struct stat		 sb;
	char			*argv[48], *got, want[4096], *big, **env;
	int			 i, n = 0, fd, p[2];
	pid_t			 pid;

	if (stat(print, &sb) != 0 || stat(shell, &sb) != 0) {
		NOTE("no MSYS2 programs here: their quoting is not tested");
		return;
	}

	argv[n++] = print;
	argv[n++] = format;
	*want = '\0';
	for (i = 0; hard[i] != NULL; i++)
		argv[n++] = (char *)hard[i];
	for (i = 0; more[i] != NULL; i++)
		argv[n++] = (char *)more[i];
	for (i = 2; i < n; i++) {
		strlcat(want, "[", sizeof want);
		strlcat(want, argv[i], sizeof want);
		strlcat(want, "]\n", sizeof want);
	}
	argv[n] = NULL;
	memset(&sp, 0, sizeof sp);
	sp.argv = argv;
	pid = start(&sp, &fd, 0);
	CHECK(pid > 0, "start an MSYS2 program with arguments");
	if (pid <= 0)
		return;
	got = output(fd);
	CHECK(strcmp(got, want) == 0, "an MSYS2 program gets them all");
	if (strcmp(got, want) != 0)
		NOTE("got: %s", got);
	close(fd);
	reap(pid);

	/* And a command given to that shell, as for a pane or a job. */
	memset(&sp, 0, sizeof sp);
	sp.shell = shell;
	sp.cmd = (char *)"printf '%s\\n' 'a\\\\b\"c d' \"x\\ty\" '*'";
	pid = start(&sp, &fd, 0);
	CHECK(pid > 0, "start an MSYS2 shell with a command");
	if (pid <= 0)
		return;
	got = output(fd);
	CHECK(strcmp(got, "a\\\\b\"c d\nx\\ty\n*\n") == 0,
	    "an MSYS2 shell gets its command whole");
	if (strcmp(got, "a\\\\b\"c d\nx\\ty\n*\n") != 0)
		NOTE("got: %s", got);
	close(fd);
	reap(pid);

	/* With no command it is a login shell, as tmux starts one. */
	memset(&sp, 0, sizeof sp);
	sp.shell = shell;
	pid = start(&sp, &fd, 0);
	CHECK(pid > 0, "start an MSYS2 shell with no command");
	if (pid <= 0)
		return;
	CHECK(write(fd, "echo \"[$0][$CHERE_INVOKING]\"\nexit\n", 34) == 34,
	    "give it commands to read");
	got = output(fd);
	CHECK(strstr(got, "[-sh][1]") != NULL,
	    "it is a login shell, told to stay in its directory");
	if (strstr(got, "[-sh][1]") == NULL)
		NOTE("got: %s", got);
	close(fd);
	reap(pid);

	/*
	 * Given no input and nowhere for errors, it reads the end of a file,
	 * also after it has pointed its errors somewhere else.
	 */
	if (socketpair(AF_UNIX, SOCK_STREAM, PF_UNSPEC, p) == 0) {
		memset(&sp, 0, sizeof sp);
		sp.shell = shell;
		sp.cmd = (char *)"/usr/bin/dd bs=1 count=1 >/dev/null "
		    "2>/dev/null && echo empty-input";
		sp.in = sp.err = -1;
		sp.out = p[1];
		pid = win32_spawn(&sp, NULL, NULL, 0);
		close(p[1]);
		CHECK(pid > 0, "start an MSYS2 program with no input");
		got = output(p[0]);
		CHECK(strcmp(got, "empty-input\n") == 0,
		    "it reads nothing and no error");
		if (strcmp(got, "empty-input\n") != 0)
			NOTE("got: %s", got);
		close(p[0]);
		if (pid > 0)
			reap(pid);
	}

	/* Which programs are taken for these, by the libraries they name. */
	CHECK(win32_proc_runtime("C:\\Program Files\\Git\\usr\\bin\\sh.exe") ==
	    2, "Git's sh is an MSYS2 program");
	CHECK(win32_proc_runtime("C:\\Windows\\System32\\cmd.exe") == 0,
	    "the command interpreter is not");
	if (stat("C:/Program Files/Git/usr/bin/strace.exe", &sb) == 0) {
		CHECK(win32_proc_runtime(
		    "C:\\Program Files\\Git\\usr\\bin\\strace.exe") == 0,
		    "nor a native program in the same directory");
	}
	CHECK(win32_proc_runtime("C:\\no\\such\\program.exe") == 0,
	    "nor one that is not there");

	/* Git's launcher for the shell passes on what it is given. */
	if (stat(launcher, &sb) == 0) {
		CHECK(win32_proc_runtime(
		    "C:\\Program Files\\Git\\bin\\sh.exe") == (2|0x10),
		    "Git's launcher for sh counts as one too");
		memset(&sp, 0, sizeof sp);
		sp.shell = launcher;
		sp.cmd = (char *)"printf '%s\\n' 'a\\\\b\"c d' \"x\\ty\" '[*]'";
		pid = start(&sp, &fd, 0);
		CHECK(pid > 0, "start a command through the launcher");
		if (pid > 0) {
			got = output(fd);
			CHECK(strcmp(got, "a\\\\b\"c d\nx\\ty\n[*]\n") == 0,
			    "the command arrives whole");
			if (strcmp(got, "a\\\\b\"c d\nx\\ty\n[*]\n") != 0)
				NOTE("got: %s", got);
			close(fd);
			reap(pid);
		}
		memset(&sp, 0, sizeof sp);
		sp.shell = launcher;
		pid = start(&sp, &fd, 0);
		CHECK(pid > 0, "start the launcher with no command");
		if (pid > 0) {
			CHECK(write(fd, "shopt -q login_shell && echo LOGIN\n"
			    "exit\n", 40) == 40, "give it commands to read");
			got = output(fd);
			CHECK(strstr(got, "LOGIN") != NULL,
			    "it is a login shell");
			if (strstr(got, "LOGIN") == NULL)
				NOTE("got: %s", got);
			close(fd);
			reap(pid);
		}
	} else
		NOTE("no launcher for Git's sh here: not tested");

	/*
	 * A quoted word longer than these programs can take is refused, not
	 * given cut short; one that needs no quotes can be any length.
	 */
	if ((big = malloc(9002)) != NULL) {
		memset(big, 'x', 9000);
		big[9000] = '\0';
		argv[0] = print;
		argv[1] = (char *)"%s";
		argv[2] = big;
		argv[3] = NULL;
		memset(&sp, 0, sizeof sp);
		sp.argv = argv;
		pid = start(&sp, &fd, 0);
		CHECK(pid > 0, "start with a long plain argument");
		if (pid > 0) {
			got = output(fd);
			CHECK(strlen(got) == 9000,
			    "it arrives whole (%u characters)",
			    (u_int)strlen(got));
			close(fd);
			reap(pid);
		}
		big[100] = ' ';
		errno = 0;
		pid = start(&sp, &fd, 0);
		CHECK(pid == -1 && errno == E2BIG,
		    "a long argument that needs quotes is refused (%s)",
		    strerror(errno));
		if (pid > 0) {
			close(fd);
			reap(pid);
		}
		big[8186] = '\0';
		pid = start(&sp, &fd, 0);
		CHECK(pid > 0, "start with the longest that can be quoted");
		if (pid > 0) {
			got = output(fd);
			CHECK(strlen(got) == 8186 && got[100] == ' ',
			    "it arrives whole (%u characters)",
			    (u_int)strlen(got));
			close(fd);
			reap(pid);
		}
		/*
		 * The limit is on the word as the program gets it, not as
		 * it is written: one of nothing but backslashes, each of
		 * which is written twice, may be as long.
		 */
		memset(big, '\\', 8186);
		pid = start(&sp, &fd, 0);
		CHECK(pid > 0, "start with as many backslashes");
		if (pid > 0) {
			got = output(fd);
			CHECK(strlen(got) == 8186 &&
			    strspn(got, "\\") == 8186,
			    "they arrive whole (%u characters)",
			    (u_int)strlen(got));
			close(fd);
			reap(pid);
		}
		free(big);
	}

	/* Told not to expand its arguments, it also reads them otherwise. */
	for (n = 0; environ[n] != NULL; n++)
		;
	if ((env = calloc(n + 2, sizeof *env)) != NULL) {
		memcpy(env, environ, n * sizeof *env);
		env[n] = (char *)"MSYS=winsymlinks:native noglob";
		n = 0;
		argv[n++] = print;
		argv[n++] = format;
		argv[n++] = (char *)"a\\\\b";
		argv[n++] = (char *)"x y";
		argv[n++] = (char *)"q\"q";
		argv[n++] = (char *)"it's";
		argv[n++] = (char *)"*";
		argv[n++] = (char *)"";
		argv[n++] = (char *)"end\\";
		argv[n] = NULL;
		memset(&sp, 0, sizeof sp);
		sp.argv = argv;
		sp.env = env;
		pid = start(&sp, &fd, 0);
		CHECK(pid > 0, "start an MSYS2 program told noglob");
		if (pid > 0) {
			got = output(fd);
			CHECK(strcmp(got, "[a\\\\b]\n[x y]\n[q\"q]\n[it's]\n"
			    "[*]\n[]\n[end\\]\n") == 0,
			    "it gets its arguments all the same");
			if (strstr(got, "[end\\]") == NULL)
				NOTE("got: %s", got);
			close(fd);
			reap(pid);
		}
		free(env);
	}
}

static void
test_streams(void)
{
	struct win32_spawn	 sp;
	char			*argv[8], buf[256], *got, **env;
	int			 fd, status, n, i;
	pid_t			 pid;

	/* Input and output on one socket, and the end of each. */
	memset(&sp, 0, sizeof sp);
	argv[0] = test_self;
	argv[1] = (char *)"echo";
	argv[2] = NULL;
	sp.argv = argv;
	pid = start(&sp, &fd, 0);
	CHECK(pid > 0, "start echo");
	CHECK(waitpid(pid, &status, WNOHANG) == 0, "waitpid while it runs");
	CHECK(write(fd, "hello\n", 6) == 6 &&
	    test_read_all(fd, buf, 6, 10000) == 6 &&
	    memcmp(buf, "hello\n", 6) == 0, "what goes in comes out");
	CHECK(write(fd, "again\n", 6) == 6 &&
	    test_read_all(fd, buf, 6, 10000) == 6 &&
	    memcmp(buf, "again\n", 6) == 0, "twice");
	/* Closing our end is the end of its input, so it exits. */
	CHECK(shutdown(fd, SHUT_WR) == 0, "shutdown");
	CHECK(test_read_all(fd, buf, 1, 10000) == 0, "end of its output");
	close(fd);
	CHECK(reap(pid) == 0, "exit status 0");
	CHECK(waitpid(pid, &status, WNOHANG) == -1 && errno == ECHILD,
	    "waitpid when there are no children");

	/* Standard error as well, when asked for. */
	pid = start(&sp, &fd, 1);
	shutdown(fd, SHUT_WR);
	got = output(fd);
	CHECK(pid > 0 && strcmp(got, "to stderr\n") == 0,
	    "standard error when asked for: %s", got);
	close(fd);
	reap(pid);

	/* A command for the shell, with an environment and a directory. */
	for (n = 0; environ[n] != NULL; n++)
		;
	env = calloc(n + 3, sizeof *env);
	for (i = 0; i < n; i++)
		env[i] = environ[i];
	env[n] = (char *)"TMUX_TEST_VAR=first";
	env[n + 1] = (char *)"tmux_test_var=from tmux";
	memset(&sp, 0, sizeof sp);
	sp.shell = "/bin/sh";
	sp.cmd = "echo \"a b\" %TMUX_TEST_VAR%& cd& exit 3";
	sp.env = env;
	sp.cwd = dir;
	pid = start(&sp, &fd, 0);
	CHECK(pid > 0, "start a shell command");
	got = output(fd);
	NOTE("shell command printed: %s", got);
	CHECK(strncmp(got, "\"a b\" from tmux\n", 16) == 0,
	    "quotes kept, last of two variables wins, lines end with LF");
	realpath(dir, buf);
	for (i = 0; buf[i] != '\0'; i++) {
		if (buf[i] == '/')
			buf[i] = '\\';
	}
	CHECK(strlen(got) > 16 && _strnicmp(got + 16, buf, strlen(buf)) == 0,
	    "it runs in the directory asked for");
	close(fd);
	status = reap(pid);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 3,
	    "exit status 3 (%#x)", status);
	free(env);

	/* Exit codes. */
	argv[1] = (char *)"exit";
	argv[2] = (char *)"255";
	argv[3] = NULL;
	memset(&sp, 0, sizeof sp);
	sp.argv = argv;
	pid = start(&sp, &fd, 0);
	close(fd);
	status = reap(pid);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 255, "exit 255");
	argv[2] = (char *)"256";
	pid = start(&sp, &fd, 0);
	close(fd);
	status = reap(pid);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) != 0,
	    "exit 256 is not success (%#x)", status);
	argv[2] = (char *)"-1";
	pid = start(&sp, &fd, 0);
	close(fd);
	status = reap(pid);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 255,
	    "exit -1 is exit 255, not a signal (%#x)", status);

	/* Found through PATH and PATHEXT; and not found. */
	argv[0] = (char *)"cmd";
	argv[1] = (char *)"/c";
	argv[2] = (char *)"echo found";
	argv[3] = NULL;
	pid = start(&sp, &fd, 0);
	got = output(fd);
	CHECK(pid > 0 && strncmp(got, "found", 5) == 0, "cmd found on PATH");
	close(fd);
	reap(pid);
	argv[0] = (char *)"no-such-program-here";
	argv[1] = NULL;
	CHECK(start(&sp, &fd, 0) == -1 && errno == ENOENT,
	    "a program that is not there (%s)", strerror(errno));

	/* The parent of a child is us. */
	argv[0] = test_self;
	argv[1] = (char *)"ppid";
	argv[2] = NULL;
	pid = start(&sp, &fd, 0);
	got = output(fd);
	CHECK(pid > 0 && atol(got) == (long)getpid(), "getppid in a child");
	close(fd);
	reap(pid);
}

static void
test_script(void)
{
	struct win32_spawn	 sp;
	char			*argv[8], path[PATH_MAX], *got, **env;
	char			 native[PATH_MAX], cwd[PATH_MAX];
	static char		 newpath[32768];
	FILE			*f;
	int			 fd, n, i;
	pid_t			 pid;

	snprintf(path, sizeof path, "%s/a script.cmd", dir);
	if ((f = fopen(path, "wb")) == NULL) {
		CHECK(0, "write %s", path);
		return;
	}
	fputs("@echo one=%~1 two=%~2 three=\"%~3\"\r\n@exit /b 5\r\n", f);
	fclose(f);

	memset(&sp, 0, sizeof sp);
	argv[0] = path;
	argv[1] = (char *)"x";
	argv[2] = (char *)"y z";
	argv[3] = (char *)"a&b|c<d>e^f";
	argv[4] = NULL;
	sp.argv = argv;
	pid = start(&sp, &fd, 0);
	CHECK(pid > 0, "start a .cmd script with a space in its name");
	if (pid <= 0)
		return;
	got = output(fd);
	CHECK(strncmp(got, "one=x two=y z three=\"a&b|c<d>e^f\"", 33) == 0,
	    "its arguments, with characters special to the interpreter: %s",
	    got);
	close(fd);
	CHECK(WEXITSTATUS(reap(pid)) == 5, "its exit status");

	/* What the interpreter would misread is refused, not run. */
	argv[3] = (char *)"x\" & echo injected & \"";
	CHECK(start(&sp, &fd, 0) == -1 && errno == EINVAL,
	    "an argument with a quote is refused for a script (%s)",
	    strerror(errno));
	argv[3] = (char *)"%PATH%";
	CHECK(start(&sp, &fd, 0) == -1 && errno == EINVAL,
	    "and one with a percent sign");

	/*
	 * A program is looked for in the PATH it will run with, and not in
	 * our current directory.
	 */
	snprintf(path, sizeof path, "%s/onpath.cmd", dir);
	if ((f = fopen(path, "wb")) != NULL) {
		fputs("@echo found-on-path\r\n", f);
		fclose(f);
	}
	for (n = 0; environ[n] != NULL; n++)
		;
	env = calloc(n + 2, sizeof *env);
	for (i = 0; i < n; i++)
		env[i] = environ[i];
	realpath(dir, native);
	snprintf(newpath, sizeof newpath, "PATH=%s;%s", native,
	    getenv("PATH"));
	env[n] = newpath;
	argv[0] = (char *)"onpath";
	argv[1] = NULL;
	sp.env = env;
	pid = start(&sp, &fd, 0);
	CHECK(pid > 0, "a program found through the PATH given to it");
	if (pid > 0) {
		got = output(fd);
		CHECK(strncmp(got, "found-on-path", 13) == 0, "it ran: %s",
		    got);
		close(fd);
		reap(pid);
	}
	sp.env = NULL;
	CHECK(getcwd(cwd, sizeof cwd) != NULL && chdir(dir) == 0,
	    "chdir to where it is");
	CHECK(start(&sp, &fd, 0) == -1 && errno == ENOENT,
	    "it is not found just for being in our current directory");
	chdir(cwd);
	free(env);
}

static void
test_kill(void)
{
	struct win32_spawn	 sp;
	char			*argv[4], buf[16];
	int			 fd, status;
	pid_t			 pid;

	memset(&sp, 0, sizeof sp);
	argv[0] = test_self;
	argv[1] = (char *)"sleep";
	argv[2] = NULL;
	sp.argv = argv;
	pid = start(&sp, &fd, 0);
	CHECK(pid > 0 && test_read_all(fd, buf, 6, 10000) == 6, "start sleep");
	CHECK(kill(pid, 0) == 0, "kill with signal 0");
	CHECK(kill(pid, SIGCONT) == 0 && waitpid(pid, &status, WNOHANG) == 0,
	    "SIGCONT does nothing");
	CHECK(kill(pid, SIGTERM) == 0, "SIGTERM");
	status = reap(pid);
	CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM,
	    "it was ended by SIGTERM (%#x)", status);
	CHECK(test_read_all(fd, buf, 1, 10000) == 0, "and its output ended");
	close(fd);
	CHECK(kill(pid, 0) == -1 && errno == ESRCH,
	    "kill of a process that has gone (%s)", strerror(errno));
}

/* SIGCHLD and others through libevent, as tmux has them. */
static int	 signals_seen[32];
static pid_t	 signal_pid;
static int	 signal_status = -1;

static void
signal_cb(evutil_socket_t signo, __unused short events, void *arg)
{
	struct event_base	*base = arg;
	int			 status;

	signals_seen[signo]++;
	if (signo == SIGCHLD && waitpid(-1, &status, WNOHANG) == signal_pid)
		signal_status = status;
	if (signal_status != -1 && signals_seen[SIGUSR1] != 0 &&
	    signals_seen[SIGTERM] != 0)
		event_base_loopbreak(base);
}

static void
test_signals(void)
{
	struct win32_spawn	 sp;
	struct event_base	*base;
	struct event		 ev_chld, ev_usr1, ev_term;
	struct sigaction	 sa;
	struct timeval		 tv = { 20, 0 };
	char			*argv[4];
	int			 fd;

	base = event_init();
	CHECK(base != NULL, "event_init");
	signal_set(&ev_chld, SIGCHLD, signal_cb, base);
	signal_set(&ev_usr1, SIGUSR1, signal_cb, base);
	signal_set(&ev_term, SIGTERM, signal_cb, base);
	CHECK(signal_add(&ev_chld, NULL) == 0 &&
	    signal_add(&ev_usr1, NULL) == 0 && signal_add(&ev_term, NULL) == 0,
	    "libevent takes the signal numbers");

	memset(&sa, 0, sizeof sa);
	sa.sa_handler = SIG_IGN;
	CHECK(sigaction(SIGPIPE, &sa, NULL) == 0 && kill(getpid(),
	    SIGPIPE) == 0, "an ignored signal is ignored");

	memset(&sp, 0, sizeof sp);
	argv[0] = test_self;
	argv[1] = (char *)"exit";
	argv[2] = (char *)"7";
	argv[3] = NULL;
	sp.argv = argv;
	signal_pid = start(&sp, &fd, 0);
	close(fd);
	CHECK(kill(getpid(), SIGUSR1) == 0 && kill(getpid(), SIGTERM) == 0,
	    "signals to ourselves");

	event_base_loopexit(base, &tv);
	event_base_dispatch(base);
	CHECK(signals_seen[SIGUSR1] == 1 && signals_seen[SIGTERM] == 1,
	    "they arrive in the event loop (%d, %d)", signals_seen[SIGUSR1],
	    signals_seen[SIGTERM]);
	CHECK(signals_seen[SIGCHLD] >= 1 && WIFEXITED(signal_status) &&
	    WEXITSTATUS(signal_status) == 7,
	    "SIGCHLD when a child exits, and its status (%d, %#x)",
	    signals_seen[SIGCHLD], signal_status);
	signal_del(&ev_chld);
	signal_del(&ev_usr1);
	signal_del(&ev_term);
	event_base_free(base);
}

/* A program in a pseudo console. */
static void
test_pty(void)
{
	struct win32_spawn	 sp;
	struct winsize		 ws, now;
	struct termios		 tio;
	char			 tty[64], buf[65536];
	const char		*comspec;
	size_t			 have = 0;
	ssize_t			 n;
	int			 master = -1, status;
	pid_t			 pid;
	DWORD			 start_time;

	memset(&ws, 0, sizeof ws);
	ws.ws_col = 90;
	ws.ws_row = 20;
	memset(&sp, 0, sizeof sp);
	sp.shell = "/bin/sh";
	sp.ws = &ws;
	sp.in = sp.out = sp.err = -1;
	pid = win32_spawn(&sp, &master, tty, sizeof tty);
	CHECK(pid > 0 && master != -1, "start the shell in a pseudo console");
	if (pid <= 0)
		return;
	NOTE("its terminal is called %s", tty);
	CHECK(isatty(master), "the descriptor is a terminal");
	CHECK(ioctl(master, TIOCGWINSZ, &now) == 0 && now.ws_col == 90 &&
	    now.ws_row == 20, "it has the size asked for");
	CHECK(tcgetattr(master, &tio) == 0 && tcsetattr(master, TCSANOW,
	    &tio) == 0, "tcgetattr and tcsetattr");

	/* Type a command; its output must come back. */
	CHECK(write(master, "echo pty-$-works\r", 17) == 17, "type a command");
	while (have < sizeof buf - 1) {
		n = test_read_all(master, buf + have, 1, 10000);
		if (n <= 0)
			break;
		have += n;
		buf[have] = '\0';
		/* Once typed back and once printed. */
		if (strstr(buf, "pty-$-works") != NULL &&
		    strstr(strstr(buf, "pty-$-works") + 1, "pty-$-works") !=
		    NULL)
			break;
	}
	CHECK(have != 0 && strstr(buf, "pty-$-works") != NULL &&
	    strstr(strstr(buf, "pty-$-works") + 1, "pty-$-works") != NULL,
	    "its output comes back (%u bytes)", (u_int)have);

	/* A new size reaches the console: mode prints it. */
	ws.ws_col = 100;
	ws.ws_row = 30;
	CHECK(ioctl(master, TIOCSWINSZ, &ws) == 0 &&
	    ioctl(master, TIOCGWINSZ, &now) == 0 && now.ws_col == 100,
	    "TIOCSWINSZ");
	have = 0;
	write(master, "mode con\r", 9);
	while (have < sizeof buf - 1) {
		n = test_read_all(master, buf + have, 1, 10000);
		if (n <= 0)
			break;
		have += n;
		buf[have] = '\0';
		if (strstr(buf, "Columns:") != NULL &&
		    strstr(strstr(buf, "Columns:"), "\n") != NULL)
			break;
	}
	CHECK(strstr(buf, "Columns:") != NULL &&
	    atoi(strstr(buf, "Columns:") + 8) == 100,
	    "the program sees the new size");

	/* When the shell exits, the output ends and waitpid has it. */
	start_time = GetTickCount();
	write(master, "exit 4\r", 7);
	while ((n = test_read_all(master, buf, sizeof buf, 15000)) > 0)
		;
	CHECK(n == 0, "end of output %lu ms after exit was typed",
	    GetTickCount() - start_time);
	status = reap(pid);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 4,
	    "exit status 4 (%#x)", status);
	CHECK(close(master) == 0, "close the terminal");

	/* Closing the terminal ends what runs in it. */
	ws.ws_col = 80;
	ws.ws_row = 24;
	comspec = getenv("ComSpec");
	NOTE("ComSpec is %s", comspec == NULL ? "not set" : comspec);
	pid = win32_spawn(&sp, &master, tty, sizeof tty);
	CHECK(pid > 0, "start another");
	test_read_all(master, buf, 1, 10000);
	start_time = GetTickCount();
	close(master);
	status = reap(pid);
	CHECK(status != -1, "closing its terminal ends it after %lu ms "
	    "(status %#x)", GetTickCount() - start_time, status);

	/* Many, to find leaks and deadlocks in closing. */
	start_time = GetTickCount();
	for (n = 0; n < 20; n++) {
		pid = win32_spawn(&sp, &master, tty, sizeof tty);
		if (pid <= 0)
			break;
		test_read_all(master, buf, 1, 10000);
		if (n % 2 == 0)
			kill(pid, SIGKILL);
		close(master);
		if (reap(pid) == -1)
			break;
	}
	CHECK(n == 20, "20 more started and closed in %lu ms (%d)",
	    GetTickCount() - start_time, (int)n);
}

/*
 * Starting the server. The command line of the new process is ours, so the
 * one argument says which it is; it finds out that it is the server because
 * connect() fails and flock() succeeds, as tmux does.
 */
static int
server_child(const char *path, const char *lock)
{
	struct sockaddr_un	sa;
	struct imsgbuf		ibuf;
	struct imsg		imsg;
	int			s, lockfd, fd = -1, passed;
	pid_t			pid;

	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	strlcpy(sa.sun_path, path, sizeof sa.sun_path);
	s = socket(AF_UNIX, SOCK_STREAM, 0);
	if (connect(s, (struct sockaddr *)&sa, sizeof sa) == 0) {
		/* We are the client: there is a listener, on purpose. */
		return (50);
	}
	if (errno != ECONNREFUSED)
		return (51);
	close(s);
	if ((lockfd = open(lock, O_WRONLY|O_CREAT, 0600)) == -1)
		return (52);
	if (flock(lockfd, LOCK_EX|LOCK_NB) != 0)
		return (53);

	pid = win32_spawn_server(&fd);
	if (pid != 0 || fd == -1)
		return (54);

	/* Now an ordinary process again: connect() works. */
	s = socket(AF_UNIX, SOCK_STREAM, 0);
	if (connect(s, (struct sockaddr *)&sa, sizeof sa) != 0)
		return (55);
	close(s);

	if (imsgbuf_init(&ibuf, fd) != 0)
		return (56);
	imsgbuf_allow_fdpass(&ibuf);
	for (;;) {
		if (imsgbuf_read(&ibuf) != 1)
			return (57);
		if (imsgbuf_get(&ibuf, &imsg) != 1)
			continue;
		switch (imsg_get_type(&imsg)) {
		case 1:
			/* A descriptor: say who we are through it. */
			if ((passed = imsg_get_fd(&imsg)) == -1)
				return (58);
			pid = getpid();
			write(passed, &pid, sizeof pid);
			close(passed);
			break;
		case 2:
			/* Let go of the lock, and say so. */
			flock(lockfd, LOCK_UN);
			close(lockfd);
			imsg_compose(&ibuf, 2, 0, 0, -1, NULL, 0);
			imsgbuf_flush(&ibuf);
			break;
		case 3:
			return (0);
		}
		imsg_free(&imsg);
	}
}

static void
test_server(void)
{
	struct sockaddr_un	sa;
	struct imsgbuf		ibuf;
	struct imsg		imsg;
	char			lock[PATH_MAX];
	int			l, lockfd, lockfd2, fd = -1, p[2];
	pid_t			pid, said = 0;
	HANDLE			process;
	DWORD			code = 0;

	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof sa.sun_path, "%s/server", dir);
	snprintf(lock, sizeof lock, "%s/server.lock", dir);
	l = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(l != -1 && bind(l, (struct sockaddr *)&sa, sizeof sa) == 0 &&
	    listen(l, 8) == 0, "a socket the new server must not reach");

	lockfd = open(lock, O_WRONLY|O_CREAT, 0600);
	CHECK(lockfd != -1 && flock(lockfd, LOCK_EX|LOCK_NB) == 0,
	    "take the lock");

	pid = win32_spawn_server(&fd);
	CHECK(pid > 0 && fd != -1, "win32_spawn_server gives a process");
	if (pid <= 0)
		return;
	process = OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,
	    FALSE, (DWORD)pid);

	/* As the client does once the server is started. */
	CHECK(close(lockfd) == 0, "close our lock");
	lockfd2 = open(lock, O_WRONLY|O_CREAT, 0600);
	CHECK(lockfd2 != -1 && flock(lockfd2, LOCK_EX|LOCK_NB) == -1 &&
	    errno == EAGAIN, "the server holds the lock now");

	CHECK(imsgbuf_init(&ibuf, fd) == 0, "imsg on the socket to it");
	imsgbuf_allow_fdpass(&ibuf);
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, PF_UNSPEC, p) == 0 &&
	    imsg_compose(&ibuf, 1, 0, 0, p[1], NULL, 0) == 1 &&
	    imsgbuf_flush(&ibuf) == 0, "pass it a descriptor");
	CHECK(test_read_all(p[0], (char *)&said, sizeof said, 20000) ==
	    sizeof said && said == pid,
	    "it answers through the descriptor (%ld, %ld)", (long)said,
	    (long)pid);
	close(p[0]);

	CHECK(imsg_compose(&ibuf, 2, 0, 0, -1, NULL, 0) == 1 &&
	    imsgbuf_flush(&ibuf) == 0 && imsgbuf_read(&ibuf) == 1 &&
	    imsgbuf_get(&ibuf, &imsg) == 1 && imsg_get_type(&imsg) == 2,
	    "it lets go of the lock when told");
	CHECK(flock(lockfd2, LOCK_EX|LOCK_NB) == 0, "and the lock is free");
	close(lockfd2);

	CHECK(imsg_compose(&ibuf, 3, 0, 0, -1, NULL, 0) == 1 &&
	    imsgbuf_flush(&ibuf) == 0, "tell it to exit");
	if (process != NULL) {
		WaitForSingleObject(process, 20000);
		GetExitCodeProcess(process, &code);
		CloseHandle(process);
	}
	CHECK(process != NULL && code == 0, "it exits with 0 (%lu)", code);
	imsgbuf_clear(&ibuf);
	close(fd);
	close(l);
	unlink(sa.sun_path);
}

int
main(int argc, char **argv)
{
	static char	path[PATH_MAX], lock[PATH_MAX];

	test_self = argv[0];
	setvbuf(stdout, NULL, _IONBF, 0);

	/* Started by win32_spawn_server(): the command line is the same. */
	if (argc == 3 && strcmp(argv[1], "tests") == 0) {
		snprintf(path, sizeof path, "%s/server", argv[2]);
		snprintf(lock, sizeof lock, "%s/server.lock", argv[2]);
		if (access(lock, F_OK) == 0 && access(path, F_OK) == 0 &&
		    getenv("TMUX_TEST_SERVER") != NULL)
			return (server_child(path, lock));
	}
	if (argc > 1 && strcmp(argv[1], "tests") != 0)
		return (child(argc, argv));
	if (argc == 1) {
		/* Again, with the directory on the command line. */
		strlcpy(dir, test_dir("proc"), sizeof dir);
		if (mkdir(dir, 0700) != 0)
			return (2);
		return (test_wait(test_start(NULL, NULL, "tests \"%s\"", dir),
		    80000));
	}
	strlcpy(dir, argv[2], sizeof dir);

	test_quoting();
	test_quoting_msys();
	test_streams();
	test_script();
	test_kill();
	test_signals();
	test_pty();
	setenv("TMUX_TEST_SERVER", "1", 1);
	test_server();
	unsetenv("TMUX_TEST_SERVER");
	return (test_done());
}
