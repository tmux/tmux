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
#include <sys/socket.h>
#include <sys/wait.h>

#include <bcrypt.h>
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <tlhelp32.h>

#include "compat.h"
#include "win32-internal.h"

/*
 * Processes and signals for native Windows: starting a program with its
 * standard streams on a pseudo console or on tmux's sockets, the table of
 * children behind waitpid() and kill(), signals, and starting the server.
 */

/*
 * Signals. There are none on Windows, so a signal is a number handed to
 * whatever handler was last set for it. libevent sets its handler with
 * signal(), which is why that function is defined here: libevent is linked
 * statically and so calls this one. Its handler only writes a byte to a
 * socket, which any thread may do.
 */
#define WIN32_NSIG	23

typedef void (*win32_sighandler)(int);

static CRITICAL_SECTION	 win32_signal_lock;
static win32_sighandler	 win32_signal_handlers[WIN32_NSIG];

win32_sighandler __cdecl
signal(int signo, win32_sighandler handler)
{
	win32_sighandler	old;

	if (signo < 0 || signo >= WIN32_NSIG) {
		errno = EINVAL;
		return (SIG_ERR);
	}
	EnterCriticalSection(&win32_signal_lock);
	old = win32_signal_handlers[signo];
	win32_signal_handlers[signo] = handler;
	LeaveCriticalSection(&win32_signal_lock);
	return (old);
}

int
sigaction(int signo, const struct sigaction *sa, struct sigaction *old)
{
	win32_sighandler	handler;

	if (signo < 0 || signo >= WIN32_NSIG) {
		errno = EINVAL;
		return (-1);
	}
	if (sa != NULL)
		handler = signal(signo, sa->sa_handler);
	else {
		EnterCriticalSection(&win32_signal_lock);
		handler = win32_signal_handlers[signo];
		LeaveCriticalSection(&win32_signal_lock);
	}
	if (old != NULL) {
		memset(old, 0, sizeof *old);
		old->sa_handler = handler;
	}
	return (0);
}

/* No signal arrives at a time of its own choosing, so none need blocking. */
int
sigprocmask(__unused int how, __unused const sigset_t *set, sigset_t *old)
{
	if (old != NULL)
		*old = 0;
	return (0);
}

int
sigemptyset(sigset_t *set)
{
	*set = 0;
	return (0);
}

int
sigfillset(sigset_t *set)
{
	*set = ~(sigset_t)0;
	return (0);
}

int
sigaddset(sigset_t *set, int signo)
{
	if (signo < 0 || signo >= WIN32_NSIG) {
		errno = EINVAL;
		return (-1);
	}
	*set |= (sigset_t)1 << signo;
	return (0);
}

/*
 * Deliver a signal, from any thread. Returns 1 if a handler took it, 0 if
 * it is ignored, as some are when nothing is set for them, and -1 if
 * nothing is set for it and Unix would end the process.
 */
int
win32_signal_raise(int signo)
{
	win32_sighandler	handler;

	if (signo < 0 || signo >= WIN32_NSIG)
		return (0);
	EnterCriticalSection(&win32_signal_lock);
	handler = win32_signal_handlers[signo];
	LeaveCriticalSection(&win32_signal_lock);

	if (handler == SIG_IGN)
		return (0);
	if (handler == SIG_DFL) {
		switch (signo) {
		case SIGCHLD:
		case SIGWINCH:
		case SIGCONT:
		case SIGTSTP:
		case SIGTTIN:
		case SIGTTOU:
		case SIGSTOP:
			return (0);
		}
		return (-1);
	}
	handler(signo);
	return (1);
}

/*
 * What the console tells every program attached to it. Closing the window,
 * logging off and shutting down are a hangup, and the process is ended by
 * Windows a few seconds after this returns or sooner, so give the main
 * thread the time to finish. Ctrl-C only arrives here while the terminal is
 * not in raw mode.
 */
static BOOL WINAPI
win32_proc_console_event(DWORD type)
{
	switch (type) {
	case CTRL_C_EVENT:
		return (win32_signal_raise(SIGINT) != -1);
	case CTRL_BREAK_EVENT:
		return (win32_signal_raise(SIGTERM) != -1);
	case CTRL_CLOSE_EVENT:
	case CTRL_LOGOFF_EVENT:
	case CTRL_SHUTDOWN_EVENT:
		if (win32_signal_raise(SIGHUP) == 1)
			Sleep(4000);
		return (FALSE);
	}
	return (FALSE);
}

/*
 * Children.
 */
struct win32_child {
	pid_t			 pid;
	HANDLE			 process;
	HANDLE			 wait;
	struct win32_pty	*pty;
	int			 in_pty;	/* is in a pseudo console */

	int			 exited;
	DWORD			 code;
	int			 killed;	/* the signal it was sent */

	struct win32_child	*next;
};

static CRITICAL_SECTION		 win32_children_lock;
static struct win32_child	*win32_children;
static HANDLE			 win32_children_event;

/* Called on a thread of the system's when a child has exited. */
static VOID CALLBACK
win32_proc_exited(void *arg, __unused BOOLEAN timed_out)
{
	struct win32_child	*c = arg;
	struct win32_pty	*pty;
	DWORD			 code = 0;

	GetExitCodeProcess(c->process, &code);
	win32_log("child %lu exited with %lu", GetProcessId(c->process), code);

	EnterCriticalSection(&win32_children_lock);
	c->code = code;
	c->exited = 1;
	pty = c->pty;
	c->pty = NULL;
	LeaveCriticalSection(&win32_children_lock);
	/* The child may be reaped and freed from here on. */

	/*
	 * A pseudo console does not end when the program in it does, so the
	 * pane would never see the end of its output.
	 */
	if (pty != NULL) {
		win32_pty_hangup(pty);
		win32_pty_unref(pty);
	}
	SetEvent(win32_children_event);
	win32_signal_raise(SIGCHLD);
}

static int
win32_proc_add(HANDLE process, DWORD pid, struct win32_pty *pty)
{
	struct win32_child	*c, **cp;

	if ((c = calloc(1, sizeof *c)) == NULL)
		return (-1);
	c->pid = pid;
	c->process = process;
	c->pty = pty;
	c->in_pty = pty != NULL;

	EnterCriticalSection(&win32_children_lock);
	c->next = win32_children;
	win32_children = c;
	LeaveCriticalSection(&win32_children_lock);

	if (RegisterWaitForSingleObject(&c->wait, process, win32_proc_exited,
	    c, INFINITE, WT_EXECUTEONLYONCE))
		return (0);

	EnterCriticalSection(&win32_children_lock);
	for (cp = &win32_children; *cp != NULL; cp = &(*cp)->next) {
		if (*cp == c) {
			*cp = c->next;
			break;
		}
	}
	LeaveCriticalSection(&win32_children_lock);
	free(c);
	return (-1);
}

/*
 * When we exit, the programs started in pseudo consoles are told to by the
 * consoles closing, but the threads which make sure of it (see
 * win32_pty_close()) end with us: give them a moment, then end any left.
 */
static void
win32_proc_exit(void)
{
	struct win32_child	*c;
	HANDLE			 handles[MAXIMUM_WAIT_OBJECTS];
	DWORD			 n = 0, i;

	EnterCriticalSection(&win32_children_lock);
	for (c = win32_children; c != NULL; c = c->next) {
		if (c->in_pty && !c->exited && n < nitems(handles) &&
		    DuplicateHandle(GetCurrentProcess(), c->process,
		    GetCurrentProcess(), &handles[n], 0, FALSE,
		    DUPLICATE_SAME_ACCESS))
			n++;
	}
	LeaveCriticalSection(&win32_children_lock);
	if (n == 0)
		return;
	if (WaitForMultipleObjects(n, handles, TRUE, 1000) == WAIT_TIMEOUT) {
		for (i = 0; i < n; i++)
			TerminateProcess(handles[i], 0xC000013A);
	}
	for (i = 0; i < n; i++)
		CloseHandle(handles[i]);
}

/* The status waitpid() gives for an exit code. */
static int
win32_proc_status(struct win32_child *c)
{
	if (c->killed != 0)
		return (c->killed);
	/* The codes Windows itself ends a program with. */
	switch (c->code) {
	case 0xC000013A:	/* ended by Ctrl-C or with its console */
		return (SIGINT);
	case 0xC0000005:	/* access violation */
	case 0xC00000FD:	/* stack overflow */
		return (SIGSEGV);
	case 0xC000001D:	/* illegal instruction */
		return (SIGILL);
	case 0xC0000094:	/* division by zero */
		return (SIGFPE);
	case 0xC0000409:	/* abort(), a failed check */
	case 0xC0000374:	/* heap corruption */
		return (SIGABRT);
	}
	/* A code that is not zero must not come out as success. */
	if (c->code != 0 && (c->code & 0xff) == 0)
		return (0xff << 8);
	return ((c->code & 0xff) << 8);
}

pid_t
waitpid(pid_t pid, int *status, int options)
{
	struct win32_child	*c, **cp;
	pid_t			 found;
	int			 any;

	for (;;) {
		any = 0;
		EnterCriticalSection(&win32_children_lock);
		ResetEvent(win32_children_event);
		for (cp = &win32_children; (c = *cp) != NULL; cp = &c->next) {
			if (pid > 0 && c->pid != pid)
				continue;
			any = 1;
			if (c->exited)
				break;
		}
		if (c != NULL)
			*cp = c->next;
		LeaveCriticalSection(&win32_children_lock);

		if (c != NULL) {
			if (status != NULL)
				*status = win32_proc_status(c);
			found = c->pid;
			if (c->wait != NULL)
				UnregisterWait(c->wait);
			CloseHandle(c->process);
			free(c);
			return (found);
		}
		if (!any) {
			errno = ECHILD;
			return (-1);
		}
		if (options & WNOHANG)
			return (0);
		WaitForSingleObject(win32_children_event, INFINITE);
	}
}

static int
win32_proc_terminates(int signo)
{
	switch (signo) {
	case SIGCONT:
	case SIGSTOP:
	case SIGTSTP:
	case SIGTTIN:
	case SIGTTOU:
	case SIGWINCH:
	case SIGCHLD:
	case SIGUSR1:
	case SIGUSR2:
		return (0);
	}
	return (1);
}

int
win32_kill(pid_t pid, int signo)
{
	struct win32_child	*c;
	HANDLE			 process;
	BOOL			 ok;

	if (signo < 0 || signo >= WIN32_NSIG) {
		errno = EINVAL;
		return (-1);
	}
	/* A process group is its leader here. */
	if (pid < 0)
		pid = -pid;
	if (pid == 0 || pid == getpid()) {
		if (signo == 0)
			return (0);
		if (signo == SIGTSTP || signo == SIGSTOP) {
			/* Nothing can stop us, so we carry straight on. */
			win32_signal_raise(SIGCONT);
			return (0);
		}
		if (win32_signal_raise(signo) == -1)
			TerminateProcess(GetCurrentProcess(), 128 + signo);
		return (0);
	}

	EnterCriticalSection(&win32_children_lock);
	for (c = win32_children; c != NULL; c = c->next) {
		if (c->pid == pid)
			break;
	}
	if (c != NULL) {
		ok = TRUE;
		if (signo != 0 && win32_proc_terminates(signo) && !c->exited) {
			c->killed = signo;
			ok = TerminateProcess(c->process, 128 + signo);
			if (!ok)
				c->killed = 0;
		}
		LeaveCriticalSection(&win32_children_lock);
		/* Failing to end what has just ended is no error. */
		(void)ok;
		return (0);
	}
	LeaveCriticalSection(&win32_children_lock);

	if (signo != 0 && !win32_proc_terminates(signo))
		return (0);
	process = OpenProcess(SYNCHRONIZE|(signo == 0 ?
	    PROCESS_QUERY_LIMITED_INFORMATION : PROCESS_TERMINATE), FALSE,
	    (DWORD)pid);
	if (process == NULL) {
		errno = GetLastError() == ERROR_ACCESS_DENIED ? EPERM : ESRCH;
		return (-1);
	}
	/* One that has exited is still there while anybody has it open. */
	if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0) {
		CloseHandle(process);
		errno = ESRCH;
		return (-1);
	}
	ok = signo == 0 || TerminateProcess(process, 128 + signo);
	CloseHandle(process);
	if (!ok) {
		errno = EPERM;
		return (-1);
	}
	return (0);
}

int
killpg(pid_t pid, int signo)
{
	return (win32_kill(pid, signo));
}

pid_t
getppid(void)
{
	static pid_t	parent = -1;
	PROCESSENTRY32	pe;
	HANDLE		snapshot;
	DWORD		self = GetCurrentProcessId();

	if (parent != -1)
		return (parent);
	parent = 0;
	snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
		return (parent);
	memset(&pe, 0, sizeof pe);
	pe.dwSize = sizeof pe;
	if (Process32First(snapshot, &pe)) {
		do {
			if (pe.th32ProcessID == self) {
				parent = pe.th32ParentProcessID;
				break;
			}
		} while (Process32Next(snapshot, &pe));
	}
	CloseHandle(snapshot);
	return (parent);
}

pid_t
fork(void)
{
	errno = ENOSYS;
	return (-1);
}

pid_t
setsid(void)
{
	return (getpid());
}

int
setpgid(__unused pid_t pid, __unused pid_t pgid)
{
	return (0);
}

int
daemon(__unused int nochdir, __unused int noclose)
{
	/* The server was started with no console to be detached from. */
	return (0);
}

/*
 * Starting programs.
 */

/* A growing string. */
struct win32_string {
	char	*data;
	size_t	 used;
	size_t	 size;
	int	 failed;
};

static void
win32_string_add(struct win32_string *s, const char *data, size_t len)
{
	char	*new;
	size_t	 size;

	if (s->failed)
		return;
	if (s->used + len + 1 > s->size) {
		size = (s->used + len + 1) * 2;
		if ((new = realloc(s->data, size)) == NULL) {
			s->failed = 1;
			return;
		}
		s->data = new;
		s->size = size;
	}
	memcpy(s->data + s->used, data, len);
	s->used += len;
	s->data[s->used] = '\0';
}

/*
 * Add an argument to a command line so that the program gets it back as it
 * is here: the rules are those of CommandLineToArgvW() and the C runtime.
 */
static void
win32_proc_quote(struct win32_string *s, const char *arg)
{
	const char	*cp;
	size_t		 slashes, i;

	if (s->used != 0)
		win32_string_add(s, " ", 1);
	if (*arg != '\0' && strpbrk(arg, " \t\n\v\"") == NULL) {
		win32_string_add(s, arg, strlen(arg));
		return;
	}
	win32_string_add(s, "\"", 1);
	for (cp = arg;; cp++) {
		for (slashes = 0; *cp == '\\'; cp++)
			slashes++;
		if (*cp == '\0') {
			/* Before the closing quote they must be doubled. */
			for (i = 0; i < slashes * 2; i++)
				win32_string_add(s, "\\", 1);
			break;
		}
		if (*cp == '"') {
			for (i = 0; i < slashes * 2 + 1; i++)
				win32_string_add(s, "\\", 1);
		} else {
			for (i = 0; i < slashes; i++)
				win32_string_add(s, "\\", 1);
		}
		win32_string_add(s, cp, 1);
	}
	win32_string_add(s, "\"", 1);
}

static const char	*win32_proc_getenv(char **, const char *);

/*
 * Programs built on Cygwin or MSYS2, such as the shell that comes with Git,
 * take their command line apart themselves and by rules of their own
 * (build_argv() in Cygwin's dcrt0.cc). Inside quotes a backslash quotes a
 * backslash or a quote wherever it is, and a word that is not in quotes may
 * be expanded: as a pattern for file names, or from ~ or @file.
 */
#define WIN32_RUNTIME_CYGWIN	1
#define WIN32_RUNTIME_MSYS2	2
#define WIN32_RUNTIME_KIND	0xf
#define WIN32_RUNTIME_LAUNCHER	0x10

/* The longest word in quotes that their glob() does not cut short. */
#define WIN32_RUNTIME_LONGEST	8186

/* Read a piece of a file whole. */
static int
win32_proc_read(HANDLE file, uint64_t offset, void *buf, DWORD len)
{
	LARGE_INTEGER	where;
	DWORD		done;

	where.QuadPart = offset;
	return (SetFilePointerEx(file, where, NULL, FILE_BEGIN) &&
	    ReadFile(file, buf, len, &done, NULL) && done == len);
}

/*
 * Which of the two a program file is built on, if either. Cygwin decides
 * the same way whether a program it starts is one of its own: by the
 * libraries the file says it needs.
 */
static int
win32_proc_imports(const char *program)
{
	IMAGE_DOS_HEADER	 dos;
	IMAGE_FILE_HEADER	 fh;
	IMAGE_SECTION_HEADER	 sections[96], *sh;
	IMAGE_DATA_DIRECTORY	 dir;
	IMAGE_IMPORT_DESCRIPTOR	 id;
	HANDLE			 file;
	uint64_t		 optional, offset;
	DWORD			 signature, count, rva, span, i, n;
	WORD			 magic;
	char			 name[16];
	int			 result = 0, pass;

	file = CreateFileA(program, GENERIC_READ,
	    FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE, NULL,
	    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return (0);

	if (!win32_proc_read(file, 0, &dos, sizeof dos) ||
	    dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
	    !win32_proc_read(file, dos.e_lfanew, &signature,
	    sizeof signature) || signature != IMAGE_NT_SIGNATURE ||
	    !win32_proc_read(file, dos.e_lfanew + sizeof signature, &fh,
	    sizeof fh) || fh.NumberOfSections > nitems(sections))
		goto out;
	optional = dos.e_lfanew + sizeof signature + sizeof fh;
	if (!win32_proc_read(file, optional, &magic, sizeof magic))
		goto out;
	/* Where the number of directories is, the second of which is ours. */
	if (magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC)
		offset = optional + 108;
	else if (magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC)
		offset = optional + 92;
	else
		goto out;
	if (!win32_proc_read(file, offset, &count, sizeof count) ||
	    count <= IMAGE_DIRECTORY_ENTRY_IMPORT ||
	    !win32_proc_read(file, offset + sizeof count +
	    IMAGE_DIRECTORY_ENTRY_IMPORT * sizeof dir, &dir, sizeof dir) ||
	    !win32_proc_read(file, optional + fh.SizeOfOptionalHeader,
	    sections, fh.NumberOfSections * sizeof *sections))
		goto out;

	/* The list of libraries, then the name of each, are in sections. */
	rva = dir.VirtualAddress;
	for (n = 0, pass = 0; n < 1024; pass = !pass) {
		for (i = 0; i < fh.NumberOfSections; i++) {
			sh = &sections[i];
			span = sh->SizeOfRawData;
			if (rva >= sh->VirtualAddress &&
			    rva - sh->VirtualAddress < span)
				break;
		}
		if (i == fh.NumberOfSections)
			break;
		offset = (uint64_t)sh->PointerToRawData + rva -
		    sh->VirtualAddress;
		span -= rva - sh->VirtualAddress;
		if (!pass) {
			if (span < sizeof id ||
			    !win32_proc_read(file, offset, &id, sizeof id) ||
			    id.Name == 0)
				break;
			rva = id.Name;
			continue;
		}
		memset(name, 0, sizeof name);
		if (span > sizeof name - 1)
			span = sizeof name - 1;
		if (!win32_proc_read(file, offset, name, span))
			break;
		if (_stricmp(name, "msys-2.0.dll") == 0)
			result = WIN32_RUNTIME_MSYS2;
		else if (_stricmp(name, "cygwin1.dll") == 0)
			result = WIN32_RUNTIME_CYGWIN;
		if (result != 0)
			break;
		rva = dir.VirtualAddress + ++n * sizeof id;
	}

out:
	CloseHandle(file);
	return (result);
}

/*
 * The same for a program as it is found. Git has launchers for its sh and
 * bash, in bin beside the usr\bin they are in, and a launcher passes its
 * command line on as it got it.
 */
int
win32_proc_runtime(const char *program)
{
	static const char *const launchers[] = { "sh.exe", "bash.exe" };
	const char	*base;
	char		*real;
	int		 runtime;
	u_int		 i;

	if ((runtime = win32_proc_imports(program)) != 0)
		return (runtime);
	if ((base = strrchr(program, '\\')) == NULL ||
	    base - program < 4 || _strnicmp(base - 4, "\\bin", 4) != 0)
		return (0);
	base++;
	for (i = 0; i < nitems(launchers); i++) {
		if (_stricmp(base, launchers[i]) == 0)
			break;
	}
	if (i == nitems(launchers) || asprintf(&real, "%.*susr\\bin\\%s",
	    (int)(base - 4 - program), program, base) == -1)
		return (0);
	if ((runtime = win32_proc_imports(real)) != 0)
		runtime |= WIN32_RUNTIME_LAUNCHER;
	free(real);
	return (runtime);
}

/*
 * Whether the program will be told not to expand its arguments (the word
 * noglob in CYGWIN or MSYS), which also changes how it reads them.
 */
static int
win32_proc_noglob(char **env, int runtime)
{
	const char	*value, *end;
	int		 noglob = 0;

	if ((runtime & WIN32_RUNTIME_KIND) == WIN32_RUNTIME_MSYS2)
		value = win32_proc_getenv(env, "MSYS");
	else
		value = win32_proc_getenv(env, "CYGWIN");
	while (value != NULL && *value != '\0') {
		value += strspn(value, " \t");
		end = value + strcspn(value, " \t");
		if (end - value == 6 && strncmp(value, "noglob", 6) == 0)
			noglob = 1;
		else if (end - value >= 4 && strncmp(value, "glob", 4) == 0 &&
		    (end - value == 4 || value[4] == ':'))
			noglob = 0;
		value = end;
	}
	return (noglob);
}

/* The length of a string as these programs count it, in UTF-16. */
static size_t
win32_proc_units(const char *s)
{
	size_t	n = 0;

	for (; *s != '\0'; s++) {
		if (((u_char)*s & 0xc0) != 0x80)
			n++;
		if ((u_char)*s >= 0xf0)
			n++;
	}
	return (n);
}

/*
 * Add an argument for such a program. A quoted word that begins like a DOS
 * path (a drive letter, or a backslash) would be read differently again,
 * which is avoided by leaving its first character outside the quotes. With
 * noglob quotes are only taken off and nothing can quote a quote: MSYS2 can
 * be given one between single quotes and Cygwin not at all. Fails if the
 * program could not be given the argument whole.
 */
static int
win32_proc_quote_cygwin(struct win32_string *s, const char *arg, int runtime,
    int noglob)
{
	const char	*cp = arg;

	if (s->used != 0)
		win32_string_add(s, " ", 1);
	if (*arg != '\0' && *arg != '@' && strpbrk(arg, noglob ?
	    " \t\n\r\"'" : " \t\n\r\\\"'?*[(){}~") == NULL) {
		win32_string_add(s, arg, strlen(arg));
		return (0);
	}

	if (noglob) {
		if ((runtime & WIN32_RUNTIME_KIND) != WIN32_RUNTIME_MSYS2 &&
		    strchr(arg, '"') != NULL) {
			errno = EINVAL;
			return (-1);
		}
		win32_string_add(s, "\"", 1);
		for (; *cp != '\0'; cp++) {
			if (*cp == '"')
				win32_string_add(s, "\"'\"'\"", 5);
			else
				win32_string_add(s, cp, 1);
		}
		win32_string_add(s, "\"", 1);
		return (0);
	}

	if (win32_proc_units(arg) > WIN32_RUNTIME_LONGEST) {
		errno = E2BIG;
		return (-1);
	}
	if (isalpha((u_char)cp[0]) && cp[1] == ':')
		win32_string_add(s, cp++, 1);
	else if (*cp == '\\') {
		win32_string_add(s, "\\\\", 2);
		cp++;
	}
	win32_string_add(s, "\"", 1);
	for (; *cp != '\0'; cp++) {
		if (*cp == '\\' || *cp == '"')
			win32_string_add(s, "\\", 1);
		win32_string_add(s, cp, 1);
	}
	win32_string_add(s, "\"", 1);
	return (0);
}

/*
 * The name of the program on such a command line, which is only ever taken
 * out of double quotes: so it is always put in them, or a single quote in
 * it would start a quoted word.
 */
static void
win32_proc_quote_name(struct win32_string *s, const char *name)
{
	if (strchr(name, '"') != NULL) {
		win32_proc_quote(s, name);
		return;
	}
	if (s->used != 0)
		win32_string_add(s, " ", 1);
	win32_string_add(s, "\"", 1);
	win32_string_add(s, name, strlen(name));
	win32_string_add(s, "\"", 1);
}

/*
 * tmux starts a shell that is given no command as a login shell, which a
 * shell is told by a name that starts with "-": "-sh" for C:\bin\sh.exe.
 * Of the shells on Windows those of Cygwin and MSYS2 know of this.
 */
static void
win32_proc_login_name(struct win32_string *s, const char *program)
{
	const char	*base;
	char		*name;
	size_t		 len;

	if ((base = strrchr(program, '\\')) == NULL)
		base = program;
	else
		base++;
	len = strlen(base);
	if (len > 4 && _stricmp(base + len - 4, ".exe") == 0)
		len -= 4;
	if (asprintf(&name, "-%.*s", (int)len, base) == -1) {
		s->failed = 1;
		return;
	}
	win32_proc_quote_name(s, name);
	free(name);
}

/* For the tests: the command line that argv is given to a program as. */
char *
win32_proc_command_line(char *const *argv)
{
	struct win32_string	s;

	memset(&s, 0, sizeof s);
	win32_string_add(&s, "", 0);
	for (; *argv != NULL; argv++)
		win32_proc_quote(&s, *argv);
	if (s.failed) {
		free(s.data);
		return (NULL);
	}
	return (s.data);
}

static int
win32_proc_is_file(const char *path)
{
	DWORD	attributes = GetFileAttributesA(path);

	return (attributes != INVALID_FILE_ATTRIBUTES &&
	    !(attributes & FILE_ATTRIBUTE_DIRECTORY));
}

/*
 * The value of a variable in an environment list, or in ours. As in
 * win32_proc_environment(), the last of the same name is the one that counts.
 */
static const char *
win32_proc_getenv(char **env, const char *name)
{
	const char	*value = NULL;
	size_t		 len = strlen(name);

	if (env == NULL)
		return (getenv(name));
	for (; *env != NULL; env++) {
		if (_strnicmp(*env, name, len) == 0 && (*env)[len] == '=')
			value = *env + len + 1;
	}
	return (value);
}

/*
 * Find a program as execvp() would in the process it is to run in: in that
 * process's directory if it is named with one, otherwise in the directories
 * of that process's PATH and nowhere else. A name is tried as it is if it
 * has an extension, then with each extension of PATHEXT. The result is a
 * full path with backslashes.
 */
static char *
win32_proc_find(const char *name, char **env, const char *cwd)
{
	const char	*exts, *ext, *end, *base, *dirs, *dir, *path_ext;
	char		*path, *cp, *start = NULL, try[PATH_MAX];
	char		 found[PATH_MAX];
	size_t		 dirlen, extlen;
	int		 has_dir;
	DWORD		 n;

	if ((path = win32_path_in(name, win32_path_env)) == NULL)
		return (NULL);
	for (cp = path; *cp != '\0'; cp++) {
		if (*cp == '/')
			*cp = '\\';
	}
	has_dir = strchr(path, '\\') != NULL || strchr(path, ':') != NULL;
	base = strrchr(path, '\\');
	base = base == NULL ? path : base + 1;

	if ((path_ext = win32_proc_getenv(env, "PATHEXT")) == NULL ||
	    *path_ext == '\0')
		path_ext = ".COM;.EXE;.BAT;.CMD";

	/* Where to look: the one place, or each directory of PATH. */
	if (has_dir) {
		dirs = "";
		if (cwd != NULL && !win32_path_is_absolute(path) &&
		    (start = win32_path_in(cwd, win32_path_env)) != NULL)
			dirs = start;
	} else if ((dirs = win32_proc_getenv(env, "PATH")) == NULL)
		dirs = "";

	for (dir = dirs;; dir = end + 1) {
		if ((end = strchr(dir, ';')) == NULL || has_dir)
			end = dir + strlen(dir);
		dirlen = end - dir;
		/* An empty entry in PATH is not the current directory. */
		if (dirlen != 0 || has_dir) {
			for (ext = "", exts = path_ext;;) {
				extlen = strcspn(ext, ";");
				/* As it is only if it has an extension. */
				if ((extlen != 0 ||
				    strchr(base, '.') != NULL) &&
				    (size_t)snprintf(try, sizeof try,
				    "%.*s%s%s%.*s", (int)dirlen, dir,
				    dirlen != 0 ? "\\" : "", path, (int)extlen,
				    ext) < sizeof try) {
					n = GetFullPathNameA(try, sizeof found,
					    found, NULL);
					if (n != 0 && n < sizeof found &&
					    win32_proc_is_file(found)) {
						free(start);
						free(path);
						return (strdup(found));
					}
				}
				if (*exts == '\0')
					break;
				ext = exts;
				exts += strcspn(exts, ";");
				if (*exts == ';')
					exts++;
			}
		}
		if (*end == '\0' || has_dir)
			break;
	}
	free(start);
	free(path);
	errno = ENOENT;
	return (NULL);
}

static int
win32_proc_has_suffix(const char *s, const char *suffix)
{
	size_t	len = strlen(s), slen = strlen(suffix);

	return (len >= slen && _stricmp(s + len - slen, suffix) == 0);
}

/* Is this program the Windows command interpreter? */
static int
win32_proc_is_cmd(const char *path)
{
	const char	*base;

	if ((base = strrchr(path, '\\')) == NULL)
		base = path;
	else
		base++;
	return (_stricmp(base, "cmd.exe") == 0 || _stricmp(base, "cmd") == 0);
}

/*
 * Work out the program to start and its command line. A shell is given a
 * command as "sh -c" would be: the command interpreter takes it after /c,
 * whole and unquoted, and any other shell after -c as one argument.
 */
static int
win32_proc_command(struct win32_spawn *sp, char **program, char **line,
    int *login)
{
	struct win32_string	  s;
	char			**argv, *comspec;
	int			  runtime, noglob, saved_errno;

	memset(&s, 0, sizeof s);
	*program = NULL;
	*line = NULL;
	*login = 0;

	if (sp->argv != NULL && sp->argv[0] != NULL) {
		if ((*program = win32_proc_find(sp->argv[0], sp->env,
		    sp->cwd)) == NULL)
			return (-1);
		if (win32_proc_has_suffix(*program, ".bat") ||
		    win32_proc_has_suffix(*program, ".cmd")) {
			/*
			 * A script, which only the interpreter can run, and
			 * the interpreter reads its command line by rules of
			 * its own: inside quotes everything is literal but a
			 * quote, which ends them, and %, which starts a
			 * variable. An argument with either cannot be given
			 * safely (nor can a line break), so is refused.
			 */
			for (argv = sp->argv + 1; *argv != NULL; argv++) {
				if (strpbrk(*argv, "\"%\r\n") != NULL) {
					free(*program);
					*program = NULL;
					errno = EINVAL;
					return (-1);
				}
			}
			if ((comspec = win32_proc_find("/bin/sh", NULL,
			    NULL)) == NULL)
				goto fail;
			win32_proc_quote(&s, comspec);
			win32_string_add(&s, " /d /s /c \"\"", 12);
			win32_string_add(&s, *program, strlen(*program));
			win32_string_add(&s, "\"", 1);
			for (argv = sp->argv + 1; *argv != NULL; argv++) {
				win32_string_add(&s, " \"", 2);
				win32_string_add(&s, *argv, strlen(*argv));
				win32_string_add(&s, "\"", 1);
			}
			win32_string_add(&s, "\"", 1);
			free(*program);
			*program = comspec;
		} else if ((runtime = win32_proc_runtime(*program)) != 0) {
			noglob = win32_proc_noglob(sp->env, runtime);
			win32_proc_quote_name(&s, sp->argv[0]);
			for (argv = sp->argv + 1; *argv != NULL; argv++) {
				if (win32_proc_quote_cygwin(&s, *argv, runtime,
				    noglob) != 0)
					goto refused;
			}
		} else {
			for (argv = sp->argv; *argv != NULL; argv++)
				win32_proc_quote(&s, *argv);
		}
	} else if (sp->shell != NULL) {
		if ((*program = win32_proc_find(sp->shell, sp->env,
		    sp->cwd)) == NULL)
			return (-1);
		runtime = win32_proc_runtime(*program);
		if (runtime != 0 && sp->cmd == NULL) {
			/* A launcher has to be asked in words. */
			*login = 1;
			if (runtime & WIN32_RUNTIME_LAUNCHER) {
				win32_proc_quote_name(&s, *program);
				win32_string_add(&s, " --login", 8);
			} else
				win32_proc_login_name(&s, *program);
		} else if (runtime != 0)
			win32_proc_quote_name(&s, *program);
		else
			win32_proc_quote(&s, *program);
		if (sp->cmd != NULL && win32_proc_is_cmd(*program)) {
			win32_string_add(&s, " /d /s /c \"", 11);
			win32_string_add(&s, sp->cmd, strlen(sp->cmd));
			win32_string_add(&s, "\"", 1);
		} else if (sp->cmd != NULL) {
			win32_string_add(&s, " -c", 3);
			if (runtime == 0)
				win32_proc_quote(&s, sp->cmd);
			else {
				noglob = win32_proc_noglob(sp->env, runtime);
				if (win32_proc_quote_cygwin(&s, sp->cmd,
				    runtime, noglob) != 0)
					goto refused;
			}
		}
	} else {
		errno = EINVAL;
		return (-1);
	}
	if (s.failed || s.data == NULL)
		goto fail;
	*line = s.data;
	return (0);

refused:
	saved_errno = errno;
	free(s.data);
	free(*program);
	*program = NULL;
	errno = saved_errno;
	return (-1);

fail:
	free(s.data);
	free(*program);
	*program = NULL;
	errno = ENOMEM;
	return (-1);
}

static int
win32_proc_compare_env(const void *a, const void *b)
{
	const char	*sa = *(char *const *)a, *sb = *(char *const *)b;
	size_t		 la = strcspn(sa, "="), lb = strcspn(sb, "=");
	int		 result;

	result = _strnicmp(sa, sb, la < lb ? la : lb);
	if (result != 0)
		return (result);
	return (la < lb ? -1 : la > lb);
}

/*
 * Make an environment block: the variables sorted by name without regard to
 * case, each ended by a NUL, and another NUL at the end. Windows has one
 * variable where tmux may have two whose names differ only in case; the one
 * given last is kept, and one more may be given to go after them all.
 */
static char *
win32_proc_environment(char **env, char *extra)
{
	struct win32_string	  s;
	char			**all, **sorted;
	size_t			  n, i, j;

	for (n = 0; env[n] != NULL; n++)
		;
	if ((all = calloc(n + 2, sizeof *all)) == NULL)
		return (NULL);
	memcpy(all, env, n * sizeof *all);
	if (extra != NULL)
		all[n++] = extra;
	if ((sorted = calloc(n + 1, sizeof *sorted)) == NULL) {
		free(all);
		return (NULL);
	}
	/* Keep the last of each name, then sort. */
	for (i = 0, j = 0; i < n; i++) {
		size_t	k, len = strcspn(all[i], "=");

		if (len == 0 || all[i][len] != '=')
			continue;
		for (k = i + 1; k < n; k++) {
			if (strcspn(all[k], "=") == len &&
			    _strnicmp(all[k], all[i], len) == 0)
				break;
		}
		if (k == n)
			sorted[j++] = all[i];
	}
	qsort(sorted, j, sizeof *sorted, win32_proc_compare_env);

	memset(&s, 0, sizeof s);
	for (i = 0; i < j; i++)
		win32_string_add(&s, sorted[i], strlen(sorted[i]) + 1);
	win32_string_add(&s, "", 1);
	win32_string_add(&s, "", 1);
	free(sorted);
	free(all);
	if (s.failed) {
		free(s.data);
		return (NULL);
	}
	return (s.data);
}

/*
 * A pipe with one end that can be used without ever blocking for good.
 * Both ends are closed to other processes until one is made inheritable.
 */
static int
win32_proc_pipe(HANDLE *rd, HANDLE *wr, int rd_overlapped, int wr_overlapped)
{
	static volatile LONG	counter;
	u_char			random[8];
	char			name[128];

	BCryptGenRandom(NULL, random, sizeof random,
	    BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	snprintf(name, sizeof name, "\\\\.\\pipe\\tmux-%lu-%ld-"
	    "%02x%02x%02x%02x%02x%02x%02x%02x", GetCurrentProcessId(),
	    InterlockedIncrement(&counter), random[0], random[1], random[2],
	    random[3], random[4], random[5], random[6], random[7]);

	*rd = CreateNamedPipeA(name, PIPE_ACCESS_INBOUND|
	    FILE_FLAG_FIRST_PIPE_INSTANCE|
	    (rd_overlapped ? FILE_FLAG_OVERLAPPED : 0),
	    PIPE_TYPE_BYTE|PIPE_WAIT|PIPE_REJECT_REMOTE_CLIENTS, 1, 65536,
	    65536, 0, NULL);
	if (*rd == INVALID_HANDLE_VALUE)
		return (-1);
	*wr = CreateFileA(name, GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
	    wr_overlapped ? FILE_FLAG_OVERLAPPED : 0, NULL);
	if (*wr == INVALID_HANDLE_VALUE) {
		CloseHandle(*rd);
		*rd = INVALID_HANDLE_VALUE;
		return (-1);
	}
	return (0);
}

static void
win32_proc_close(HANDLE *h)
{
	if (*h != INVALID_HANDLE_VALUE && *h != NULL)
		CloseHandle(*h);
	*h = INVALID_HANDLE_VALUE;
}

/* What win32_proc_create() is asked for. */
struct win32_proc_start {
	const char	*program;
	char		*line;
	char		*environment;	/* or NULL for ours */
	const char	*cwd;		/* or NULL for ours */

	HPCON		 hpc;		/* in a pseudo console, or */
	HANDLE		 in;		/* these standard handles, or */
	HANDLE		 out;
	HANDLE		 err;
	int		 share;		/* our own standard handles */
	HANDLE		 extra;		/* one more handle to inherit */

	DWORD		 flags;
};

static int
win32_proc_create(struct win32_proc_start *ps, PROCESS_INFORMATION *pi)
{
	STARTUPINFOEXA	 si;
	HANDLE		 handles[4];
	SIZE_T		 size = 0;
	DWORD		 flags = ps->flags, n = 0;
	char		*cwd = NULL, *cp;
	BOOL		 ok, listed, inherit = FALSE;

	memset(&si, 0, sizeof si);
	si.StartupInfo.cb = sizeof si;

	if (ps->cwd != NULL) {
		if ((cwd = win32_path_in(ps->cwd, win32_path_env)) == NULL) {
			errno = ENOMEM;
			return (-1);
		}
		for (cp = cwd; *cp != '\0'; cp++) {
			if (*cp == '/')
				*cp = '\\';
		}
	}

	if (ps->share) {
		inherit = TRUE;
	} else {
		InitializeProcThreadAttributeList(NULL, 1, 0, &size);
		if ((si.lpAttributeList = malloc(size)) == NULL ||
		    !InitializeProcThreadAttributeList(si.lpAttributeList, 1,
		    0, &size)) {
			free(si.lpAttributeList);
			free(cwd);
			errno = ENOMEM;
			return (-1);
		}
		flags |= EXTENDED_STARTUPINFO_PRESENT;
		/*
		 * Always say which standard handles: otherwise the program
		 * is given ours, which are not its pseudo console when we
		 * have no console ourselves, as the server has not.
		 */
		si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
		if (ps->hpc != NULL) {
			listed = UpdateProcThreadAttribute(si.lpAttributeList,
			    0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, ps->hpc,
			    sizeof ps->hpc, NULL, NULL);
		} else {
			si.StartupInfo.hStdInput = ps->in;
			si.StartupInfo.hStdOutput = ps->out;
			si.StartupInfo.hStdError = ps->err;
			/* Only these are inherited, each named once. */
			handles[n++] = ps->in;
			if (ps->out != ps->in)
				handles[n++] = ps->out;
			if (ps->err != ps->in && ps->err != ps->out)
				handles[n++] = ps->err;
			if (ps->extra != NULL)
				handles[n++] = ps->extra;
			listed = UpdateProcThreadAttribute(si.lpAttributeList,
			    0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles,
			    n * sizeof handles[0], NULL, NULL);
			inherit = TRUE;
		}
		/*
		 * Without its list the program would inherit every handle
		 * of ours that can be, or have no terminal: do not start it.
		 */
		if (!listed) {
			DeleteProcThreadAttributeList(si.lpAttributeList);
			free(si.lpAttributeList);
			free(cwd);
			errno = EIO;
			return (-1);
		}
	}

	ok = CreateProcessA(ps->program, ps->line, NULL, NULL, inherit, flags,
	    ps->environment, cwd, &si.StartupInfo, pi);
	if (!ok) {
		switch (GetLastError()) {
		case ERROR_FILE_NOT_FOUND:
		case ERROR_PATH_NOT_FOUND:
		case ERROR_DIRECTORY:
			errno = ENOENT;
			break;
		case ERROR_ACCESS_DENIED:
			errno = EACCES;
			break;
		case ERROR_BAD_EXE_FORMAT:
			errno = ENOEXEC;
			break;
		case ERROR_NOT_ENOUGH_MEMORY:
			errno = ENOMEM;
			break;
		default:
			errno = EIO;
			break;
		}
	}
	if (si.lpAttributeList != NULL) {
		DeleteProcThreadAttributeList(si.lpAttributeList);
		free(si.lpAttributeList);
	}
	free(cwd);
	return (ok ? 0 : -1);
}

/*
 * Nothing, to read from or to write to. Not one handle for both, as one
 * /dev/null would do: a program built on Cygwin closes the handle of a
 * standard stream it redirects, and if its standard input had the same
 * handle as its standard error that would be gone too.
 */
static HANDLE
win32_proc_null(DWORD access)
{
	SECURITY_ATTRIBUTES	sa = { sizeof sa, NULL, TRUE };

	return (CreateFileA("NUL", access, FILE_SHARE_READ|FILE_SHARE_WRITE,
	    &sa, OPEN_EXISTING, 0, NULL));
}

/*
 * Start a program. With a size it runs in a new pseudo console and *master
 * is the descriptor for that; otherwise its standard streams are tmux's
 * descriptors in, out and err, or nothing for any that is -1. Returns the
 * process ID, which waitpid() and kill() then know.
 */
pid_t
win32_spawn(struct win32_spawn *sp, int *master, char *tty, size_t ttylen)
{
	struct win32_proc_start	 ps;
	PROCESS_INFORMATION	 pi;
	struct win32_pty	*pty = NULL;
	struct win32_fd		*e = NULL;
	HANDLE			 in_rd, in_wr, out_rd, out_wr, err_rd, err_wr;
	HANDLE			 null = INVALID_HANDLE_VALUE;
	HANDLE			 null_in = INVALID_HANDLE_VALUE;
	HPCON			 hpc = NULL;
	SOCKET			 s;
	COORD			 size;
	static char		 here[] = "CHERE_INVOKING=1";
	char			*program = NULL, *extra = NULL;
	int			 saved_errno, login;

	in_rd = in_wr = out_rd = out_wr = INVALID_HANDLE_VALUE;
	err_rd = err_wr = INVALID_HANDLE_VALUE;
	memset(&ps, 0, sizeof ps);

	if (win32_proc_command(sp, &program, &ps.line, &login) != 0)
		return (-1);
	ps.program = program;
	ps.cwd = sp->cwd;
	/*
	 * A login shell of Cygwin's changes to the home directory unless it
	 * finds this variable, which its own "open a shell here" sets.
	 */
	if (login)
		extra = here;
	if ((sp->env != NULL || extra != NULL) &&
	    (ps.environment = win32_proc_environment(sp->env != NULL ?
	    sp->env : environ, extra)) == NULL) {
		errno = ENOMEM;
		goto fail;
	}

	if (sp->ws != NULL) {
		/* Its end of each pipe is an ordinary handle, ours is not. */
		if (win32_proc_pipe(&in_rd, &in_wr, 0, 1) != 0 ||
		    win32_proc_pipe(&out_rd, &out_wr, 1, 0) != 0) {
			errno = EMFILE;
			goto fail;
		}
		size.X = sp->ws->ws_col != 0 ? sp->ws->ws_col : 80;
		size.Y = sp->ws->ws_row != 0 ? sp->ws->ws_row : 24;
		if (FAILED(CreatePseudoConsole(size, in_rd, out_wr, 0, &hpc))) {
			hpc = NULL;
			errno = ENOTTY;
			goto fail;
		}
		ps.hpc = hpc;
	} else {
		null_in = win32_proc_null(GENERIC_READ);
		null = win32_proc_null(GENERIC_WRITE);
		if (null_in == INVALID_HANDLE_VALUE ||
		    null == INVALID_HANDLE_VALUE) {
			errno = EMFILE;
			goto fail;
		}
		ps.in = null_in;
		ps.out = ps.err = null;
		ps.flags = CREATE_NO_WINDOW;
		if (sp->in != -1) {
			if (win32_proc_pipe(&in_rd, &in_wr, 0, 1) != 0) {
				errno = EMFILE;
				goto fail;
			}
			SetHandleInformation(in_rd, HANDLE_FLAG_INHERIT,
			    HANDLE_FLAG_INHERIT);
			ps.in = in_rd;
		}
		if (sp->out != -1) {
			if (win32_proc_pipe(&out_rd, &out_wr, 1, 0) != 0) {
				errno = EMFILE;
				goto fail;
			}
			SetHandleInformation(out_wr, HANDLE_FLAG_INHERIT,
			    HANDLE_FLAG_INHERIT);
			ps.out = out_wr;
		}
		if (sp->err != -1 && sp->err == sp->out)
			ps.err = out_wr;
		else if (sp->err != -1) {
			if (win32_proc_pipe(&err_rd, &err_wr, 1, 0) != 0) {
				errno = EMFILE;
				goto fail;
			}
			SetHandleInformation(err_wr, HANDLE_FLAG_INHERIT,
			    HANDLE_FLAG_INHERIT);
			ps.err = err_wr;
		}
	}

	if (win32_proc_create(&ps, &pi) != 0)
		goto fail;
	CloseHandle(pi.hThread);

	/* The program has its ends now. */
	win32_proc_close(&in_rd);
	win32_proc_close(&out_wr);
	win32_proc_close(&err_wr);
	win32_proc_close(&null);
	win32_proc_close(&null_in);

	if (sp->ws != NULL) {
		e = win32_tty_open_pty(hpc, in_wr, out_rd, sp->ws, tty, ttylen,
		    &pty);
		in_wr = out_rd = INVALID_HANDLE_VALUE;
		hpc = NULL;	/* the descriptor has it now, or it is closed */
		if (e == NULL) {
			TerminateProcess(pi.hProcess, 1);
			CloseHandle(pi.hProcess);
			errno = EMFILE;
			goto fail;
		}
		*master = (int)e->s;
	} else {
		/*
		 * Each stream is copied to or from a socket of our own for
		 * the same connection as tmux's descriptor, which tmux is
		 * about to close.
		 */
		if (sp->in != -1 && sp->in == sp->out) {
			if ((s = win32_fd_copy(sp->in)) != INVALID_SOCKET)
				win32_bridge_attach(s, out_rd, in_wr);
			else {
				win32_proc_close(&out_rd);
				win32_proc_close(&in_wr);
			}
		} else {
			if (sp->in != -1 &&
			    (s = win32_fd_copy(sp->in)) != INVALID_SOCKET) {
				win32_bridge_attach(s, INVALID_HANDLE_VALUE,
				    in_wr);
			} else
				win32_proc_close(&in_wr);
			if (sp->out != -1 &&
			    (s = win32_fd_copy(sp->out)) != INVALID_SOCKET) {
				win32_bridge_attach(s, out_rd,
				    INVALID_HANDLE_VALUE);
			} else
				win32_proc_close(&out_rd);
		}
		in_wr = out_rd = INVALID_HANDLE_VALUE;
		if (err_rd != INVALID_HANDLE_VALUE) {
			if ((s = win32_fd_copy(sp->err)) != INVALID_SOCKET) {
				win32_bridge_attach(s, err_rd,
				    INVALID_HANDLE_VALUE);
			} else
				win32_proc_close(&err_rd);
			err_rd = INVALID_HANDLE_VALUE;
		}
	}

	if (pty != NULL)
		win32_pty_set_process(pty, pi.hProcess);
	if (win32_proc_add(pi.hProcess, pi.dwProcessId, pty) != 0) {
		if (pty != NULL)
			win32_pty_unref(pty);
		TerminateProcess(pi.hProcess, 1);
		CloseHandle(pi.hProcess);
		if (e != NULL)
			win32_close((int)e->s);
		errno = ENOMEM;
		goto fail;
	}
	free(program);
	free(ps.line);
	free(ps.environment);
	return (pi.dwProcessId);

fail:
	saved_errno = errno;
	win32_proc_close(&in_rd);
	win32_proc_close(&in_wr);
	win32_proc_close(&out_rd);
	win32_proc_close(&out_wr);
	win32_proc_close(&err_rd);
	win32_proc_close(&err_wr);
	win32_proc_close(&null);
	win32_proc_close(&null_in);
	if (hpc != NULL)
		ClosePseudoConsole(hpc);
	free(program);
	free(ps.line);
	free(ps.environment);
	errno = saved_errno;
	return (-1);
}

/*
 * exec. There is no replacing this process with another program, so start
 * the program with our console and standard handles, wait for it and exit
 * as it did. Only the client does this, to run a command once detached.
 */
static int
win32_proc_exec(struct win32_spawn *sp)
{
	struct win32_proc_start	 ps;
	PROCESS_INFORMATION	 pi;
	char			*program;
	DWORD			 code = 1;
	int			 login;

	memset(&ps, 0, sizeof ps);
	if (win32_proc_command(sp, &program, &ps.line, &login) != 0)
		return (-1);
	ps.program = program;
	ps.share = 1;
	/* The program gets the console as we found it. */
	win32_bridge_drain();
	fflush(NULL);
	win32_tty_suspend();
	if (win32_proc_create(&ps, &pi) != 0) {
		free(program);
		free(ps.line);
		return (-1);
	}
	win32_tty_restore();
	CloseHandle(pi.hThread);
	WaitForSingleObject(pi.hProcess, INFINITE);
	GetExitCodeProcess(pi.hProcess, &code);
	exit(code);
}

int
win32_execl(const char *path, __unused const char *arg0, ...)
{
	struct win32_spawn	 sp;
	const char		*args[16];
	char			*argv[17];
	va_list			 ap;
	u_int			 n = 0, i;

	va_start(ap, arg0);
	while (n < nitems(args) &&
	    (args[n] = va_arg(ap, const char *)) != NULL)
		n++;
	va_end(ap);

	memset(&sp, 0, sizeof sp);
	if (n == 0)
		sp.shell = path;
	else if (n == 2 && strcmp(args[0], "-c") == 0) {
		sp.shell = path;
		sp.cmd = args[1];
	} else {
		argv[0] = (char *)path;
		for (i = 0; i < n; i++)
			argv[i + 1] = (char *)args[i];
		argv[n + 1] = NULL;
		sp.argv = argv;
	}
	return (win32_proc_exec(&sp));
}

int
win32_execvp(__unused const char *file, char *const *argv)
{
	struct win32_spawn	sp;

	memset(&sp, 0, sizeof sp);
	sp.argv = (char **)argv;
	return (win32_proc_exec(&sp));
}

/*
 * Starting the server. On Unix the client forks and the child becomes the
 * server. Here this program is started again with the same command line and
 * told through the environment that it is to be the server: tmux's own code
 * then takes it down the same path as far as win32_spawn_server(), because
 * connect() fails in it and flock() succeeds (see win32-fd.c and
 * win32-file.c).
 *
 * It is started by way of a process in between, which does nothing else and
 * exits at once, so that the server is nobody's child: whatever ends the
 * client "and all it started" (a terminal being closed, a build system
 * cleaning up) must not end the server with it. That is what daemon() is
 * for on Unix. The server therefore has to say which process it is, and
 * waits for the client to leave it the socket to the client and the lock
 * before going on (win32_pass_leave() and win32_pass_take()).
 */
#define WIN32_SERVER_VARIABLE	"TMUX_WIN32_SERVER"

static struct win32_fd	*win32_server_fd;

/*
 * Start this program again, detached, with the variable set to a value and
 * one inheritable handle for it besides its standard ones.
 */
static int
win32_proc_again(const char *value, HANDLE extra, PROCESS_INFORMATION *pi)
{
	struct win32_proc_start	 ps;
	char			 program[PATH_MAX];
	HANDLE			 null, null_in;
	int			 result, saved_errno;

	memset(&ps, 0, sizeof ps);
	if (GetModuleFileNameA(NULL, program, sizeof program) == 0) {
		errno = ENOMEM;
		return (-1);
	}
	null_in = win32_proc_null(GENERIC_READ);
	null = win32_proc_null(GENERIC_WRITE);
	if (null_in == INVALID_HANDLE_VALUE || null == INVALID_HANDLE_VALUE ||
	    (ps.line = strdup(GetCommandLineA())) == NULL) {
		win32_proc_close(&null);
		win32_proc_close(&null_in);
		errno = ENOMEM;
		return (-1);
	}
	ps.program = program;
	ps.in = null_in;
	ps.out = ps.err = null;
	ps.extra = extra;
	/* No console, and not in the job of whatever started us. */
	ps.flags = DETACHED_PROCESS|CREATE_NEW_PROCESS_GROUP|
	    CREATE_BREAKAWAY_FROM_JOB;

	_putenv_s(WIN32_SERVER_VARIABLE, value);
	if ((result = win32_proc_create(&ps, pi)) != 0) {
		/* Not every job lets a process out of it. */
		ps.flags &= ~CREATE_BREAKAWAY_FROM_JOB;
		result = win32_proc_create(&ps, pi);
	}
	saved_errno = errno;
	_putenv_s(WIN32_SERVER_VARIABLE, "");
	environ = _environ;
	free(ps.line);
	CloseHandle(null);
	CloseHandle(null_in);
	errno = saved_errno;
	return (result);
}

pid_t
win32_spawn_server(int *fd)
{
	PROCESS_INFORMATION	 pi;
	struct win32_fd		*e;
	SOCKET			 sv[2];
	HANDLE			 map;
	char			 value[128];
	DWORD			 pid, code = 1;

	if (win32_server_child) {
		/* We are the new process, with what was left for us. */
		win32_server_child = 0;
		*fd = (int)win32_server_fd->s;
		return (0);
	}

	if (win32_fd_pair(sv) != 0) {
		win32_fd_set_error();
		return (-1);
	}
	if ((e = win32_fd_add(sv[0], WIN32_FD_SOCKET)) == NULL) {
		closesocket(sv[0]);
		closesocket(sv[1]);
		errno = ENOMEM;
		return (-1);
	}
	e->family = AF_UNIX;
	if (win32_pass_create(e) != 0) {
		errno = ENOMEM;
		goto fail;
	}

	/*
	 * The new processes inherit the handle of the connection's shared
	 * memory, which has the same value in them as here.
	 */
	map = win32_pass_handle(e);
	SetHandleInformation(map, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
	snprintf(value, sizeof value, "%llx,%lu,1",
	    (unsigned long long)(uintptr_t)map, GetCurrentProcessId());
	if (win32_proc_again(value, map, &pi) != 0) {
		SetHandleInformation(map, HANDLE_FLAG_INHERIT, 0);
		goto fail;
	}
	SetHandleInformation(map, HANDLE_FLAG_INHERIT, 0);
	CloseHandle(pi.hThread);
	/* It only starts the server, so it is not long. */
	if (WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0)
		GetExitCodeProcess(pi.hProcess, &code);
	CloseHandle(pi.hProcess);
	if (code != 0 || win32_pass_leave(e, sv[1],
	    win32_file_lock_handle(), &pid) != 0) {
		win32_log("server start failed: code %lu, error %lu", code,
		    GetLastError());
		errno = EIO;
		goto fail;
	}
	win32_log("server %lu has the socket", pid);
	closesocket(sv[1]);
	e->peer_pid = pid;

	*fd = (int)sv[0];
	return (pid);

fail:
	closesocket(sv[1]);
	win32_close((int)sv[0]);
	return (-1);
}

/*
 * Start up, before main().
 */
void
win32_proc_init(void)
{
	PROCESS_INFORMATION	 pi;
	const char		*value;
	char			 name[128], *pid, *stage;
	HANDLE			 map;

	InitializeCriticalSection(&win32_signal_lock);
	InitializeCriticalSection(&win32_children_lock);
	win32_children_event = CreateEventA(NULL, TRUE, FALSE, NULL);
	SetConsoleCtrlHandler(win32_proc_console_event, TRUE);
	atexit(win32_proc_exit);

	/* Are we started for a new server? */
	value = getenv(WIN32_SERVER_VARIABLE);
	if (value == NULL || *value == '\0')
		return;
	if (strlcpy(name, value, sizeof name) >= sizeof name ||
	    (pid = strchr(name, ',')) == NULL ||
	    (stage = strchr(pid + 1, ',')) == NULL)
		ExitProcess(1);
	*pid++ = '\0';
	*stage++ = '\0';
	_putenv_s(WIN32_SERVER_VARIABLE, "");
	environ = _environ;

	map = (HANDLE)(uintptr_t)strtoull(name, NULL, 16);
	if (map == NULL || (strcmp(stage, "1") != 0 && strcmp(stage, "2") != 0))
		ExitProcess(1);

	if (strcmp(stage, "1") == 0) {
		/* The process in between: start the server and go. */
		snprintf(name + strlen(name), sizeof name - strlen(name),
		    ",%s,2", pid);
		if (win32_proc_again(name, map, &pi) != 0) {
			win32_log("server not started: error %lu",
			    GetLastError());
			ExitProcess(1);
		}
		ExitProcess(0);
	}

	/*
	 * The server: the socket to the client and the lock it holds are
	 * waiting, and the lock is needed first.
	 */
	SetHandleInformation(map, HANDLE_FLAG_INHERIT, 0);
	win32_server_fd = win32_pass_take(map, strtoul(pid, NULL, 10));
	if (win32_server_fd == NULL) {
		win32_log("server: nothing taken from client %s: error %lu",
		    pid, GetLastError());
		ExitProcess(1);
	}
	win32_log("server: started for client %s", pid);
	win32_server_child = 1;
}
