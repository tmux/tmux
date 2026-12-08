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
#include <sys/ioctl.h>
#include <sys/socket.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>

#include "compat.h"
#include "win32-internal.h"

/*
 * Terminals for native Windows. There are three kinds of terminal
 * descriptor, all of them sockets:
 *
 * - A pane's: a pseudo console, with threads copying between the socket and
 *   its two pipes (a bridge, see win32-fd.c).
 *
 * - The client's console, in the client. A console can only be used by the
 *   processes attached to it, so the client keeps it and two threads copy
 *   between it and a socket, whose other end is the descriptor passed to the
 *   server.
 *
 * - The same, in the server. The mode and size of the client's terminal are
 *   at the start of the shared memory of the connection the descriptor was
 *   passed on (see win32-fd.c), which tcsetattr() and ioctl() in the server
 *   write and read.
 */
enum win32_tty_kind {
	WIN32_TTY_PTY,
	WIN32_TTY_CONSOLE,
	WIN32_TTY_REMOTE
};

struct win32_pty {
	CRITICAL_SECTION	 lock;
	HPCON			 hpc;		/* NULL once closed */
	int			 hungup;
	HANDLE			 process;	/* the program started in it */
	volatile LONG		 references;
};

struct win32_tty {
	enum win32_tty_kind	 kind;
	char			 name[64];

	/* A pseudo console. */
	struct win32_pty	*pty;
	struct termios		 tio;
	struct winsize		 ws;

	/* The client's console, in the server. */
	HANDLE			 map;
	struct win32_tty_shared	*shared;
};

/* The mode a terminal starts in. */
static void
win32_tty_default(struct termios *tio)
{
	memset(tio, 0, sizeof *tio);
	tio->c_iflag = ICRNL|IXON|IUTF8;
	tio->c_oflag = OPOST|ONLCR;
	tio->c_cflag = CREAD|CS8|HUPCL;
	tio->c_lflag = ISIG|ICANON|IEXTEN|ECHO|ECHOE|ECHOK|ECHOCTL|ECHOKE;
	tio->c_cc[VEOF] = 4;
	tio->c_cc[VERASE] = 0x7f;	/* what the Backspace key sends */
	tio->c_cc[VINTR] = 3;
	tio->c_cc[VKILL] = 21;
	tio->c_cc[VMIN] = 1;
	tio->c_cc[VQUIT] = 28;
	tio->c_cc[VSTART] = 17;
	tio->c_cc[VSTOP] = 19;
	tio->c_cc[VSUSP] = 26;
	tio->c_cc[VWERASE] = 23;
	tio->c_cc[VLNEXT] = 22;
	tio->c_cc[VREPRINT] = 18;
	tio->c_ispeed = tio->c_ospeed = 38400;
}

/*
 * Write UTF-8 to a console as characters, so that it does not matter what
 * code page the console is set to. The bytes of a character may come in
 * separate pieces; the start of one is kept until the rest is here.
 */
void
win32_console_write(HANDLE out, struct win32_utf8 *u, const char *data,
    size_t len)
{
	char	 buf[16384 + sizeof u->held];
	WCHAR	 wide[16384 + sizeof u->held], *wp;
	size_t	 total, keep, need, i;
	u_char	 c;
	DWORD	 written;
	int	 n;

	while (len != 0) {
		total = len;
		if (total > sizeof buf - u->nheld)
			total = sizeof buf - u->nheld;
		memcpy(buf, u->held, u->nheld);
		memcpy(buf + u->nheld, data, total);
		data += total;
		len -= total;
		total += u->nheld;
		u->nheld = 0;

		keep = 0;
		for (i = 1; i <= 3 && i <= total; i++) {
			c = buf[total - i];
			if ((c & 0xc0) == 0x80)
				continue;
			if (c >= 0xc0) {
				need = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
				if (i < need)
					keep = i;
			}
			break;
		}
		total -= keep;
		memcpy(u->held, buf + total, keep);
		u->nheld = keep;
		if (total == 0)
			continue;

		n = MultiByteToWideChar(CP_UTF8, 0, buf, (int)total, wide,
		    nitems(wide));
		for (wp = wide; n > 0; wp += written, n -= written) {
			if (!WriteConsoleW(out, wp, n, &written, NULL) ||
			    written == 0)
				break;
		}
	}
}

/*
 * Pseudo consoles.
 *
 * Closing one waits for the last of its output to be taken, which on
 * Windows before 11 24H2 means it can wait for ever on the thread that
 * should be taking it. So it is never closed on the main thread.
 */
typedef HRESULT (WINAPI *win32_pty_release_fn)(HPCON);

void
win32_pty_unref(struct win32_pty *pty)
{
	if (InterlockedDecrement(&pty->references) != 0)
		return;
	if (pty->process != NULL)
		CloseHandle(pty->process);
	DeleteCriticalSection(&pty->lock);
	free(pty);
}

/* Say which program was started in a pseudo console. */
void
win32_pty_set_process(struct win32_pty *pty, HANDLE process)
{
	HANDLE	copy;

	if (DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(),
	    &copy, SYNCHRONIZE|PROCESS_TERMINATE, FALSE, 0))
		pty->process = copy;
}

static DWORD WINAPI
win32_pty_close(void *arg)
{
	struct win32_pty	*pty = arg;
	HPCON			 hpc;

	EnterCriticalSection(&pty->lock);
	hpc = pty->hpc;
	pty->hpc = NULL;
	LeaveCriticalSection(&pty->lock);
	if (hpc != NULL) {
		win32_log("pty %p: closing", hpc);
		ClosePseudoConsole(hpc);
		win32_log("pty %p: closed", hpc);
	}
	/*
	 * Closing the pseudo console tells the programs in it to exit, as a
	 * hangup does, and Windows gives a program 5 seconds to do so. But
	 * one that had not finished starting when it was closed can miss
	 * being told (seen on Windows 11 build 26300): end the program that
	 * was started in it if it is still there after that long.
	 */
	if (pty->process != NULL &&
	    WaitForSingleObject(pty->process, 5000) == WAIT_TIMEOUT) {
		win32_log("pty %p: its program did not exit, ending it", hpc);
		TerminateProcess(pty->process, 0xC000013A);
	}
	win32_pty_unref(pty);
	return (0);
}

/*
 * The program in a pseudo console has exited. The console itself stays, so
 * nothing would tell tmux that the pane's output has ended: let go of it
 * where Windows can do that (11 24H2 and later, where it then ends when the
 * last program using it does), otherwise close it. Not on the main thread.
 * Letting go does not free the pseudo console: it is still closed later,
 * as Microsoft's description of ReleasePseudoConsole() says it must be.
 */
void
win32_pty_hangup(struct win32_pty *pty)
{
	win32_pty_release_fn	release;
	HPCON			hpc = NULL;

	release = (win32_pty_release_fn)(void *)GetProcAddress(
	    GetModuleHandleA("kernel32.dll"), "ReleasePseudoConsole");

	EnterCriticalSection(&pty->lock);
	if (pty->hpc != NULL && !pty->hungup) {
		pty->hungup = 1;
		if (release != NULL)
			release(pty->hpc);
		else {
			hpc = pty->hpc;
			pty->hpc = NULL;
		}
	}
	LeaveCriticalSection(&pty->lock);
	win32_log("pty: program exited, %s", release != NULL ? "released" :
	    "closing");
	if (hpc != NULL)
		ClosePseudoConsole(hpc);
}

/*
 * Make the descriptor for a pseudo console from the handle to write its
 * input to and the handle to read its output from, both overlapped. Gives
 * the caller a reference to the pseudo console too, for win32_pty_hangup().
 * On failure everything given is closed.
 */
struct win32_fd *
win32_tty_open_pty(HPCON hpc, HANDLE in, HANDLE out, const struct winsize *ws,
    char *name, size_t len, struct win32_pty **ptyp)
{
	static volatile LONG	 next;
	struct win32_fd		*e;
	struct win32_tty	*tty;
	struct win32_pty	*pty;

	*ptyp = NULL;
	tty = calloc(1, sizeof *tty);
	pty = calloc(1, sizeof *pty);
	if (tty == NULL || pty == NULL ||
	    (e = win32_bridge_open(out, in, WIN32_BRIDGE_OVERLAPPED)) == NULL) {
		if (tty == NULL || pty == NULL) {
			CloseHandle(in);
			CloseHandle(out);
		}
		ClosePseudoConsole(hpc);
		free(tty);
		free(pty);
		return (NULL);
	}
	InitializeCriticalSection(&pty->lock);
	pty->hpc = hpc;
	pty->references = 2;

	tty->kind = WIN32_TTY_PTY;
	tty->pty = pty;
	tty->ws = *ws;
	win32_tty_default(&tty->tio);
	snprintf(tty->name, sizeof tty->name, "/dev/pty%ld",
	    InterlockedIncrement(&next) - 1);
	if (name != NULL)
		strlcpy(name, tty->name, len);

	e->type = WIN32_FD_TTY;
	e->tty = tty;
	*ptyp = pty;
	return (e);
}

/*
 * The client's console.
 *
 * Nothing is done to the console until the server asks: a client that only
 * runs a command passes its terminal too, and must not take the keys typed
 * for whatever runs next. The input mode follows the mode the server sets
 * (raw or not). The output mode changes when the server first writes and
 * stays until the end, because the server puts the mode back before it has
 * finished writing.
 */
static struct {
	int			 open;
	SOCKET			 inner;
	HANDLE			 in;
	HANDLE			 out;
	HANDLE			 reading;	/* set while input is raw */
	HANDLE			 idle;		/* nothing left to write */

	/* Our own until the terminal is passed, then the connection's. */
	struct win32_tty_shared	 own;
	struct win32_tty_shared	*volatile shared;
	HANDLE			 map;

	CRITICAL_SECTION	 lock;
	int			 raw;
	DWORD			 saved_in;
	int			 vt;
	DWORD			 saved_out;
	int			 closed;	/* put back: leave it so */
} win32_console;

/* Our own view of the terminal part of a connection's shared memory. */
static struct win32_tty_shared *
win32_tty_view(HANDLE map, HANDLE *copy)
{
	struct win32_tty_shared	*shared;

	if (!DuplicateHandle(GetCurrentProcess(), map, GetCurrentProcess(),
	    copy, 0, FALSE, DUPLICATE_SAME_ACCESS))
		return (NULL);
	shared = MapViewOfFile(*copy, FILE_MAP_ALL_ACCESS, 0, 0,
	    sizeof *shared);
	if (shared == NULL)
		CloseHandle(*copy);
	return (shared);
}

static void
win32_console_size(void)
{
	CONSOLE_SCREEN_BUFFER_INFO	info;
	struct winsize			ws;

	if (!GetConsoleScreenBufferInfo(win32_console.out, &info))
		return;
	memset(&ws, 0, sizeof ws);
	ws.ws_col = info.srWindow.Right - info.srWindow.Left + 1;
	ws.ws_row = info.srWindow.Bottom - info.srWindow.Top + 1;
	win32_console.shared->ws = ws;
}

/*
 * Put the console's output into terminal mode, once the server has written
 * something, and keep it so until the end. While the server has the
 * terminal's own newline handling off (raw mode) a line feed only moves
 * down; otherwise it also returns to the left, as ONLCR does on Unix, so
 * that what the client itself prints after detaching looks right.
 */
static void
win32_console_output(void)
{
	DWORD	mode;
	int	onlcr;

	onlcr = (win32_console.shared->tio.c_oflag & (OPOST|ONLCR)) ==
	    (OPOST|ONLCR);
	mode = ENABLE_PROCESSED_OUTPUT|ENABLE_WRAP_AT_EOL_OUTPUT|
	    ENABLE_VIRTUAL_TERMINAL_PROCESSING;
	if (!onlcr)
		mode |= DISABLE_NEWLINE_AUTO_RETURN;

	EnterCriticalSection(&win32_console.lock);
	if (!win32_console.closed) {
		if (!win32_console.vt) {
			GetConsoleMode(win32_console.out,
			    &win32_console.saved_out);
			win32_console.vt = 1;
		}
		SetConsoleMode(win32_console.out, mode);
	}
	LeaveCriticalSection(&win32_console.lock);
}

/*
 * Put the console's input into the mode the server has asked for. The
 * thread that reads keys only reads while the terminal is raw; to stop it,
 * something must arrive for it to read, so it is sent an event that means
 * nothing.
 */
static void
win32_console_apply(void)
{
	INPUT_RECORD	record;
	DWORD		n;
	int		raw, stop = 0;

	raw = (win32_console.shared->tio.c_lflag & ICANON) == 0;

	/*
	 * All of it at once: the main thread puts the console back as it
	 * was when the process ends, and nothing here may come after that.
	 */
	EnterCriticalSection(&win32_console.lock);
	if (win32_console.closed) {
		LeaveCriticalSection(&win32_console.lock);
		return;
	}
	if (raw && !win32_console.raw) {
		GetConsoleMode(win32_console.in, &win32_console.saved_in);
		/* Keys, the mouse and pastes as a terminal would send them. */
		SetConsoleMode(win32_console.in,
		    ENABLE_VIRTUAL_TERMINAL_INPUT|ENABLE_WINDOW_INPUT);
		win32_console.raw = 1;
		win32_console_size();
		SetEvent(win32_console.reading);
	} else if (!raw && win32_console.raw) {
		SetConsoleMode(win32_console.in, win32_console.saved_in);
		win32_console.raw = 0;
		ResetEvent(win32_console.reading);
		stop = 1;
	}
	if (win32_console.vt)
		win32_console_output();
	LeaveCriticalSection(&win32_console.lock);

	win32_log("console: input is %s", raw ? "raw" : "not raw");
	if (stop) {
		memset(&record, 0, sizeof record);
		record.EventType = FOCUS_EVENT;
		record.Event.FocusEvent.bSetFocus = TRUE;
		WriteConsoleInputW(win32_console.in, &record, 1, &n);
	}
}

/*
 * Leave the console as it was found, for good: when the process ends or
 * the server has closed the terminal.
 */
void
win32_tty_restore(void)
{
	win32_tty_suspend();
	if (win32_console.open) {
		EnterCriticalSection(&win32_console.lock);
		win32_console.closed = 1;
		LeaveCriticalSection(&win32_console.lock);
	}
}

/* Leave the console as it was found, for another program to use. */
void
win32_tty_suspend(void)
{
	if (!win32_console.open)
		return;
	EnterCriticalSection(&win32_console.lock);
	if (win32_console.raw) {
		SetConsoleMode(win32_console.in, win32_console.saved_in);
		win32_console.raw = 0;
		ResetEvent(win32_console.reading);
	}
	if (win32_console.vt) {
		SetConsoleMode(win32_console.out, win32_console.saved_out);
		win32_console.vt = 0;
	}
	LeaveCriticalSection(&win32_console.lock);
}

/* Add a UTF-16 unit from the console to a buffer as UTF-8. */
static size_t
win32_console_char(char *buf, WCHAR ch, WCHAR *high)
{
	WCHAR	units[2];
	int	n = 1;

	if (ch >= 0xd800 && ch <= 0xdbff) {
		/* The first half of a pair: wait for the second. */
		*high = ch;
		return (0);
	}
	units[0] = ch;
	if (ch >= 0xdc00 && ch <= 0xdfff) {
		if (*high == 0)
			return (0);
		units[0] = *high;
		units[1] = ch;
		n = 2;
	}
	*high = 0;
	n = WideCharToMultiByte(CP_UTF8, 0, units, n, buf, 4, NULL, NULL);
	return (n > 0 ? n : 0);
}

/*
 * A key that has no character is reported with the character NUL, and so
 * is the one that has that character: Ctrl with Space, or with 2 (where @
 * is on many keyboards), or with a key that does not exist and has the
 * code of @, which is what Windows Terminal makes of Ctrl with Space. A
 * NUL that the console could not make a key of, such as one after Escape,
 * comes as no key at all. AltGr is reported as the left Ctrl with the right
 * Alt and is not Ctrl: with it these keys are other characters, or dead
 * keys, on some keyboards.
 */
static int
win32_console_nul(const KEY_EVENT_RECORD *key)
{
	DWORD	state = key->dwControlKeyState;

	if (!key->bKeyDown)
		return (0);
	if (key->wVirtualKeyCode == 0 && key->wVirtualScanCode == 0)
		return (1);
	if ((state & (LEFT_CTRL_PRESSED|RIGHT_CTRL_PRESSED)) == 0)
		return (0);
	if ((state & (LEFT_CTRL_PRESSED|RIGHT_CTRL_PRESSED|
	    RIGHT_ALT_PRESSED)) == (LEFT_CTRL_PRESSED|RIGHT_ALT_PRESSED))
		return (0);
	return (key->wVirtualKeyCode == VK_SPACE ||
	    key->wVirtualKeyCode == '2' || key->wVirtualKeyCode == '@');
}

/* Which key it was that had no character: never what was typed. */
static void
win32_console_log_key(const KEY_EVENT_RECORD *key)
{
	if (key->bKeyDown)
		win32_log("console: no character for key %#x, scan %#x, "
		    "state %#lx", key->wVirtualKeyCode,
		    key->wVirtualScanCode, key->dwControlKeyState);
}

static DWORD WINAPI
win32_console_reader(__unused void *arg)
{
	INPUT_RECORD	 records[128], *r;
	char		 buf[nitems(records) * 4];
	WCHAR		 high = 0, ch;
	size_t		 len;
	DWORD		 n, i;
	WORD		 repeat;

	for (;;) {
		if (WaitForSingleObject(win32_console.reading, INFINITE) !=
		    WAIT_OBJECT_0)
			break;
		if (!ReadConsoleInputW(win32_console.in, records,
		    nitems(records), &n)) {
			win32_log("console: read failed, error %lu",
			    GetLastError());
			break;
		}

		len = 0;
		for (i = 0; i < n; i++) {
			r = &records[i];
			if (r->EventType == WINDOW_BUFFER_SIZE_EVENT) {
				win32_console_size();
				win32_signal_raise(SIGWINCH);
				continue;
			}
			if (r->EventType != KEY_EVENT)
				continue;
			/*
			 * A character comes with a key going down, or with
			 * Alt coming up after its code was typed on the
			 * number pad.
			 */
			ch = r->Event.KeyEvent.uChar.UnicodeChar;
			if (ch == 0 && !win32_console_nul(&r->Event.KeyEvent)) {
				win32_console_log_key(&r->Event.KeyEvent);
				continue;
			}
			if (!r->Event.KeyEvent.bKeyDown &&
			    r->Event.KeyEvent.wVirtualKeyCode != VK_MENU)
				continue;
			repeat = r->Event.KeyEvent.wRepeatCount;
			if (repeat == 0)
				repeat = 1;
			while (repeat-- != 0) {
				if (len + 4 > sizeof buf) {
					if (win32_fd_send_all(
					    win32_console.inner, buf, len) != 0)
						return (0);
					len = 0;
				}
				len += win32_console_char(buf + len, ch, &high);
			}
		}
		/* How much, never what: it may be a password. */
		win32_log("console: %lu input records, %u bytes", n,
		    (u_int)len);
		if (len != 0 &&
		    win32_fd_send_all(win32_console.inner, buf, len) != 0) {
			win32_log("console: send failed, error %d",
			    WSAGetLastError());
			break;
		}
	}
	return (0);
}

/*
 * Write what the server sends to the console, and follow the mode it sets.
 * The server sets the mode and then writes, so a change is nearly always
 * seen with the output that follows it; to be sure, look every so often.
 */
static DWORD WINAPI
win32_console_writer(__unused void *arg)
{
	struct win32_utf8	utf8;
	struct timeval		tv;
	fd_set			rfds;
	char			buf[16384];
	u_long			left;
	LONG			sequence, seen = 0;
	int			n;

	memset(&utf8, 0, sizeof utf8);
	for (;;) {
		FD_ZERO(&rfds);
		FD_SET(win32_console.inner, &rfds);
		tv.tv_sec = 0;
		tv.tv_usec = 250000;
		if ((n = select(0, &rfds, NULL, NULL, &tv)) == SOCKET_ERROR)
			break;
		sequence = win32_load(&win32_console.shared->sequence);
		if (sequence != seen) {
			seen = sequence;
			win32_console_apply();
		}
		if (n == 0)
			continue;

		/*
		 * Say we are busy before taking anything, so that there is
		 * never a moment when the socket is empty, we are not idle
		 * and yet something is still to be written.
		 */
		ResetEvent(win32_console.idle);
		n = recv(win32_console.inner, buf, sizeof buf, 0);
		if (n <= 0)
			break;

		if (!win32_console.vt)
			win32_console_output();
		win32_console_write(win32_console.out, &utf8, buf, n);
		if (ioctlsocket(win32_console.inner, FIONREAD, &left) != 0 ||
		    left == 0)
			SetEvent(win32_console.idle);
	}
	/* The server has closed the terminal and so have we. */
	SetEvent(win32_console.idle);
	win32_tty_restore();
	return (0);
}

/*
 * Wait until what the server has written to our console is on it. On Unix
 * the server writes to the terminal itself and it is there before the next
 * message to the client is; here it comes through a thread of ours.
 */
void
win32_tty_sync(void)
{
	static int	stuck;
	u_long		left;
	u_int		i;

	if (!win32_console.open)
		return;
	/*
	 * If it did not get there last time (the console has stopped taking
	 * output: a selection being made in it, say), look but do not wait
	 * all over again for each message.
	 */
	for (i = 0; i < (stuck ? 1 : 1000); i++) {
		if (ioctlsocket(win32_console.inner, FIONREAD, &left) != 0)
			return;
		if (left == 0 && WaitForSingleObject(win32_console.idle,
		    0) == WAIT_OBJECT_0) {
			stuck = 0;
			return;
		}
		Sleep(1);
	}
	stuck = 1;
}

/*
 * The descriptor for our console, to pass to the server. There is only
 * one: NULL if it has been made already, or if there is no console.
 */
struct win32_fd *
win32_tty_open_console(void)
{
	struct win32_fd		*e;
	struct win32_tty	*tty;
	SOCKET			 sv[2];
	HANDLE			 thread;

	if (win32_console.open)
		return (NULL);

	sv[0] = sv[1] = INVALID_SOCKET;
	win32_console.in = CreateFileA("CONIN$", GENERIC_READ|GENERIC_WRITE,
	    FILE_SHARE_READ|FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	win32_console.out = CreateFileA("CONOUT$", GENERIC_READ|GENERIC_WRITE,
	    FILE_SHARE_READ|FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	if (win32_console.in == INVALID_HANDLE_VALUE ||
	    win32_console.out == INVALID_HANDLE_VALUE)
		goto fail;

	win32_console.shared = &win32_console.own;
	win32_tty_default(&win32_console.own.tio);
	win32_console_size();

	win32_console.idle = CreateEventA(NULL, TRUE, TRUE, NULL);
	win32_console.reading = CreateEventA(NULL, TRUE, FALSE, NULL);
	if (win32_console.idle == NULL || win32_console.reading == NULL ||
	    win32_fd_pair(sv) != 0)
		goto fail;
	if ((tty = calloc(1, sizeof *tty)) == NULL ||
	    (e = win32_fd_add(sv[0], WIN32_FD_TTY)) == NULL) {
		free(tty);
		goto fail;
	}
	tty->kind = WIN32_TTY_CONSOLE;
	e->tty = tty;

	InitializeCriticalSection(&win32_console.lock);
	win32_console.inner = sv[1];
	win32_console.open = 1;
	atexit(win32_tty_restore);

	if ((thread = CreateThread(NULL, 0, win32_console_reader, NULL, 0,
	    NULL)) != NULL)
		CloseHandle(thread);
	if ((thread = CreateThread(NULL, 0, win32_console_writer, NULL, 0,
	    NULL)) != NULL)
		CloseHandle(thread);
	return (e);

fail:
	if (sv[0] != INVALID_SOCKET) {
		closesocket(sv[0]);
		closesocket(sv[1]);
	}
	if (win32_console.idle != NULL)
		CloseHandle(win32_console.idle);
	if (win32_console.reading != NULL)
		CloseHandle(win32_console.reading);
	if (win32_console.in != INVALID_HANDLE_VALUE)
		CloseHandle(win32_console.in);
	if (win32_console.out != INVALID_HANDLE_VALUE)
		CloseHandle(win32_console.out);
	win32_console.idle = win32_console.reading = NULL;
	return (NULL);
}

/*
 * Our console is being passed to the server on a connection: from here on
 * its mode and size are in that connection's shared memory.
 */
int
win32_tty_share(struct win32_fd *e, HANDLE map)
{
	struct win32_tty_shared	*shared;
	HANDLE			 copy;

	if (e->tty == NULL || e->tty->kind != WIN32_TTY_CONSOLE)
		return (-1);
	if (win32_console.shared != &win32_console.own)
		return (0);
	if ((shared = win32_tty_view(map, &copy)) == NULL)
		return (-1);
	shared->tio = win32_console.own.tio;
	shared->ws = win32_console.own.ws;
	shared->sequence = 0;
	win32_console.map = copy;
	win32_console.shared = shared;
	return (0);
}

/* In the server: a descriptor passed by a client is its terminal. */
int
win32_tty_attach(struct win32_fd *e, HANDLE map)
{
	struct win32_tty	*tty;

	if ((tty = calloc(1, sizeof *tty)) == NULL)
		return (-1);
	if ((tty->shared = win32_tty_view(map, &tty->map)) == NULL) {
		free(tty);
		return (-1);
	}
	tty->kind = WIN32_TTY_REMOTE;
	e->type = WIN32_FD_TTY;
	e->tty = tty;
	return (0);
}

/* Where a terminal's mode and size are, if they are shared. */
static struct win32_tty_shared *
win32_tty_shared(struct win32_tty *tty)
{
	if (tty->kind == WIN32_TTY_CONSOLE)
		return (win32_console.shared);
	return (tty->shared);
}

/* The descriptor is being closed. */
void
win32_tty_close(struct win32_fd *e)
{
	struct win32_tty	*tty = e->tty;
	HANDLE			 thread;

	if (tty == NULL)
		return;
	e->tty = NULL;

	switch (tty->kind) {
	case WIN32_TTY_PTY:
		thread = CreateThread(NULL, 0, win32_pty_close, tty->pty, 0,
		    NULL);
		if (thread != NULL)
			CloseHandle(thread);
		break;
	case WIN32_TTY_REMOTE:
		UnmapViewOfFile(tty->shared);
		CloseHandle(tty->map);
		break;
	case WIN32_TTY_CONSOLE:
		/*
		 * The console itself carries on for as long as the server
		 * has the socket, and is put back when that is closed.
		 */
		break;
	}
	free(tty);
}

int
win32_tty_ioctl(struct win32_fd *e, unsigned long request, void *arg)
{
	struct win32_tty	*tty = e->tty;
	struct winsize		*ws = arg;
	struct win32_pty	*pty;
	COORD			 size;

	if (tty == NULL) {
		errno = ENOTTY;
		return (-1);
	}
	switch (request) {
	case TIOCGWINSZ:
		if (tty->kind == WIN32_TTY_PTY)
			*ws = tty->ws;
		else
			*ws = win32_tty_shared(tty)->ws;
		return (0);
	case TIOCSWINSZ:
		if (tty->kind != WIN32_TTY_PTY)
			break;
		pty = tty->pty;
		size.X = ws->ws_col;
		size.Y = ws->ws_row;
		EnterCriticalSection(&pty->lock);
		if (pty->hpc != NULL && !pty->hungup && size.X > 0 &&
		    size.Y > 0)
			ResizePseudoConsole(pty->hpc, size);
		LeaveCriticalSection(&pty->lock);
		tty->ws = *ws;
		return (0);
	}
	errno = EINVAL;
	return (-1);
}

/*
 * termios. For a descriptor it is as above. For 0, 1 and 2 in a client it
 * is the console itself: only raw or not, which is all that the one caller
 * (control mode from a terminal) wants.
 */
static struct termios	win32_tty_local;
static int		win32_tty_local_set;
static DWORD		win32_tty_local_saved;
static int		win32_tty_local_raw;

static HANDLE
win32_tty_standard(int fd)
{
	HANDLE		h;
	intptr_t	handle;
	DWORD		mode;

	if (fd < 0 || fd > 2)
		return (NULL);
	handle = _get_osfhandle(fd);
	h = (HANDLE)handle;
	if (h == INVALID_HANDLE_VALUE || h == NULL || !GetConsoleMode(h, &mode))
		return (NULL);
	return (h);
}

int
tcgetattr(int fd, struct termios *tio)
{
	struct win32_fd	*e = win32_fd_find(fd);

	if (e != NULL && e->tty != NULL) {
		if (e->tty->kind == WIN32_TTY_PTY)
			*tio = e->tty->tio;
		else
			*tio = win32_tty_shared(e->tty)->tio;
		return (0);
	}
	if (e == NULL && win32_tty_standard(fd) != NULL) {
		if (!win32_tty_local_set) {
			win32_tty_default(&win32_tty_local);
			win32_tty_local_set = 1;
		}
		*tio = win32_tty_local;
		return (0);
	}
	errno = ENOTTY;
	return (-1);
}

int
tcsetattr(int fd, __unused int action, const struct termios *tio)
{
	struct win32_fd	*e = win32_fd_find(fd);
	HANDLE		 in;
	int		 raw;

	if (e != NULL && e->tty != NULL) {
		if (e->tty->kind == WIN32_TTY_PTY) {
			e->tty->tio = *tio;
			return (0);
		}
		/* The client sees the count change and follows the mode. */
		win32_tty_shared(e->tty)->tio = *tio;
		InterlockedIncrement(&win32_tty_shared(e->tty)->sequence);
		return (0);
	}
	if (e == NULL && win32_tty_standard(fd) != NULL) {
		win32_tty_local = *tio;
		win32_tty_local_set = 1;
		raw = (tio->c_lflag & ICANON) == 0;
		in = win32_tty_standard(STDIN_FILENO);
		if (in != NULL && raw && !win32_tty_local_raw) {
			GetConsoleMode(in, &win32_tty_local_saved);
			SetConsoleMode(in, ENABLE_VIRTUAL_TERMINAL_INPUT);
			win32_tty_local_raw = 1;
		} else if (in != NULL && !raw && win32_tty_local_raw) {
			SetConsoleMode(in, win32_tty_local_saved);
			win32_tty_local_raw = 0;
		}
		return (0);
	}
	errno = ENOTTY;
	return (-1);
}

int
tcflush(__unused int fd, __unused int queue)
{
	return (0);
}

speed_t
cfgetispeed(const struct termios *tio)
{
	return (tio->c_ispeed);
}

speed_t
cfgetospeed(const struct termios *tio)
{
	return (tio->c_ospeed);
}

int
cfsetispeed(struct termios *tio, speed_t speed)
{
	tio->c_ispeed = speed;
	return (0);
}

int
cfsetospeed(struct termios *tio, speed_t speed)
{
	tio->c_ospeed = speed;
	return (0);
}

int
win32_isatty(int fd)
{
	struct win32_fd	*e = win32_fd_find(fd);

	if (e != NULL && e->type == WIN32_FD_TTY)
		return (1);
	if (e == NULL && win32_tty_standard(fd) != NULL)
		return (1);
	errno = ENOTTY;
	return (0);
}

/*
 * A name for a terminal. A console has none of its own, and what tmux wants
 * of the name is that each client's differs.
 */
char *
win32_ttyname(int fd)
{
	static char	 name[64];
	struct win32_fd	*e = win32_fd_find(fd);

	if (e != NULL && e->tty != NULL && e->tty->kind == WIN32_TTY_PTY) {
		strlcpy(name, e->tty->name, sizeof name);
		return (name);
	}
	if (e == NULL && win32_tty_standard(fd) != NULL) {
		snprintf(name, sizeof name, "/dev/con%lu",
		    GetCurrentProcessId());
		return (name);
	}
	errno = ENOTTY;
	return (NULL);
}
