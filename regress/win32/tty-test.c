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
 * Test of compat/win32-tty.c on Windows: a client's console used by the
 * server, the way tmux does it.
 *
 *	tty-test		the server: starts the client in a pseudo
 *				console, which stands for the user's terminal
 *				(what is written to it is typed, what is read
 *				from it is what the user would see)
 *	tty-test client path	the client: passes its terminal to the server
 *
 * After the descriptors, everything the client sends is a letter and four
 * bytes: I (its own checks), W (the window changed size), G and H (the
 * console's input and output modes), S (it printed after a message).
 */

#include <sys/ioctl.h>

#include <termios.h>

#include "win-test.h"

static ssize_t
send_with(int s, const char *data, size_t len, int fd)
{
	struct msghdr	 msg;
	struct cmsghdr	*cmsg;
	struct iovec	 iov;
	union {
		struct cmsghdr	hdr;
		char		buf[CMSG_SPACE(sizeof(int))];
	} cmsgbuf;

	memset(&msg, 0, sizeof msg);
	memset(&cmsgbuf, 0, sizeof cmsgbuf);
	iov.iov_base = (void *)data;
	iov.iov_len = len;
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	if (fd != -1) {
		msg.msg_control = (caddr_t)&cmsgbuf.buf;
		msg.msg_controllen = sizeof cmsgbuf.buf;
		cmsg = CMSG_FIRSTHDR(&msg);
		cmsg->cmsg_len = CMSG_LEN(sizeof(int));
		cmsg->cmsg_level = SOL_SOCKET;
		cmsg->cmsg_type = SCM_RIGHTS;
		*(int *)CMSG_DATA(cmsg) = fd;
	}
	return (sendmsg(s, &msg, 0));
}

static ssize_t
receive_with(int s, char *data, size_t len, int *fd)
{
	struct msghdr	 msg;
	struct cmsghdr	*cmsg;
	struct iovec	 iov;
	ssize_t		 n;
	union {
		struct cmsghdr	hdr;
		char		buf[CMSG_SPACE(sizeof(int))];
	} cmsgbuf;

	*fd = -1;
	memset(&msg, 0, sizeof msg);
	iov.iov_base = data;
	iov.iov_len = len;
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	msg.msg_control = &cmsgbuf.buf;
	msg.msg_controllen = sizeof cmsgbuf.buf;
	if ((n = recvmsg(s, &msg, 0)) <= 0)
		return (n);
	for (cmsg = CMSG_FIRSTHDR(&msg); cmsg != NULL;
	    cmsg = CMSG_NXTHDR(&msg, cmsg)) {
		if (cmsg->cmsg_level == SOL_SOCKET &&
		    cmsg->cmsg_type == SCM_RIGHTS)
			*fd = *(int *)CMSG_DATA(cmsg);
	}
	return (n);
}

/*
 * The client.
 */
static int	client_socket;

static void
client_say(char type, uint32_t value)
{
	char	frame[5];

	frame[0] = type;
	memcpy(frame + 1, &value, 4);
	write(client_socket, frame, sizeof frame);
}

static void
client_winch(__unused evutil_socket_t signo, __unused short events,
    __unused void *arg)
{
	client_say('W', 0);
}

/*
 * Keys as only a keyboard gives them, put into the console's input: a, then
 * 2 and Space with AltGr (which is reported as the left Ctrl with the right
 * Alt, and with which these have no character on some keyboards), then
 * Space with Ctrl, then b.
 */
static void
client_keys(void)
{
	static const struct {
		WCHAR	ch;
		WORD	vk;
		DWORD	state;
	} keys[] = {
		{ L'a', 'A', 0 },
		{ 0, '2', LEFT_CTRL_PRESSED|RIGHT_ALT_PRESSED },
		{ 0, VK_SPACE, LEFT_CTRL_PRESSED|RIGHT_ALT_PRESSED },
		{ 0, VK_SPACE, LEFT_CTRL_PRESSED },
		{ L'b', 'B', 0 }
	};
	INPUT_RECORD	records[nitems(keys)];
	DWORD		n;
	u_int		i;

	memset(records, 0, sizeof records);
	for (i = 0; i < nitems(keys); i++) {
		records[i].EventType = KEY_EVENT;
		records[i].Event.KeyEvent.bKeyDown = TRUE;
		records[i].Event.KeyEvent.wRepeatCount = 1;
		records[i].Event.KeyEvent.wVirtualKeyCode = keys[i].vk;
		records[i].Event.KeyEvent.wVirtualScanCode =
		    (WORD)MapVirtualKeyW(keys[i].vk, MAPVK_VK_TO_VSC);
		records[i].Event.KeyEvent.uChar.UnicodeChar = keys[i].ch;
		records[i].Event.KeyEvent.dwControlKeyState = keys[i].state;
	}
	WriteConsoleInputW(GetStdHandle(STD_INPUT_HANDLE), records,
	    nitems(records), &n);
}

static void
client_read(__unused evutil_socket_t fd, __unused short events,
    __unused void *arg)
{
	static const char	after[] = "AFTER-SYNC";
	char			c;
	DWORD			mode = 0, n;
	int			passed;

	/* recvmsg, as imsg uses, is where the terminal is waited for. */
	if (receive_with(client_socket, &c, 1, &passed) != 1)
		exit(3);
	switch (c) {
	case 'G':
		GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode);
		client_say('G', mode);
		break;
	case 'H':
		GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode);
		client_say('H', mode);
		break;
	case 'M':
		WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), after,
		    sizeof after - 1, &n, NULL);
		client_say('S', 0);
		break;
	case 'K':
		client_keys();
		break;
	case 'Q':
		exit(0);
	}
}

static int
client(const char *path)
{
	struct sockaddr_un	 sa;
	struct event		 ev_winch, ev_socket;
	uint32_t		 checks = 0;
	char			*name;
	int			 fd;

	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	strlcpy(sa.sun_path, path, sizeof sa.sun_path);
	if ((client_socket = socket(AF_UNIX, SOCK_STREAM, 0)) == -1 ||
	    connect(client_socket, (struct sockaddr *)&sa, sizeof sa) != 0)
		return (20);

	/* What tmux's client does with its terminal at the start. */
	if (isatty(STDIN_FILENO))
		checks |= 1;
	if ((name = ttyname(STDIN_FILENO)) != NULL &&
	    strncmp(name, "/dev/", 5) == 0)
		checks |= 2;
	if ((fd = dup(STDIN_FILENO)) == -1)
		return (21);
	if (isatty(fd))
		checks |= 4;
	if (send_with(client_socket, "T", 1, fd) != 1)
		return (22);
	close(fd);
	if ((fd = dup(STDOUT_FILENO)) == -1 ||
	    send_with(client_socket, "O", 1, fd) != 1)
		return (23);
	close(fd);
	client_say('I', checks);

	event_init();
	signal_set(&ev_winch, SIGWINCH, client_winch, NULL);
	signal_add(&ev_winch, NULL);
	event_set(&ev_socket, client_socket, EV_READ|EV_PERSIST, client_read,
	    NULL);
	event_add(&ev_socket, NULL);
	event_dispatch();
	return (24);
}

/*
 * The server.
 */
static int	 master;		/* the user's terminal */
static int	 peer;			/* the socket to the client */
static char	 seen[1024 * 1024];	/* all the user has been shown */
static size_t	 nseen;
static int	 winches;

/* Take what has been shown until this appears, or for so long. */
static int
shown(const char *text, int ms)
{
	struct pollfd	pfd;
	DWORD		start = GetTickCount();
	ssize_t		n;

	for (;;) {
		seen[nseen] = '\0';
		if (text != NULL && strstr(seen, text) != NULL)
			return (1);
		if ((int)(GetTickCount() - start) >= ms)
			return (0);
		pfd.fd = master;
		pfd.events = POLLIN;
		if (poll(&pfd, 1, 50) <= 0)
			continue;
		n = read(master, seen + nseen, sizeof seen - nseen - 1);
		if (n <= 0)
			return (0);
		nseen += n;
	}
}

/* The next message of this type from the client; others are counted. */
static int
heard(char type, uint32_t *value, int ms)
{
	char	frame[5];

	for (;;) {
		if (test_read_all(peer, frame, sizeof frame, ms) !=
		    sizeof frame)
			return (0);
		if (frame[0] == 'W')
			winches++;
		if (frame[0] == type) {
			if (value != NULL)
				memcpy(value, frame + 1, 4);
			return (1);
		}
	}
}

/* Ask the client for a console mode until it is as wanted. */
static uint32_t
mode_until(char which, uint32_t mask, uint32_t want)
{
	uint32_t	mode = 0;
	int		tries;

	for (tries = 0; tries < 100; tries++) {
		if (write(peer, &which, 1) != 1 || !heard(which, &mode, 10000))
			break;
		if ((mode & mask) == want)
			break;
		Sleep(20);
	}
	return (mode);
}

int
main(int argc, char **argv)
{
	static const char	keys[] = "a\033[A\303\251\360\237\230\200\001"
				    "\033x";
	static const char	out[] = "\033[2J\033[HTTY-OUT-\303\251-"
				    "\360\237\230\200\r\n";
	struct sockaddr_un	sa;
	struct win32_spawn	sp;
	struct winsize		ws, now;
	struct termios		tio, raw;
	char			dir[PATH_MAX], tty[64], buf[256], c, *end;
	char		       *args[4], line[512], log[PATH_MAX];
	FILE		       *f;
	uint32_t		value, in0, out0, mode;
	int			l, tfd = -1, ofd = -1, status = -1, i;
	pid_t			pid;
	ssize_t			n;

	test_self = argv[0];
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc == 3 && strcmp(argv[1], "client") == 0)
		return (client(argv[2]));

	strlcpy(dir, test_dir("tty"), sizeof dir);
	CHECK(mkdir(dir, 0700) == 0, "mkdir %s", dir);
	/* The client's side of the layer says what it does in here. */
	snprintf(log, sizeof log, "%s/log", dir);
	realpath(dir, log);
	strlcat(log, "/log", sizeof log);
	setenv("TMUX_WIN32_LOG", log, 1);
	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof sa.sun_path, "%s/sock", dir);
	l = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(l != -1 && bind(l, (struct sockaddr *)&sa, sizeof sa) == 0 &&
	    listen(l, 8) == 0, "listen");

	memset(&ws, 0, sizeof ws);
	ws.ws_col = 80;
	ws.ws_row = 24;
	memset(&sp, 0, sizeof sp);
	args[0] = test_self;
	args[1] = (char *)"client";
	args[2] = sa.sun_path;
	args[3] = NULL;
	sp.argv = args;
	sp.ws = &ws;
	sp.in = sp.out = sp.err = -1;
	pid = win32_spawn(&sp, &master, tty, sizeof tty);
	CHECK(pid > 0, "start the client in a terminal");
	if (pid <= 0)
		return (test_done());

	peer = accept(l, NULL, NULL);
	CHECK(peer != -1, "the client connects");
	CHECK(receive_with(peer, &c, 1, &tfd) == 1 && c == 'T' && tfd != -1,
	    "it passes its terminal");
	CHECK(receive_with(peer, &c, 1, &ofd) == 1 && c == 'O' && ofd != -1,
	    "and its standard output");
	CHECK(heard('I', &value, 10000) && value == 7,
	    "its own checks pass (%u of 7)", value);

	CHECK(isatty(tfd), "the terminal is a terminal here");
	CHECK(!isatty(ofd), "standard output alone is not");
	CHECK(tcgetattr(tfd, &tio) == 0 && (tio.c_lflag & ICANON) &&
	    (tio.c_lflag & ECHO) && tio.c_cc[VERASE] == 0x7f,
	    "it starts in the ordinary mode");
	CHECK(ioctl(tfd, TIOCGWINSZ, &now) == 0 && now.ws_col == 80 &&
	    now.ws_row == 24, "its size is known (%ux%u)", now.ws_col,
	    now.ws_row);
	in0 = mode_until('G', 0, 0);
	out0 = mode_until('H', 0, 0);
	NOTE("console modes at the start: input %#x, output %#x", in0, out0);

	/* Until the server asks, the client leaves typed keys alone. */
	CHECK(write(master, "x", 1) == 1, "a key typed early");
	CHECK(test_read_all(tfd, buf, 1, 500) == 0,
	    "is not taken while the terminal is in the ordinary mode");

	raw = tio;
	cfmakeraw(&raw);
	CHECK(tcsetattr(tfd, TCSANOW, &raw) == 0, "tcsetattr to raw");
	mode = mode_until('G', ENABLE_VIRTUAL_TERMINAL_INPUT|ENABLE_LINE_INPUT,
	    ENABLE_VIRTUAL_TERMINAL_INPUT);
	CHECK((mode & (ENABLE_VIRTUAL_TERMINAL_INPUT|ENABLE_LINE_INPUT)) ==
	    ENABLE_VIRTUAL_TERMINAL_INPUT,
	    "the console's input follows (%#x)", mode);

	/* Keys: each as the bytes a terminal sends for it. */
	CHECK(write(master, keys, sizeof keys - 1) == sizeof keys - 1,
	    "type a letter, an arrow, two characters in UTF-8, C-a and M-x");
	memset(buf, 0, sizeof buf);
	n = test_read_all(tfd, buf, sizeof keys, 5000);
	CHECK(n == sizeof keys && buf[0] == 'x' &&
	    memcmp(buf + 1, keys, sizeof keys - 1) == 0,
	    "the server reads the same bytes, the early key first (%ld)",
	    (long)n);
	if (n != sizeof keys || memcmp(buf + 1, keys, sizeof keys - 1) != 0) {
		for (i = 0, end = line; i < n && i < 40; i++)
			end += sprintf(end, "%02x ", (u_char)buf[i]);
		NOTE("got: %s", line);
	}

	/* C-Space is the character NUL, and M-C-Space that after Escape. */
	CHECK(write(master, "y\0z\033\0w", 6) == 6,
	    "type C-Space and M-C-Space between letters");
	memset(buf, 'B', sizeof buf);
	n = test_read_all(tfd, buf, 6, 5000);
	CHECK(n == 6 && memcmp(buf, "y\0z\033\0w", 6) == 0,
	    "the server reads NUL for each (%ld)", (long)n);
	if (n != 6 || memcmp(buf, "y\0z\033\0w", 6) != 0) {
		for (i = 0, end = line; i < n && i < 40; i++)
			end += sprintf(end, "%02x ", (u_char)buf[i]);
		NOTE("got: %s", line);
	}

	/* AltGr is not Ctrl: only the Space typed with Ctrl is a NUL. */
	CHECK(write(peer, "K", 1) == 1,
	    "type 2 and Space with AltGr, then C-Space, between letters");
	memset(buf, 'B', sizeof buf);
	n = test_read_all(tfd, buf, 3, 5000);
	CHECK(n == 3 && memcmp(buf, "a\0b", 3) == 0,
	    "the server reads one NUL (%ld)", (long)n);
	if (n != 3 || memcmp(buf, "a\0b", 3) != 0) {
		for (i = 0, end = line; i < n && i < 40; i++)
			end += sprintf(end, "%02x ", (u_char)buf[i]);
		NOTE("got: %s", line);
	}

	/* Output: what the server writes is what the user sees. */
	CHECK(write(tfd, out, sizeof out - 1) == sizeof out - 1,
	    "write to the terminal");
	CHECK(shown("TTY-OUT-\303\251-\360\237\230\200", 10000),
	    "the user sees it, UTF-8 and all");
	mode = mode_until('H', DISABLE_NEWLINE_AUTO_RETURN,
	    DISABLE_NEWLINE_AUTO_RETURN);
	CHECK((mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0 &&
	    (mode & DISABLE_NEWLINE_AUTO_RETURN) != 0,
	    "the console's output is in terminal mode (%#x)", mode);
	CHECK(write(ofd, "STDOUT-\303\251\n", 10) == 10 &&
	    shown("STDOUT-\303\251", 10000),
	    "standard output passed alone reaches the user too");

	/* A character whose bytes come in separate writes. */
	CHECK(write(tfd, "SPLIT-\303", 7) == 7 && write(tfd, "\251", 1) == 1 &&
	    write(tfd, "-\360\237", 3) == 3 &&
	    write(tfd, "\230\200.", 3) == 3 &&
	    shown("SPLIT-\303\251-\360\237\230\200.", 10000),
	    "a character written in pieces is shown whole");

	/*
	 * Order: what is written to the terminal before a message is sent
	 * to the client is shown before what the client prints on getting
	 * the message.
	 */
	for (i = 0; i < 300; i++) {
		snprintf(line, sizeof line, "line %03d of a great deal of "
		    "output to keep the terminal busy for a while\r\n", i);
		write(tfd, line, strlen(line));
	}
	write(tfd, "END-OF-OUTPUT ", 14);
	CHECK(write(peer, "M", 1) == 1 && heard('S', NULL, 20000),
	    "the client prints when told");
	CHECK(shown("AFTER-SYNC", 10000) && strstr(seen, "END-OF-OUTPUT") !=
	    NULL && strstr(seen, "END-OF-OUTPUT") < strstr(seen, "AFTER-SYNC"),
	    "after everything written before it");
	if (strstr(seen, "END-OF-OUTPUT") == NULL)
		NOTE("END-OF-OUTPUT was not shown at all");
	else if (strstr(seen, "AFTER-SYNC") != NULL)
		NOTE("on one line: %d", strstr(strstr(seen, "END-OF-OUTPUT"),
		    "END-OF-OUTPUT AFTER-SYNC") != NULL);

	/* The user makes the window bigger. */
	ws.ws_col = 100;
	ws.ws_row = 30;
	CHECK(ioctl(master, TIOCSWINSZ, &ws) == 0, "resize the terminal");
	CHECK(heard('W', NULL, 10000), "the client gets SIGWINCH");
	CHECK(ioctl(tfd, TIOCGWINSZ, &now) == 0 && now.ws_col == 100 &&
	    now.ws_row == 30, "the server sees the new size (%ux%u)",
	    now.ws_col, now.ws_row);

	/* Back to the ordinary mode, then closed: all as it was found. */
	CHECK(tcsetattr(tfd, TCSANOW, &tio) == 0, "tcsetattr back");
	mode = mode_until('G', ~0U, in0);
	CHECK(mode == in0, "the console's input is as it was (%#x)", mode);
	mode = mode_until('H', DISABLE_NEWLINE_AUTO_RETURN, 0);
	CHECK((mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0 &&
	    (mode & DISABLE_NEWLINE_AUTO_RETURN) == 0,
	    "its output stays in terminal mode until the end, but a line "
	    "feed returns to the left again (%#x)", mode);
	CHECK(close(tfd) == 0 && close(ofd) == 0, "close the terminal");
	mode = mode_until('H', ~0U, out0);
	CHECK(mode == out0, "the console's output is as it was (%#x)", mode);

	CHECK(write(peer, "Q", 1) == 1, "tell the client to exit");
	for (i = 0; i < 2000; i++) {
		if (waitpid(pid, &status, WNOHANG) == pid)
			break;
		Sleep(10);
	}
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
	    "it exits with 0 (%#x)", status);
	shown(NULL, 500);
	NOTE("the user was shown %u bytes; %d window changes", (u_int)nseen,
	    winches);
	if (test_failed && (f = fopen(log, "rb")) != NULL) {
		while (fgets(line, sizeof line, f) != NULL) {
			line[strcspn(line, "\n")] = '\0';
			NOTE("log: %s", line);
		}
		fclose(f);
	}
	close(master);
	close(peer);
	close(l);
	return (test_done());
}
