/* $OpenBSD$ */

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
#include <sys/socket.h>
#include <sys/stat.h>

#include <stdlib.h>
#include <string.h>
#include <tlhelp32.h>
#include <unistd.h>
#include <winternl.h>

#include "tmux.h"

/*
 * Native Windows. Besides the usual three functions, this has what stands
 * in for fork() in the four places tmux forks: each starts the program the
 * child would have become and returns its process ID to code that then
 * carries on as the parent. See compat/win32.h and compat/win32-proc.c.
 */

/* When a process was created, or 0 if it may not be asked. */
static uint64_t
win32_pane_created(DWORD pid)
{
	FILETIME	created, unused[3];
	HANDLE		process;
	uint64_t	when = 0;

	process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (process == NULL)
		return (0);
	if (GetProcessTimes(process, &created, &unused[0], &unused[1],
	    &unused[2])) {
		when = ((uint64_t)created.dwHighDateTime << 32) |
		    created.dwLowDateTime;
	}
	CloseHandle(process);
	return (when);
}

/*
 * The program in a pane: the newest of the processes started, one from
 * another, from the pane's first. Its name is copied out if wanted.
 *
 * Windows goes on giving a process's parent as the ID it had, after that
 * parent has gone and the ID is another process's. So a process is only one
 * of ours if it is not older than the one it names as its parent.
 */
static DWORD
win32_pane_process(int fd, char *name, size_t namelen)
{
	struct window_pane	*wp;
	PROCESSENTRY32		 pe;
	HANDLE			 snapshot;
	DWORD			 pid = 0, next;
	uint64_t		 since, when, newest;
	u_int			 depth;

	if (name != NULL)
		*name = '\0';
	RB_FOREACH(wp, window_pane_tree, &all_window_panes) {
		if (wp->fd == fd) {
			pid = wp->pid;
			break;
		}
	}
	if (pid == 0)
		return (0);
	snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
		return (0);

	since = win32_pane_created(pid);
	for (depth = 0; depth < 32; depth++) {
		next = 0;
		newest = 0;
		memset(&pe, 0, sizeof pe);
		pe.dwSize = sizeof pe;
		if (!Process32First(snapshot, &pe))
			break;
		do {
			if (pe.th32ProcessID == pid && name != NULL &&
			    *name == '\0')
				strlcpy(name, pe.szExeFile, namelen);
			/* Every console program has one of these beside it. */
			if (pe.th32ParentProcessID != pid ||
			    pe.th32ProcessID == pid ||
			    _stricmp(pe.szExeFile, "conhost.exe") == 0)
				continue;
			when = win32_pane_created(pe.th32ProcessID);
			if (when != 0 && when < since)
				continue;
			if (next != 0 && when < newest)
				continue;
			next = pe.th32ProcessID;
			newest = when;
			if (name != NULL)
				strlcpy(name, pe.szExeFile, namelen);
		} while (Process32Next(snapshot, &pe));
		if (next == 0)
			break;
		pid = next;
		since = newest;
	}
	CloseHandle(snapshot);
	return (pid);
}

char *
osdep_get_name(int fd, __unused char *tty)
{
	char	name[MAX_PATH], *dot;

	if (win32_pane_process(fd, name, sizeof name) == 0 || *name == '\0')
		return (NULL);
	if ((dot = strrchr(name, '.')) != NULL && _stricmp(dot, ".exe") == 0)
		*dot = '\0';
	return (xstrdup(name));
}

/*
 * The directory of the program in a pane. Windows has no call for another
 * process's directory, but it is kept in that process's memory in a place
 * that has not moved since Windows NT: the process parameters, which its
 * environment block (the PEB) points to. This is how it is commonly read.
 * Only a 64-bit process is asked, and only by a 64-bit tmux: a 32-bit one
 * is laid out differently. A shell that keeps a directory of its own apart
 * from the system's (PowerShell does) is seen where it was started; it can
 * say where it is with OSC 7.
 */
#define WIN32_PEB_PARAMETERS	0x20	/* PEB.ProcessParameters */
#define WIN32_PARAMETERS_CWD	0x38	/* ...->CurrentDirectory.DosPath */

char *
osdep_get_cwd(int fd)
{
#ifdef _WIN64
	static char			 wd[3 * 4096];
	struct {
		USHORT		 length;
		USHORT		 size;
		ULONG_PTR	 buffer;
	} string;
	PROCESS_BASIC_INFORMATION	 pbi;
	NTSTATUS (NTAPI *query)(HANDLE, PROCESSINFOCLASS, PVOID, ULONG,
	    PULONG);
	HMODULE				 ntdll;
	HANDLE				 process;
	WCHAR				 wide[4096];
	ULONG_PTR			 parameters;
	SIZE_T				 got;
	BOOL				 wow64 = FALSE;
	DWORD				 pid;
	char				*cp, *result = NULL;
	size_t				 len;

	if ((pid = win32_pane_process(fd, NULL, 0)) == 0)
		return (NULL);
	if ((ntdll = GetModuleHandleA("ntdll.dll")) == NULL ||
	    (query = (void *)GetProcAddress(ntdll,
	    "NtQueryInformationProcess")) == NULL)
		return (NULL);
	process = OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_VM_READ,
	    FALSE, pid);
	if (process == NULL)
		return (NULL);

	if (!IsWow64Process(process, &wow64) || wow64 ||
	    query(process, ProcessBasicInformation, &pbi, sizeof pbi,
	    NULL) != 0 || pbi.PebBaseAddress == NULL)
		goto out;
	if (!ReadProcessMemory(process, (char *)pbi.PebBaseAddress +
	    WIN32_PEB_PARAMETERS, &parameters, sizeof parameters, &got) ||
	    got != sizeof parameters || parameters == 0)
		goto out;
	if (!ReadProcessMemory(process, (char *)parameters +
	    WIN32_PARAMETERS_CWD, &string, sizeof string, &got) ||
	    got != sizeof string || string.length == 0 ||
	    string.length % sizeof *wide != 0 ||
	    string.length >= sizeof wide || string.buffer == 0)
		goto out;
	if (!ReadProcessMemory(process, (void *)string.buffer, wide,
	    string.length, &got) || got != string.length)
		goto out;
	wide[string.length / sizeof *wide] = L'\0';
	if (WideCharToMultiByte(CP_UTF8, 0, wide, -1, wd, sizeof wd, NULL,
	    NULL) == 0)
		goto out;

	/* As tmux has paths: forward slashes, none at the end but a root's. */
	for (cp = wd; *cp != '\0'; cp++) {
		if (*cp == '\\')
			*cp = '/';
	}
	len = strlen(wd);
	if (len > 3 && wd[len - 1] == '/')
		wd[len - 1] = '\0';
	result = wd;

out:
	CloseHandle(process);
	return (result);
#else
	return (NULL);
#endif
}

struct event_base *
osdep_event_init(void)
{
	/*
	 * There is one terminal, the console, and it is described inside
	 * tmux (compat/win32-term.c); give it the name whose features it has.
	 */
	if (getenv("TERM") == NULL)
		setenv("TERM", "xterm-256color", 1);
	return (event_init());
}

/* An environment as a NULL-terminated list, as environ_push() would set. */
static char **
osdep_environ(struct environ *env)
{
	struct environ_entry	 *envent;
	char			**list = NULL;
	u_int			  n = 0;

	for (envent = environ_first(env); envent != NULL;
	    envent = environ_next(envent)) {
		if (envent->value == NULL || *envent->name == '\0' ||
		    (envent->flags & ENVIRON_HIDDEN))
			continue;
		list = xreallocarray(list, n + 2, sizeof *list);
		xasprintf(&list[n++], "%s=%s", envent->name, envent->value);
	}
	list = xreallocarray(list, n + 1, sizeof *list);
	list[n] = NULL;
	return (list);
}

static void
osdep_free_environ(char **list)
{
	u_int	i;

	for (i = 0; list[i] != NULL; i++)
		free(list[i]);
	free(list);
}

/* In place of fdforkpty() and the child in spawn_pane(). */
pid_t
win32_spawn_pane(const char *shell, int argc, char **argv,
    struct environ *env, const char *cwd, struct winsize *ws, int *fd,
    char *tty)
{
	struct win32_spawn	 sp;
	char			**argvp = NULL;
	pid_t			  pid;
	int			  saved_errno;

	memset(&sp, 0, sizeof sp);
	sp.in = sp.out = sp.err = -1;
	sp.ws = ws;
	sp.cwd = cwd;
	if (cwd != NULL)
		environ_set(env, "PWD", 0, "%s", cwd);
	sp.env = osdep_environ(env);

	/*
	 * With no command, the shell; with one argument, that as a command
	 * for the shell; with more, a program and its arguments.
	 */
	if (argc == 0)
		sp.shell = shell;
	else if (argc == 1) {
		sp.shell = shell;
		sp.cmd = argv[0];
	} else
		sp.argv = argvp = cmd_copy_argv(argc, argv);

	pid = win32_spawn(&sp, fd, tty, TTY_NAME_MAX);
	saved_errno = errno;
	osdep_free_environ(sp.env);
	if (argvp != NULL)
		cmd_free_argv(argc, argvp);
	errno = saved_errno;
	return (pid);
}

/* In place of the fork() and the child in job_run(). */
pid_t
win32_spawn_job(const char *shell, const char *cmd, int argc, char **argv,
    struct environ *env, const char *cwd, int flags, struct winsize *ws,
    int out[2], int *master, char *tty)
{
	struct win32_spawn	 sp;
	struct stat		 sb;
	const char		*home;
	char			**argvp = NULL;
	pid_t			  pid;
	int			  saved_errno;

	memset(&sp, 0, sizeof sp);
	sp.in = sp.out = sp.err = -1;

	if (cwd != NULL) {
		if (stat(cwd, &sb) == 0 && S_ISDIR(sb.st_mode))
			sp.cwd = cwd;
		else if ((home = find_home()) != NULL && stat(home, &sb) == 0 &&
		    S_ISDIR(sb.st_mode))
			sp.cwd = home;
		else
			sp.cwd = "/";
		environ_set(env, "PWD", 0, "%s", sp.cwd);
	}
	if (cmd != NULL) {
		if (flags & JOB_DEFAULTSHELL)
			environ_set(env, "SHELL", 0, "%s", shell);
		sp.shell = shell;
		sp.cmd = cmd;
	} else
		sp.argv = argvp = cmd_copy_argv(argc, argv);
	sp.env = osdep_environ(env);

	if (flags & JOB_PTY) {
		sp.ws = ws;
		pid = win32_spawn(&sp, master, tty, TTY_NAME_MAX);
	} else if (socketpair(AF_UNIX, SOCK_STREAM, PF_UNSPEC, out) != 0) {
		/* The caller closes these when told of a failure. */
		out[0] = out[1] = -1;
		pid = -1;
	} else {
		sp.in = sp.out = out[1];
		if (flags & JOB_SHOWSTDERR)
			sp.err = out[1];
		pid = win32_spawn(&sp, NULL, NULL, 0);
	}
	saved_errno = errno;
	osdep_free_environ(sp.env);
	if (argvp != NULL)
		cmd_free_argv(argc, argvp);
	errno = saved_errno;
	return (pid);
}

/* In place of the fork() and the child in cmd_pipe_pane_exec(). */
pid_t
win32_spawn_pipe(const char *cmd, int fd, int in, int out)
{
	struct win32_spawn	sp;

	memset(&sp, 0, sizeof sp);
	sp.shell = _PATH_BSHELL;
	sp.cmd = cmd;
	/* What the pane prints goes in; what the command prints comes out. */
	sp.in = out ? fd : -1;
	sp.out = in ? fd : -1;
	sp.err = -1;
	return (win32_spawn(&sp, NULL, NULL, 0));
}
