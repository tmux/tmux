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
 * Test of compat/win32-fd.c on Windows: sockets and passing descriptors
 * from one process to another, raw and through imsg as tmux does it.
 *
 *	fd-test				the tests
 *	fd-test raw path		the other end of the raw passing test
 *	fd-test imsg path count		the other end of the imsg test
 *	fd-test stdin			copy standard input to standard output
 *					through descriptors that are closed
 *					here once passed (not yet used)
 */

#include <sys/ioctl.h>
#include <sys/uio.h>

#include "win-test.h"

extern int	win32_pass_leave_sockets;

static char	dir[PATH_MAX];
static int	leave;

static void
address(struct sockaddr_un *sa, const char *name)
{
	memset(sa, 0, sizeof *sa);
	sa->sun_family = AF_UNIX;
	snprintf(sa->sun_path, sizeof sa->sun_path, "%s/%s", dir, name);
}

static void
set_nonblocking(int fd, int on)
{
	int	flags = fcntl(fd, F_GETFL);

	if (on)
		flags |= O_NONBLOCK;
	else
		flags &= ~O_NONBLOCK;
	fcntl(fd, F_SETFL, flags);
}

/* Send some bytes, with a descriptor if fd is not -1. */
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

/* Receive up to len bytes; *fd is the descriptor that came, or -1. */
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
 * The raw passing test. The stream is "AAAAAAAAAAF1234BBBGHCCCC" with a
 * descriptor on F, on G and on H. Each descriptor is one end of a pair; the
 * receiver writes a word to each and the sender checks the words.
 */
#define RAW_STREAM	"AAAAAAAAAAF1234BBBGHCCCC"

static int
raw_child(const char *path)
{
	struct sockaddr_un	sa;
	char			buf[64];
	int			s, p[3][2], back, i;
	static const char	*words[] = { "one", "two", "three" };

	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	strlcpy(sa.sun_path, path, sizeof sa.sun_path);
	if ((s = socket(AF_UNIX, SOCK_STREAM, 0)) == -1 ||
	    connect(s, (struct sockaddr *)&sa, sizeof sa) != 0)
		return (20);
	for (i = 0; i < 3; i++) {
		if (socketpair(AF_UNIX, SOCK_STREAM, PF_UNSPEC, p[i]) != 0)
			return (21);
	}

	if (write(s, "AAAAAAAAAA", 10) != 10)
		return (22);
	if (send_with(s, "F1234", 5, p[0][1]) != 5)
		return (23);
	close(p[0][1]);
	if (write(s, "BBB", 3) != 3)
		return (24);
	if (send_with(s, "G", 1, p[1][1]) != 1 ||
	    send_with(s, "H", 1, p[2][1]) != 1)
		return (25);
	close(p[1][1]);
	close(p[2][1]);
	if (write(s, "CCCC", 4) != 4)
		return (26);

	for (i = 0; i < 3; i++) {
		memset(buf, 0, sizeof buf);
		if (test_read_all(p[i][0], buf, strlen(words[i]), 10000) !=
		    (ssize_t)strlen(words[i]) || strcmp(buf, words[i]) != 0)
			return (30 + i);
		/* The receiver closes it next: that must be seen here. */
		if (test_read_all(p[i][0], buf, 1, 10000) != 0)
			return (35 + i);
	}

	/* Now the other way: a descriptor comes with the byte 'R'. */
	if (receive_with(s, buf, sizeof buf, &back) != 1 || buf[0] != 'R' ||
	    back == -1)
		return (40);
	if (write(back, "back", 4) != 4)
		return (41);
	close(back);
	close(s);
	return (0);
}

static void
test_raw(size_t piece)
{
	struct sockaddr_un	sa;
	HANDLE			process;
	char			stream[64], buf[64];
	size_t			have = 0;
	ssize_t			n;
	int			l, s, fd, fds[3], at[3], nfds = 0, i, p[2];
	uid_t			uid = (uid_t)-1;
	gid_t			gid;
	static const char	*words[] = { "one", "two", "three" };

	address(&sa, "raw");
	unlink(sa.sun_path);
	l = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(l != -1 && bind(l, (struct sockaddr *)&sa, sizeof sa) == 0 &&
	    listen(l, 8) == 0, "listen (pieces of %u)", (u_int)piece);
	process = test_start(NULL, NULL, "raw%s \"%s\"", leave ? "-leave" : "",
	    sa.sun_path);
	win32_pass_leave_sockets = leave;
	s = accept(l, NULL, NULL);
	CHECK(s != -1, "accept");
	CHECK(getpeereid(s, &uid, &gid) == 0 && uid == getuid(),
	    "the peer is us (%u)", uid);

	memset(stream, 0, sizeof stream);
	while (have < strlen(RAW_STREAM)) {
		n = receive_with(s, stream + have, piece, &fd);
		if (n <= 0) {
			CHECK(0, "recvmsg gave %ld at %u: %s", (long)n,
			    (u_int)have, strerror(errno));
			break;
		}
		if (fd != -1 && nfds < 3) {
			fds[nfds] = fd;
			at[nfds++] = have;
		}
		have += n;
	}
	CHECK(strcmp(stream, RAW_STREAM) == 0, "the stream is whole: %s",
	    stream);
	CHECK(nfds == 3 && at[0] == 10 && at[1] == 18 && at[2] == 19,
	    "three descriptors, each with its byte (%d: %d %d %d)", nfds,
	    nfds > 0 ? at[0] : -1, nfds > 1 ? at[1] : -1,
	    nfds > 2 ? at[2] : -1);
	for (i = 0; i < nfds; i++) {
		CHECK(write(fds[i], words[i], strlen(words[i])) ==
		    (ssize_t)strlen(words[i]), "write to descriptor %d", i);
		close(fds[i]);
	}

	CHECK(socketpair(AF_UNIX, SOCK_STREAM, PF_UNSPEC, p) == 0 &&
	    send_with(s, "R", 1, p[1]) == 1, "pass one back");
	close(p[1]);
	memset(buf, 0, sizeof buf);
	CHECK(test_read_all(p[0], buf, 4, 10000) == 4 &&
	    strcmp(buf, "back") == 0, "and it works");
	close(p[0]);

	i = test_wait(process, 20000);
	CHECK(i == 0, "the other end is content (%d)", i);
	CHECK(read(s, buf, 1) == 0, "end of file when it has gone");
	close(s);
	close(l);
	unlink(sa.sun_path);
}

/*
 * The imsg test. Messages of type 1 carry a descriptor and a number;
 * messages of type 2 carry only text. The receiver writes the number to the
 * descriptor.
 */
static int
flush(struct imsgbuf *ibuf)
{
	uint32_t	before;
	int		tries = 0;

	/* imsg leaves what cannot be sent yet in the queue. */
	while ((before = imsgbuf_queuelen(ibuf)) > 0) {
		if (imsgbuf_write(ibuf) == -1)
			return (-1);
		if (imsgbuf_queuelen(ibuf) == before) {
			if (++tries > 5000)
				return (-1);
			Sleep(2);
		}
	}
	return (0);
}

static int
imsg_child(const char *path, int count)
{
	struct sockaddr_un	sa;
	struct imsgbuf		ibuf;
	char			buf[64];
	int			s, (*p)[2], i, n;

	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	strlcpy(sa.sun_path, path, sizeof sa.sun_path);
	if ((s = socket(AF_UNIX, SOCK_STREAM, 0)) == -1 ||
	    connect(s, (struct sockaddr *)&sa, sizeof sa) != 0)
		return (20);
	if (imsgbuf_init(&ibuf, s) != 0)
		return (21);
	imsgbuf_allow_fdpass(&ibuf);

	if ((p = calloc(count, sizeof *p)) == NULL)
		return (22);
	for (i = 0; i < count; i++) {
		if (socketpair(AF_UNIX, SOCK_STREAM, PF_UNSPEC, p[i]) != 0)
			return (23);
		snprintf(buf, sizeof buf, "text before %d", i);
		if (imsg_compose(&ibuf, 2, 0, 0, -1, buf, strlen(buf) + 1) != 1)
			return (24);
		if (imsg_compose(&ibuf, 1, 0, 0, p[i][1], &i, sizeof i) != 1)
			return (25);
		/* Sometimes send as they come, sometimes many at once. */
		if (i % 3 == 0 && flush(&ibuf) != 0)
			return (26);
	}
	if (imsg_compose(&ibuf, 3, 0, 0, -1, NULL, 0) != 1 || flush(&ibuf) != 0)
		return (27);

	for (i = 0; i < count; i++) {
		n = -1;
		if (test_read_all(p[i][0], (char *)&n, sizeof n, 10000) !=
		    sizeof n || n != i)
			return (100 + i);
		close(p[i][0]);
	}
	imsgbuf_clear(&ibuf);
	close(s);
	return (0);
}

static void
test_imsg(int count)
{
	struct sockaddr_un	sa;
	struct imsgbuf		ibuf;
	struct imsg		imsg;
	HANDLE			process;
	char			want[64];
	int			l, s, fd, n, got = 0, texts = 0, bad = 0;
	int			done = 0;

	address(&sa, "imsg");
	unlink(sa.sun_path);
	l = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(l != -1 && bind(l, (struct sockaddr *)&sa, sizeof sa) == 0 &&
	    listen(l, 8) == 0, "listen (imsg, %d descriptors)", count);
	process = test_start(NULL, NULL, "imsg%s \"%s\" %d",
	    leave ? "-leave" : "", sa.sun_path, count);
	win32_pass_leave_sockets = leave;
	s = accept(l, NULL, NULL);
	CHECK(s != -1 && imsgbuf_init(&ibuf, s) == 0, "accept");
	imsgbuf_allow_fdpass(&ibuf);

	while (!done && imsgbuf_read(&ibuf) == 1) {
		while (imsgbuf_get(&ibuf, &imsg) == 1) {
			fd = imsg_get_fd(&imsg);
			switch (imsg_get_type(&imsg)) {
			case 1:
				n = -1;
				if (fd == -1 ||
				    imsg_get_data(&imsg, &n, sizeof n) != 0 ||
				    n != got)
					bad++;
				else if (write(fd, &n, sizeof n) != sizeof n)
					bad++;
				if (fd != -1)
					close(fd);
				got++;
				break;
			case 2:
				snprintf(want, sizeof want, "text before %d",
				    texts);
				if (fd != -1 || imsg_get_len(&imsg) !=
				    strlen(want) + 1 || memcmp(imsg.data, want,
				    strlen(want) + 1) != 0)
					bad++;
				texts++;
				break;
			case 3:
				done = 1;
				break;
			default:
				bad++;
				break;
			}
			imsg_free(&imsg);
		}
	}
	CHECK(done && got == count && texts == count && bad == 0,
	    "every message has its own descriptor (%d, %d, %d bad)", got,
	    texts, bad);
	CHECK(test_wait(process, 30000) == 0, "the other end is content");
	imsgbuf_clear(&ibuf);
	close(s);
	close(l);
	unlink(sa.sun_path);
}

static void
test_sockets(void)
{
	struct sockaddr_un	sa;
	struct pollfd		pfd;
	struct iovec		iov[3];
	struct stat		sb;
	char			buf[256], big[8192];
	int			p[2], l, l2, c, s, copy, n, i;
	ssize_t			total, r;

	CHECK(socketpair(AF_UNIX, SOCK_STREAM, PF_UNSPEC, p) == 0,
	    "socketpair");
	CHECK(fstat(p[0], &sb) == 0 && S_ISSOCK(sb.st_mode), "fstat");
	CHECK(write(p[0], "ping", 4) == 4 && read(p[1], buf, sizeof buf) == 4 &&
	    memcmp(buf, "ping", 4) == 0, "write one way");
	CHECK(write(p[1], "pong", 4) == 4 && read(p[0], buf, sizeof buf) == 4 &&
	    memcmp(buf, "pong", 4) == 0, "and the other");

	CHECK((fcntl(p[0], F_GETFL) & O_NONBLOCK) == 0, "it starts blocking");
	set_nonblocking(p[0], 1);
	CHECK((fcntl(p[0], F_GETFL) & O_NONBLOCK) != 0, "F_SETFL O_NONBLOCK");
	CHECK(read(p[0], buf, sizeof buf) == -1 && errno == EAGAIN,
	    "nothing to read gives EAGAIN (%s)", strerror(errno));

	pfd.fd = p[0];
	pfd.events = POLLIN;
	CHECK(poll(&pfd, 1, 0) == 0, "poll with nothing there");
	n = -1;
	CHECK(ioctl(p[0], FIONREAD, &n) == 0 && n == 0, "FIONREAD is 0");
	iov[0].iov_base = (void *)"ab";
	iov[0].iov_len = 2;
	iov[1].iov_base = (void *)"cde";
	iov[1].iov_len = 3;
	iov[2].iov_base = (void *)"f";
	iov[2].iov_len = 1;
	CHECK(writev(p[1], iov, 3) == 6, "writev");
	CHECK(poll(&pfd, 1, 5000) == 1 && (pfd.revents & POLLIN),
	    "poll sees it");
	CHECK(ioctl(p[0], FIONREAD, &n) == 0 && n == 6, "FIONREAD is %d", n);
	iov[0].iov_base = buf;
	iov[0].iov_len = sizeof buf;
	CHECK(readv(p[0], iov, 1) == 6 && memcmp(buf, "abcdef", 6) == 0,
	    "readv");

	/* Fill it until it will take no more, then empty it. */
	memset(big, 'x', sizeof big);
	set_nonblocking(p[1], 1);
	for (total = 0; total < 64 * 1024 * 1024; total += r) {
		if ((r = write(p[1], big, sizeof big)) == -1)
			break;
	}
	CHECK(r == -1 && errno == EAGAIN, "a full socket gives EAGAIN "
	    "after %ld bytes (%s)", (long)total, strerror(errno));
	pfd.fd = p[1];
	pfd.events = POLLOUT;
	CHECK(poll(&pfd, 1, 0) == 0, "and poll says it is not writable");
	for (r = 0; total > 0; total -= r) {
		pfd.fd = p[0];
		pfd.events = POLLIN;
		if (poll(&pfd, 1, 5000) != 1 ||
		    (r = read(p[0], big, sizeof big)) <= 0)
			break;
	}
	CHECK(total == 0, "all of it comes out (%ld left)", (long)total);
	set_nonblocking(p[0], 0);
	set_nonblocking(p[1], 0);

	copy = dup(p[1]);
	CHECK(copy != -1 && copy != p[1], "dup");
	close(p[1]);
	CHECK(write(copy, "dup", 3) == 3 && read(p[0], buf, sizeof buf) == 3,
	    "the copy outlives the original");
	CHECK(shutdown(copy, SHUT_WR) == 0 && read(p[0], buf, sizeof buf) == 0,
	    "shutdown is the end of the file");
	close(copy);
	r = write(p[0], "x", 1);
	NOTE("write to a closed pair: %ld (%s)", (long)r,
	    r == -1 ? strerror(errno) : "no error");
	close(p[0]);
	CHECK(read(p[0], buf, 1) == -1 && errno == EBADF,
	    "read of a closed descriptor (%s)", strerror(errno));
	CHECK(close(p[0]) == -1, "close of a closed descriptor");

	/* Listening sockets. */
	address(&sa, "s1");
	c = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(c != -1 && connect(c, (struct sockaddr *)&sa, sizeof sa) == -1 &&
	    (errno == ECONNREFUSED || errno == ENOENT),
	    "connect to nothing (%s)", strerror(errno));
	close(c);

	/* A path in a directory that is not there: the error Unix gives. */
	address(&sa, "missing/s1");
	c = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(c != -1 && connect(c, (struct sockaddr *)&sa, sizeof sa) == -1 &&
	    errno == ENOENT, "connect in a missing directory (%s)",
	    strerror(errno));
	close(c);
	c = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(c != -1 && bind(c, (struct sockaddr *)&sa, sizeof sa) == -1 &&
	    errno == ENOENT, "bind in a missing directory (%s)",
	    strerror(errno));
	close(c);
	address(&sa, "s1");

	l = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(l != -1 && bind(l, (struct sockaddr *)&sa, sizeof sa) == 0,
	    "bind");
	l2 = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(l2 != -1 && bind(l2, (struct sockaddr *)&sa, sizeof sa) == -1 &&
	    errno == EADDRINUSE, "bind again (%s)", strerror(errno));
	close(l2);
	CHECK(listen(l, 128) == 0, "listen");

	set_nonblocking(l, 1);
	CHECK(accept(l, NULL, NULL) == -1 && errno == EAGAIN,
	    "accept with nobody there (%s)", strerror(errno));
	c = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(c != -1 && connect(c, (struct sockaddr *)&sa, sizeof sa) == 0,
	    "connect");
	pfd.fd = l;
	pfd.events = POLLIN;
	CHECK(poll(&pfd, 1, 5000) == 1, "poll sees the connection");
	s = accept(l, NULL, NULL);
	CHECK(s != -1, "accept");
	/* tmux sets each new client non-blocking itself; say what it gets. */
	NOTE("an accepted socket says it is %s",
	    (fcntl(s, F_GETFL) & O_NONBLOCK) ? "non-blocking" : "blocking");
	i = 0;
	CHECK(receive_with(s, buf, sizeof buf, &i) == -1 && errno == EAGAIN,
	    "and nothing to read gives EAGAIN (%s)", strerror(errno));
	set_nonblocking(s, 0);

	/* What a client writes first is not seen as data by the server. */
	CHECK(write(c, "hello", 5) == 5 &&
	    receive_with(s, buf, sizeof buf, &i) == 5 &&
	    memcmp(buf, "hello", 5) == 0, "data after connecting");
	CHECK(write(s, "reply", 5) == 5 && read(c, buf, sizeof buf) == 5 &&
	    memcmp(buf, "reply", 5) == 0, "and back");

	/* The stale socket of a server that has gone. */
	close(s);
	close(c);
	close(l);
	CHECK(stat(sa.sun_path, &sb) == 0, "the socket file stays");
	c = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(c != -1 && connect(c, (struct sockaddr *)&sa, sizeof sa) == -1 &&
	    errno == ECONNREFUSED, "connect to a stale socket (%s)",
	    strerror(errno));
	close(c);
	CHECK(unlink(sa.sun_path) == 0, "unlink it");

	CHECK(socket(AF_INET, SOCK_DGRAM, 0) == -1, "no datagram sockets");
}

/*
 * A stranger at the other end. Whoever connects says at the start of the
 * stream where the memory the two ends share is: "P" and the number of a
 * handle it has put among ours, perhaps with a second to who it is. One
 * that only says so, and names handles of ours that are nothing to do with
 * it, must not be believed, and what it named must not be closed.
 */
static void
test_forged(void)
{
	struct sockaddr_un	sa;
	HANDLE			event, section, token = NULL;
	SOCKET			raw, raws[2];
	WSABUF			wb;
	DWORD			flags, sent;
	char			path[PATH_MAX], preamble[80], c, *cp;
	int			l, s, i, ss[2];
	ssize_t			n;

	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof sa.sun_path, "%s/forged", dir);

	event = CreateEventA(NULL, TRUE, FALSE, NULL);
	section = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL,
	    PAGE_READWRITE, 0, 1024 * 1024, NULL);
	OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);

	for (i = 0; i < 2; i++) {
		l = socket(AF_UNIX, SOCK_STREAM, 0);
		if (l == -1 || bind(l, (struct sockaddr *)&sa,
		    sizeof sa) != 0 || listen(l, 4) != 0) {
			CHECK(0, "listen for a stranger: %s", strerror(errno));
			return;
		}

		/* Straight to Winsock: this end is not the layer's. */
		realpath(sa.sun_path, path);
		for (cp = path; *cp != '\0'; cp++) {
			if (*cp == '/')
				*cp = '\\';
		}
		memset(&sa, 0, sizeof sa);
		sa.sun_family = AF_UNIX;
		strlcpy(sa.sun_path, path, sizeof sa.sun_path);
		raw = WSASocketW(AF_UNIX, SOCK_STREAM, 0, NULL, 0, 0);
		if (raw == INVALID_SOCKET || WSAConnect(raw,
		    (struct sockaddr *)&sa, sizeof sa, NULL, NULL, NULL,
		    NULL) != 0) {
			CHECK(0, "connect as a stranger: %d",
			    WSAGetLastError());
			return;
		}
		/*
		 * First a handle that is no shared memory at all, then one
		 * that is, but not with the number that goes with it, and a
		 * token with it.
		 */
		snprintf(preamble, sizeof preamble, "tmuxpassP%08lx%08lx"
		    "%032d%07dx", (unsigned long)(uintptr_t)(i == 0 ? event :
		    section), (unsigned long)(uintptr_t)(i == 0 ? NULL :
		    token), 11, 0);
		wb.buf = preamble;
		wb.len = (ULONG)strlen(preamble);
		WSASend(raw, &wb, 1, &sent, 0, NULL, NULL);

		s = accept(l, NULL, NULL);
		errno = 0;
		CHECK(s != -1 && read(s, &c, 1) == -1 && errno == ECONNRESET,
		    "a stranger naming %s is not believed (%s)", i == 0 ?
		    "a handle that is not shared memory" :
		    "shared memory that is not its own", strerror(errno));
		close(s);
		closesocket(raw);
		close(l);
		unlink(sa.sun_path);
		snprintf(sa.sun_path, sizeof sa.sun_path, "%s/forged", dir);
	}
	CHECK(GetHandleInformation(event, &flags) &&
	    GetHandleInformation(section, &flags) &&
	    GetHandleInformation(token, &flags),
	    "and the handles it named are still open");

	/*
	 * Memory that does hold the number sent with it is believed, once:
	 * a second connection that names the first one's memory, of which
	 * its maker knows the number, is not, and the token named with it
	 * stays open. (The memory is filled with one byte, so that the
	 * number is there wherever it is looked for.)
	 */
	if ((cp = MapViewOfFile(section, FILE_MAP_ALL_ACCESS, 0, 0,
	    0)) != NULL) {
		memset(cp, 0x5a, 1024 * 1024);
		UnmapViewOfFile(cp);
	}
	l = socket(AF_UNIX, SOCK_STREAM, 0);
	if (l == -1 || bind(l, (struct sockaddr *)&sa, sizeof sa) != 0 ||
	    listen(l, 4) != 0) {
		CHECK(0, "listen again: %s", strerror(errno));
		return;
	}
	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	strlcpy(sa.sun_path, path, sizeof sa.sun_path);
	for (i = 0; i < 2; i++) {
		raws[i] = WSASocketW(AF_UNIX, SOCK_STREAM, 0, NULL, 0, 0);
		if (raws[i] == INVALID_SOCKET || WSAConnect(raws[i],
		    (struct sockaddr *)&sa, sizeof sa, NULL, NULL, NULL,
		    NULL) != 0) {
			CHECK(0, "connect again: %d", WSAGetLastError());
			return;
		}
		snprintf(preamble, sizeof preamble, "tmuxpassP%08lx%08lx"
		    "5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a%07dx",
		    (unsigned long)(uintptr_t)section,
		    (unsigned long)(uintptr_t)(i == 0 ? NULL : token), 0);
		wb.buf = preamble;
		wb.len = (ULONG)strlen(preamble);
		WSASend(raws[i], &wb, 1, &sent, 0, NULL, NULL);
		ss[i] = accept(l, NULL, NULL);
		errno = 0;
		n = ss[i] == -1 ? -2 : read(ss[i], &c, 1);
		if (i == 0) {
			CHECK(n == 1 && c == 'x', "memory that holds its "
			    "number is believed (%s)", strerror(errno));
		} else {
			CHECK(n == -1 && errno == ECONNRESET, "but not for a "
			    "second connection (%s)", strerror(errno));
		}
	}
	close(ss[1]);
	closesocket(raws[1]);
	CHECK(GetHandleInformation(token, &flags) &&
	    GetHandleInformation(section, &flags),
	    "and what the second named is still open");
	/* The first connection's memory was its to close. */
	close(ss[0]);
	closesocket(raws[0]);
	close(l);
	snprintf(sa.sun_path, sizeof sa.sun_path, "%s/forged", dir);
	unlink(sa.sun_path);
	CloseHandle(event);
	CloseHandle(token);
}

int
main(int argc, char **argv)
{
	char	 not_a_dir[PATH_MAX];
	FILE	*f;
	int	 p[2];

	test_self = argv[0];
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc > 1 && strstr(argv[1], "-leave") != NULL)
		win32_pass_leave_sockets = 1;
	if (argc == 3 && strncmp(argv[1], "raw", 3) == 0)
		return (raw_child(argv[2]));
	if (argc == 4 && strncmp(argv[1], "imsg", 4) == 0)
		return (imsg_child(argv[2], atoi(argv[3])));

	strlcpy(dir, test_dir("fd"), sizeof dir);
	CHECK(mkdir(dir, 0700) == 0, "mkdir %s", dir);

	test_sockets();
	test_forged();

	/* TMP naming a file, as Unix scripts do, must not stop anything. */
	snprintf(not_a_dir, sizeof not_a_dir, "%s/not-a-directory", dir);
	if ((f = fopen(not_a_dir, "wb")) != NULL)
		fclose(f);
	realpath(not_a_dir, not_a_dir);
	setenv("TMP", not_a_dir, 1);
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, PF_UNSPEC, p) == 0,
	    "socketpair with TMP set to a file: %s", strerror(errno));
	close(p[0]);
	close(p[1]);

	test_raw(1);
	test_raw(3);
	test_raw(64);
	test_imsg(2);
	test_imsg(40);

	/*
	 * Again the other way of passing: sockets not put into the other
	 * process but left for it to take, as when it has more privileges.
	 */
	leave = 1;
	test_raw(3);
	test_imsg(40);
	return (test_done());
}
