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
#include <sys/un.h>

#include <bcrypt.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "compat.h"
#include "win32-internal.h"

/*
 * Descriptors for native Windows: the table of them, sockets, passing a
 * descriptor to another process and the threads ("bridges") that stand
 * between a socket and a handle that is not one.
 */

int			 win32_server_child;

static struct win32_fd	*win32_fds[64];

/* For passing descriptors, see below. */
#define WIN32_PASS_MAGIC	"tmuxpass"
#define WIN32_PASS_NONCE	16
#define WIN32_PASS_PREAMBLE	(sizeof WIN32_PASS_MAGIC - 1 + 56)
#define WIN32_PASS_SLOTS	8

static HANDLE		 win32_pass_peer(struct win32_fd *, int);
static void		 win32_pass_free(struct win32_pass *);
static void		 win32_pass_unkeep(struct win32_pass *, u_int);
static uid_t		 win32_fd_token_uid(HANDLE);
static void		 win32_pass_announce(struct win32_fd *, char *, size_t);
static void		 win32_fd_wanted(struct win32_fd *);
static void		 win32_bridge_sync(void);

/*
 * A log for this layer, whose threads cannot use tmux's own: lines are
 * added to the file named by TMUX_WIN32_LOG, if that is set.
 */
static CRITICAL_SECTION	 win32_log_lock;
static char		*win32_log_path;

void
win32_log(const char *fmt, ...)
{
	FILE	*f;
	va_list	 ap;

	if (win32_log_path == NULL)
		return;
	EnterCriticalSection(&win32_log_lock);
	if ((f = fopen(win32_log_path, "ab")) != NULL) {
		fprintf(f, "%lu %lu.%lu ", GetTickCount(),
		    GetCurrentProcessId(), GetCurrentThreadId());
		va_start(ap, fmt);
		vfprintf(f, fmt, ap);
		va_end(ap);
		fputc('\n', f);
		fclose(f);
	}
	LeaveCriticalSection(&win32_log_lock);
}

/*
 * The table. A descriptor is the value of its socket handle; Windows only
 * uses the low 32 bits of a handle, so it fits an int.
 */
struct win32_fd *
win32_fd_add(SOCKET s, enum win32_fd_type type)
{
	struct win32_fd	*e;
	u_int		 slot = (s >> 2) % nitems(win32_fds);

	if ((e = calloc(1, sizeof *e)) == NULL)
		return (NULL);
	e->s = s;
	e->type = type;
	e->next = win32_fds[slot];
	win32_fds[slot] = e;
	return (e);
}

struct win32_fd *
win32_fd_find(int fd)
{
	struct win32_fd	*e;

	if (fd < 0)
		return (NULL);
	e = win32_fds[((u_int)fd >> 2) % nitems(win32_fds)];
	for (; e != NULL; e = e->next) {
		if (e->s == (SOCKET)fd)
			return (e);
	}
	return (NULL);
}

static void
win32_fd_remove(struct win32_fd *e)
{
	struct win32_fd	**ep;

	ep = &win32_fds[(e->s >> 2) % nitems(win32_fds)];
	for (; *ep != NULL; ep = &(*ep)->next) {
		if (*ep == e) {
			*ep = e->next;
			break;
		}
	}
	free(e->path);
	free(e);
}

/* Set errno from the last Winsock error. */
void
win32_fd_set_error(void)
{
	static const struct {
		int	wsa;
		int	error;
	} map[] = {
		{ WSAEWOULDBLOCK, EAGAIN },
		{ WSAEINTR, EINTR },
		{ WSAEBADF, EBADF },
		{ WSAENOTSOCK, EBADF },
		{ WSAEACCES, EACCES },
		{ WSAEFAULT, EFAULT },
		{ WSAEINVAL, EINVAL },
		{ WSAEMFILE, EMFILE },
		{ WSAENOBUFS, ENOBUFS },
		{ WSAEMSGSIZE, EMSGSIZE },
		{ WSAEADDRINUSE, EADDRINUSE },
		{ WSAEADDRNOTAVAIL, EADDRNOTAVAIL },
		{ WSAENETDOWN, ENETDOWN },
		{ WSAECONNREFUSED, ECONNREFUSED },
		{ WSAECONNRESET, ECONNRESET },
		{ WSAECONNABORTED, ECONNRESET },
		{ WSAENOTCONN, ENOTCONN },
		{ WSAESHUTDOWN, EPIPE },
		{ WSAETIMEDOUT, ETIMEDOUT },
		{ WSAENAMETOOLONG, ENAMETOOLONG },
		{ WSAEAFNOSUPPORT, EAFNOSUPPORT },
		{ WSAEOPNOTSUPP, EOPNOTSUPP },
		{ WSAEINPROGRESS, EINPROGRESS },
		{ WSAEALREADY, EALREADY }
	};
	int	wsa = WSAGetLastError();
	u_int	i;

	if (wsa != WSAEWOULDBLOCK)
		win32_log("socket error %d", wsa);
	for (i = 0; i < nitems(map); i++) {
		if (map[i].wsa == wsa) {
			errno = map[i].error;
			return;
		}
	}
	errno = EIO;
}

static SOCKET
win32_fd_new_socket(int family)
{
	return (WSASocketW(family, SOCK_STREAM, 0, NULL, 0,
	    WSA_FLAG_OVERLAPPED|WSA_FLAG_NO_HANDLE_INHERIT));
}

void
win32_fd_random_name(char *buf, size_t len, const char *prefix)
{
	u_char	random[16];
	char	hex[2 * sizeof random + 1];
	u_int	i;

	/* These names are secrets: there is no going on without them. */
	if (BCryptGenRandom(NULL, random, sizeof random,
	    BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
		abort();
	for (i = 0; i < sizeof random; i++)
		snprintf(hex + 2 * i, 3, "%02x", random[i]);
	snprintf(buf, len, "%s%s", prefix, hex);
}

int
win32_fd_send_all(SOCKET s, const char *buf, size_t len)
{
	int	n;

	while (len != 0) {
		n = send(s, buf, len > INT_MAX ? INT_MAX : (int)len, 0);
		if (n == SOCKET_ERROR)
			return (-1);
		buf += n;
		len -= n;
	}
	return (0);
}

static DWORD
win32_fd_peer_pid(SOCKET s)
{
	DWORD	pid = 0, size;

	if (WSAIoctl(s, SIO_AF_UNIX_GETPEERPID, NULL, 0, &pid, sizeof pid,
	    &size, NULL, NULL) != 0)
		return (0);
	return (pid);
}

/*
 * A directory to make a socket in, for win32_fd_pair(): the temporary
 * directory first. Its variables can name something which is not a
 * directory (a script that keeps a file name in TMP, as is common on Unix),
 * so there are others to fall back on.
 */
static int
win32_fd_pair_directory(u_int which, char *buf, size_t len)
{
	const char	*value;
	DWORD		 n;

	switch (which) {
	case 0:
		n = GetTempPathA((DWORD)len, buf);
		return (n != 0 && n < len ? 0 : -1);
	case 1:
		value = getenv("TEMP");
		break;
	case 2:
		value = getenv("LOCALAPPDATA");
		break;
	case 3:
		value = getenv("USERPROFILE");
		break;
	default:
		return (1);
	}
	if (value == NULL || *value == '\0' ||
	    (size_t)snprintf(buf, len, "%s\\", value) >= len)
		return (-1);
	return (0);
}

/*
 * A connected pair of sockets. There is no socketpair() and no unnamed
 * AF_UNIX socket, so listen on a name nobody can guess in a directory of
 * the user's own and connect to it.
 */
int
win32_fd_pair(SOCKET sv[2])
{
	struct sockaddr_un	sa;
	char			dir[MAX_PATH], name[64];
	SOCKET			l = INVALID_SOCKET;
	u_int			which;
	int			found;

	sv[0] = sv[1] = INVALID_SOCKET;

	for (which = 0;; which++) {
		if ((found = win32_fd_pair_directory(which, dir,
		    sizeof dir)) == 1) {
			WSASetLastError(WSAEACCES);
			return (-1);
		}
		if (found != 0)
			continue;
		memset(&sa, 0, sizeof sa);
		sa.sun_family = AF_UNIX;
		win32_fd_random_name(name, sizeof name, "tmux-");
		if ((size_t)snprintf(sa.sun_path, sizeof sa.sun_path, "%s%s",
		    dir, name) >= sizeof sa.sun_path)
			continue;
		if ((l = win32_fd_new_socket(AF_UNIX)) == INVALID_SOCKET)
			return (-1);
		if (bind(l, (struct sockaddr *)&sa, sizeof sa) == 0)
			break;
		closesocket(l);
	}

	if (listen(l, 1) != 0)
		goto fail;
	if ((sv[0] = win32_fd_new_socket(AF_UNIX)) == INVALID_SOCKET)
		goto fail;
	if (connect(sv[0], (struct sockaddr *)&sa, sizeof sa) != 0)
		goto fail;
	if ((sv[1] = accept(l, NULL, NULL)) == INVALID_SOCKET)
		goto fail;
	/* Nobody else can have found the name, but be sure it was us. */
	if (win32_fd_peer_pid(sv[1]) != GetCurrentProcessId()) {
		WSASetLastError(WSAECONNABORTED);
		goto fail;
	}
	SetHandleInformation((HANDLE)sv[1], HANDLE_FLAG_INHERIT, 0);
	closesocket(l);
	DeleteFileA(sa.sun_path);
	return (0);

fail:
	if (sv[0] != INVALID_SOCKET)
		closesocket(sv[0]);
	if (sv[1] != INVALID_SOCKET)
		closesocket(sv[1]);
	sv[0] = sv[1] = INVALID_SOCKET;
	closesocket(l);
	DeleteFileA(sa.sun_path);
	return (-1);
}

/*
 * Sockets.
 */
int
win32_socket(int family, int type, int protocol)
{
	struct win32_fd	*e;
	SOCKET		 s;

	if (type != SOCK_STREAM || protocol != 0) {
		errno = EPROTONOSUPPORT;
		return (-1);
	}
	if ((s = win32_fd_new_socket(family)) == INVALID_SOCKET) {
		win32_fd_set_error();
		return (-1);
	}
	if ((e = win32_fd_add(s, WIN32_FD_SOCKET)) == NULL) {
		closesocket(s);
		errno = ENOMEM;
		return (-1);
	}
	e->family = family;
	return ((int)s);
}

int
win32_socketpair(int family, int type, int protocol, int fds[2])
{
	SOCKET	sv[2];

	if (family != AF_UNIX || type != SOCK_STREAM || protocol != 0) {
		errno = EPROTONOSUPPORT;
		return (-1);
	}
	if (win32_fd_pair(sv) != 0) {
		win32_fd_set_error();
		return (-1);
	}
	if (win32_fd_add(sv[0], WIN32_FD_SOCKET) == NULL ||
	    win32_fd_add(sv[1], WIN32_FD_SOCKET) == NULL) {
		closesocket(sv[0]);
		closesocket(sv[1]);
		errno = ENOMEM;
		return (-1);
	}
	fds[0] = (int)sv[0];
	fds[1] = (int)sv[1];
	return (0);
}

/* Copy an address, translating the path of an AF_UNIX one. */
static int
win32_fd_address(const struct sockaddr *sa, socklen_t len,
    struct sockaddr_un *sun)
{
	const struct sockaddr_un	*in = (const struct sockaddr_un *)sa;
	char				*path;

	if (sa->sa_family != AF_UNIX || (size_t)len < sizeof *in) {
		errno = EAFNOSUPPORT;
		return (-1);
	}
	memset(sun, 0, sizeof *sun);
	sun->sun_family = AF_UNIX;
	if ((path = win32_path_in(in->sun_path, win32_path_env)) == NULL) {
		errno = ENOMEM;
		return (-1);
	}
	if (strlcpy(sun->sun_path, path, sizeof sun->sun_path) >=
	    sizeof sun->sun_path) {
		free(path);
		errno = ENAMETOOLONG;
		return (-1);
	}
	free(path);
	return (0);
}

/*
 * Winsock reports a socket path in a directory that does not exist as the
 * network being down, or as an invalid argument. Give the error Unix does,
 * which tmux tells apart.
 */
static void
win32_fd_address_error(const struct sockaddr_un *sun)
{
	char	dir[sizeof sun->sun_path], *slash, *other;
	DWORD	attributes;

	win32_fd_set_error();
	strlcpy(dir, sun->sun_path, sizeof dir);
	slash = strrchr(dir, '/');
	if ((other = strrchr(dir, '\\')) != NULL &&
	    (slash == NULL || other > slash))
		slash = other;
	if (slash == NULL)
		return;
	/* The directory of C:/x is C:/, which is not what C: means. */
	if (slash == dir || (slash == dir + 2 && dir[1] == ':'))
		slash++;
	*slash = '\0';
	attributes = GetFileAttributesA(dir);
	if (attributes == INVALID_FILE_ATTRIBUTES) {
		if (GetLastError() == ERROR_FILE_NOT_FOUND ||
		    GetLastError() == ERROR_PATH_NOT_FOUND)
			errno = ENOENT;
	} else if (~attributes & FILE_ATTRIBUTE_DIRECTORY)
		errno = ENOTDIR;
}

int
win32_bind(int fd, const struct sockaddr *sa, socklen_t len)
{
	struct sockaddr_un	sun;

	if (win32_fd_address(sa, len, &sun) != 0)
		return (-1);
	if (bind((SOCKET)fd, (struct sockaddr *)&sun, sizeof sun) != 0) {
		win32_fd_address_error(&sun);
		return (-1);
	}
	return (0);
}

/*
 * When the process ends, stop taking connections before anything else is
 * done. The rest can take a moment (the programs in panes are given time to
 * go), and a client that connected meanwhile would be told that the server
 * had died, where one that is refused starts a new server.
 */
static void
win32_fd_unlisten(void)
{
	struct win32_fd	*e;
	u_int		 i;

	for (i = 0; i < nitems(win32_fds); i++) {
		for (e = win32_fds[i]; e != NULL; e = e->next) {
			if (e->listening) {
				closesocket(e->s);
				e->listening = 0;
				win32_log("exit: no longer listening");
			}
		}
	}
}

int
win32_listen(int fd, int backlog)
{
	static int	 registered;
	struct win32_fd	*e = win32_fd_find(fd);

	if (e == NULL) {
		errno = EBADF;
		return (-1);
	}
	if (listen(e->s, backlog) != 0) {
		win32_fd_set_error();
		return (-1);
	}
	e->listening = 1;
	/* Registered last, so that it is the first thing done at exit. */
	if (!registered) {
		atexit(win32_fd_unlisten);
		registered = 1;
	}
	return (0);
}

int
win32_accept(int fd, struct sockaddr *sa, socklen_t *len)
{
	struct win32_fd	*l = win32_fd_find(fd), *e;
	SOCKET		 s;

	if (l == NULL) {
		errno = EBADF;
		return (-1);
	}
	if ((s = accept(l->s, NULL, NULL)) == INVALID_SOCKET) {
		win32_fd_set_error();
		return (-1);
	}
	SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
	if ((e = win32_fd_add(s, WIN32_FD_SOCKET)) == NULL) {
		closesocket(s);
		errno = ENOMEM;
		return (-1);
	}
	/* An accepted socket starts as its listener is, blocking or not. */
	e->flags = l->flags;
	e->family = AF_UNIX;
	e->peer_pid = win32_fd_peer_pid(s);
	if (win32_pass_open(e, NULL, 1) != 0) {
		win32_close((int)s);
		errno = ENOMEM;
		return (-1);
	}
	win32_pass_peer(e, 0);
	if (sa != NULL && len != NULL) {
		memset(sa, 0, *len);
		sa->sa_family = AF_UNIX;
	}
	return ((int)s);
}

int
win32_connect(int fd, const struct sockaddr *sa, socklen_t len)
{
	struct win32_fd		*e = win32_fd_find(fd);
	struct sockaddr_un	 sun;
	char			 preamble[WIN32_PASS_PREAMBLE + 1];
	u_long			 blocking = 0, nonblocking = 1;
	int			 failed;

	if (e == NULL) {
		errno = EBADF;
		return (-1);
	}
	if (win32_fd_address(sa, len, &sun) != 0)
		return (-1);

	/*
	 * In the process started to be the server there is nothing to
	 * connect to yet: it is on its way to creating the socket.
	 */
	if (win32_server_child) {
		errno = ECONNREFUSED;
		return (-1);
	}

	if (connect(e->s, (struct sockaddr *)&sun, sizeof sun) != 0) {
		win32_fd_address_error(&sun);
		return (-1);
	}
	e->family = AF_UNIX;
	e->peer_pid = win32_fd_peer_pid(e->s);

	/* Tell the other end where descriptors passed to it will be. */
	if (win32_pass_create(e) != 0) {
		errno = ENOMEM;
		return (-1);
	}
	win32_pass_announce(e, preamble, sizeof preamble);
	if (e->flags & O_NONBLOCK)
		ioctlsocket(e->s, FIONBIO, &blocking);
	failed = win32_fd_send_all(e->s, preamble, strlen(preamble)) != 0;
	if (failed)
		win32_fd_set_error();
	if (e->flags & O_NONBLOCK)
		ioctlsocket(e->s, FIONBIO, &nonblocking);
	return (failed ? -1 : 0);
}

int
win32_shutdown(int fd, int how)
{
	if (shutdown((SOCKET)fd, how) != 0) {
		win32_fd_set_error();
		return (-1);
	}
	return (0);
}

/*
 * Passing descriptors. imsg sends a descriptor with sendmsg() and expects it
 * from the recvmsg() that returns the first byte sent with it. Windows can
 * hand a socket to another process (WSADuplicateSocket) but has nothing to
 * tie that to a place in the stream, so each connection has a small piece of
 * shared memory with one ring for each direction. The sender puts (how many
 * bytes it has sent so far, the duplicated socket) in its ring before it
 * sends; the receiver looks at what has arrived before taking it, never
 * reads across the next entry and returns the socket with the byte it
 * belongs to.
 *
 * The side which connects makes the shared memory and, first of all and
 * before anything from imsg, tells the other side where it is. The shared
 * memory has no name, so nobody else can find it: a handle to it is put
 * into the other process, or, where that process may not be opened (it has
 * more privileges), the other process takes the handle out of this one.
 */

struct win32_pass_entry {
	uint64_t		offset;
	int			type;		/* enum win32_fd_type */
	int			lazy;		/* see win32_fd_wanted() */
	int			take;		/* use handle, not info */
	volatile LONG		taken;		/* and it has been */
	uint64_t		handle;
	WSAPROTOCOL_INFOW	info;
};

struct win32_pass_ring {
	volatile LONG		head;	/* entries added, by the sender */
	volatile LONG		tail;	/* entries taken, by the receiver */
#define WIN32_PASS_ENTRY(ring, n) \
	(&(ring)->entries[(ULONG)(n) % WIN32_PASS_SLOTS])
	struct win32_pass_entry	entries[WIN32_PASS_SLOTS];
};

struct win32_pass_shared {
	/*
	 * The mode and size of the client's terminal, once it has passed
	 * that to the server. This is first because win32-tty.c maps only
	 * this much.
	 */
	struct win32_tty_shared	tty;

	struct win32_pass_ring	rings[2];	/* [0] from who connected */

	/*
	 * Made up by who connected and sent at the start of the stream as
	 * well: how the other end knows this memory for that connection's.
	 */
	unsigned char		nonce[WIN32_PASS_NONCE];

	/*
	 * For a new server: it says which process it is, and is then left
	 * its socket to the client and the lock.
	 */
	volatile LONG		server_pid;
	volatile LONG		server_ready;
	WSAPROTOCOL_INFOW	server_socket;
	uint64_t		server_lock;
};

struct win32_pass {
	HANDLE				 map;
	struct win32_pass_shared	*shared;
	int				 side;

	uint64_t			 sent;
	uint64_t			 received;
	int				 marked;	/* entry added */

	size_t				 preamble;	/* bytes to come */
	char				 buf[WIN32_PASS_PREAMBLE + 1];

	/* Who the other end is, if it had to tell us: see getpeereid(). */
	HANDLE				 peer_token;

	/* Sockets left here for the other end to take. */
	HANDLE				 kept[WIN32_PASS_SLOTS];

	/*
	 * The process at the other end, opened once and kept: a process ID
	 * is given to another process when its own has gone, a handle is
	 * not. With what it may be used for.
	 */
	HANDLE				 peer_process;
	int				 peer_opened;
	int				 peer_dup;
};

/* For the tests: never put a socket into the other process, leave it. */
int	win32_pass_leave_sockets;

/*
 * Map the shared memory behind a handle, which is then ours to close, or
 * with no handle make it. Mapping fails if it is smaller than it should be.
 * A handle that cannot be used is left alone: whether it is ours to close
 * is for the caller to say.
 */
static int
win32_pass_map(struct win32_pass *p, HANDLE map)
{
	struct win32_pass_shared	*shared;
	int				 made = 0;

	if (map == NULL) {
		map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL,
		    PAGE_READWRITE, 0, sizeof *p->shared, NULL);
		if (map == NULL)
			return (-1);
		made = 1;
	}
	shared = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof *shared);
	if (shared != NULL && made && BCryptGenRandom(NULL, shared->nonce,
	    sizeof shared->nonce, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
		UnmapViewOfFile(shared);
		shared = NULL;
	}
	if (shared == NULL) {
		if (made)
			CloseHandle(map);
		return (-1);
	}
	p->shared = shared;
	p->map = map;
	return (0);
}

/*
 * The process at the other end of a connection, or NULL if it may not be
 * opened; with dup, only if handles may be moved in and out of it.
 */
static HANDLE
win32_pass_peer(struct win32_fd *e, int dup)
{
	struct win32_pass	*p = e->pass;

	if (!p->peer_opened && e->peer_pid != 0) {
		p->peer_opened = 1;
		p->peer_process = OpenProcess(PROCESS_DUP_HANDLE|
		    PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e->peer_pid);
		if (p->peer_process != NULL)
			p->peer_dup = 1;
		else {
			p->peer_process = OpenProcess(
			    PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
			    e->peer_pid);
		}
	}
	if (dup && !p->peer_dup)
		return (NULL);
	return (p->peer_process);
}

/* Make the shared memory for a connection we are making. */
int
win32_pass_create(struct win32_fd *e)
{
	struct win32_pass	*p;

	if ((p = calloc(1, sizeof *p)) == NULL)
		return (-1);
	if (win32_pass_map(p, NULL) != 0) {
		free(p);
		return (-1);
	}
	p->side = 0;
	e->pass = p;
	return (0);
}

/* The handle of a connection's shared memory, for a process we start. */
HANDLE
win32_pass_handle(struct win32_fd *e)
{
	return (e->pass->map);
}

/*
 * Write what tells the process at the other end where the shared memory
 * is: P and a handle already put into that process, or L and our own
 * handle for it to come and take.
 *
 * If we can put handles into that process it may be because we have more
 * privileges than it has (an administrator's ssh login and a server started
 * from the desktop, say), and then it is not allowed to look at us to see
 * which user we are. So with P goes a second handle, to our own identity
 * (our token, for reading only). That lets it see no more of us than which
 * user and groups we are, and takes nothing from us that we could not
 * already take from it.
 *
 * Both are followed by the number kept in the shared memory. The other end
 * believes a P only if the memory behind the handle holds that number,
 * which nobody can arrange but a process that really did put it there.
 */
static void
win32_pass_announce(struct win32_fd *e, char *buf, size_t len)
{
	struct win32_pass	*p = e->pass;
	HANDLE			 process, token, remote, remote_token = NULL;
	unsigned long		 value = (unsigned long)(uintptr_t)p->map;
	char			 kind = 'L', nonce[WIN32_PASS_NONCE * 2 + 1];
	u_int			 i;

	for (i = 0; i < WIN32_PASS_NONCE; i++) {
		snprintf(nonce + i * 2, sizeof nonce - i * 2, "%02x",
		    p->shared->nonce[i]);
	}

	process = win32_pass_peer(e, 1);
	if (process != NULL) {
		if (DuplicateHandle(GetCurrentProcess(), p->map, process,
		    &remote, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
			kind = 'P';
			value = (unsigned long)(uintptr_t)remote;
			if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY,
			    &token)) {
				if (!DuplicateHandle(GetCurrentProcess(), token,
				    process, &remote_token, TOKEN_QUERY, FALSE,
				    0))
					remote_token = NULL;
				CloseHandle(token);
			}
		}
	}
	/* Only the low 32 bits of a handle mean anything. */
	snprintf(buf, len, "%s%c%08lx%08lx%s%07d", WIN32_PASS_MAGIC, kind,
	    value, (unsigned long)(uintptr_t)remote_token, nonce, 0);
}

/*
 * Use the shared memory behind a handle for a connection, or with no handle
 * wait to be told where it is at the start of the stream.
 */
int
win32_pass_open(struct win32_fd *e, HANDLE map, int side)
{
	struct win32_pass	*p;

	if ((p = calloc(1, sizeof *p)) == NULL)
		return (-1);
	p->side = side;
	if (map == NULL)
		p->preamble = WIN32_PASS_PREAMBLE;
	else if (win32_pass_map(p, map) != 0) {
		CloseHandle(map);
		free(p);
		return (-1);
	}
	e->pass = p;
	return (0);
}

/*
 * Starting the server, see win32_spawn_server(). The process which is to be
 * the server is not started by the client itself, so the client does not
 * know which it is: it writes its process ID here and waits. The client
 * then leaves it the other socket of a pair, and the lock if there is one,
 * and tells it to go on.
 */
int
win32_pass_leave(struct win32_fd *e, SOCKET s, HANDLE lock, DWORD *pid)
{
	struct win32_pass_shared	*shared = e->pass->shared;
	HANDLE				 process, copy;
	u_int				 tries;

	for (tries = 0; (*pid = win32_load(&shared->server_pid)) == 0;
	    tries++) {
		if (tries == 2000)
			return (-1);
		Sleep(5);
	}

	if (WSADuplicateSocketW(s, *pid, &shared->server_socket) != 0)
		return (-1);
	shared->server_lock = 0;
	if (lock != NULL) {
		process = OpenProcess(PROCESS_DUP_HANDLE, FALSE, *pid);
		if (process == NULL)
			return (-1);
		if (DuplicateHandle(GetCurrentProcess(), lock, process, &copy,
		    0, FALSE, DUPLICATE_SAME_ACCESS))
			shared->server_lock = (uintptr_t)copy;
		CloseHandle(process);
	}
	InterlockedExchange(&shared->server_ready, 1);
	return (0);
}

/* In that process: say who we are and take them. */
struct win32_fd *
win32_pass_take(HANDLE map, DWORD peer_pid)
{
	struct win32_pass	*p;
	struct win32_fd		*e;
	SOCKET			 s;
	HANDLE			 lock;
	u_int			 tries;

	if ((p = calloc(1, sizeof *p)) == NULL)
		return (NULL);
	if (win32_pass_map(p, map) != 0) {
		CloseHandle(map);
		free(p);
		return (NULL);
	}
	p->side = 1;

	InterlockedExchange(&p->shared->server_pid, GetCurrentProcessId());
	for (tries = 0; !win32_load(&p->shared->server_ready); tries++) {
		if (tries == 2000)
			goto fail;
		Sleep(5);
	}
	s = WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO,
	    FROM_PROTOCOL_INFO, &p->shared->server_socket, 0,
	    WSA_FLAG_OVERLAPPED|WSA_FLAG_NO_HANDLE_INHERIT);
	if (s == INVALID_SOCKET)
		goto fail;
	if ((e = win32_fd_add(s, WIN32_FD_SOCKET)) == NULL) {
		closesocket(s);
		goto fail;
	}
	e->family = AF_UNIX;
	e->peer_pid = peer_pid;
	e->pass = p;

	lock = (HANDLE)(uintptr_t)p->shared->server_lock;
	if (lock != NULL)
		win32_file_lock_inherit(lock);
	return (e);

fail:
	win32_pass_free(p);
	return (NULL);
}

/*
 * A socket left for the other end in a slot of our ring: taking it closed
 * it here. If it was not taken, because the other end went away first or
 * could not, it is still ours to close.
 */
static void
win32_pass_unkeep(struct win32_pass *p, u_int slot)
{
	if (p->kept[slot] == NULL)
		return;
	if (p->shared == NULL ||
	    !win32_load(&p->shared->rings[p->side].entries[slot].taken))
		CloseHandle(p->kept[slot]);
	p->kept[slot] = NULL;
}

static void
win32_pass_free(struct win32_pass *p)
{
	u_int	i;

	/* Sockets left for the other end which it never came for. */
	for (i = 0; i < WIN32_PASS_SLOTS; i++)
		win32_pass_unkeep(p, i);
	if (p->shared != NULL)
		UnmapViewOfFile(p->shared);
	if (p->map != NULL)
		CloseHandle(p->map);
	if (p->peer_token != NULL)
		CloseHandle(p->peer_token);
	if (p->peer_process != NULL)
		CloseHandle(p->peer_process);
	free(p);
}

/* Is a handle already in use by a connection, as its memory or its peer? */
static int
win32_pass_known(HANDLE h)
{
	struct win32_fd	*e;
	u_int		 i;

	for (i = 0; i < nitems(win32_fds); i++) {
		for (e = win32_fds[i]; e != NULL; e = e->next) {
			if (e->pass != NULL && (e->pass->map == h ||
			    e->pass->peer_token == h))
				return (1);
		}
	}
	return (0);
}

/* Read the preamble. Returns 1 when it is all here, 0 for end of file. */
static int
win32_pass_preamble(struct win32_fd *e)
{
	struct win32_pass		*p = e->pass;
	struct win32_pass_shared	*shared;
	size_t				 magic = sizeof WIN32_PASS_MAGIC - 1;
	HANDLE				 process, map = NULL;
	unsigned long			 value, token;
	unsigned char			 nonce[WIN32_PASS_NONCE];
	char				 hex[9], *end;
	u_int				 i;
	int				 n;

	while (p->preamble != 0) {
		n = recv(e->s, p->buf + WIN32_PASS_PREAMBLE - p->preamble,
		    (int)p->preamble, 0);
		if (n == 0)
			return (0);
		if (n == SOCKET_ERROR) {
			win32_fd_set_error();
			return (-1);
		}
		p->preamble -= n;
	}
	if (p->shared != NULL)
		return (1);

	if (memcmp(p->buf, WIN32_PASS_MAGIC, magic) != 0)
		goto fail;
	hex[8] = '\0';
	memcpy(hex, p->buf + magic + 1, 8);
	value = strtoul(hex, NULL, 16);
	memcpy(hex, p->buf + magic + 9, 8);
	token = strtoul(hex, NULL, 16);
	hex[2] = '\0';
	for (i = 0; i < WIN32_PASS_NONCE; i++) {
		memcpy(hex, p->buf + magic + 17 + i * 2, 2);
		nonce[i] = (unsigned char)strtoul(hex, &end, 16);
		if (end != hex + 2)
			goto fail;
	}
	switch (p->buf[magic]) {
	case 'P':
		/*
		 * It says it has put the memory among our handles, perhaps
		 * with who it is. So far these are only numbers that a
		 * stranger chose, and may be the numbers of handles of ours
		 * that have nothing to do with it: they are used, and later
		 * closed, only if the memory holds the number sent with
		 * them and is not that of a connection we have already:
		 * whoever made that one knows its number too.
		 */
		if (win32_pass_known((HANDLE)(uintptr_t)value)) {
			SetLastError(ERROR_ALREADY_EXISTS);
			break;
		}
		shared = MapViewOfFile((HANDLE)(uintptr_t)value,
		    FILE_MAP_ALL_ACCESS, 0, 0, sizeof *shared);
		if (shared == NULL)
			break;
		if (memcmp(shared->nonce, nonce, sizeof nonce) != 0) {
			UnmapViewOfFile(shared);
			SetLastError(ERROR_INVALID_DATA);
			break;
		}
		p->shared = shared;
		p->map = (HANDLE)(uintptr_t)value;
		if (token != 0 && token != value &&
		    !win32_pass_known((HANDLE)(uintptr_t)token) &&
		    win32_fd_token_uid((HANDLE)(uintptr_t)token) != (uid_t)-1)
			p->peer_token = (HANDLE)(uintptr_t)token;
		return (1);
	case 'L':
		/* It is among the other process's: take a copy. */
		if ((process = win32_pass_peer(e, 1)) == NULL ||
		    !DuplicateHandle(process, (HANDLE)(uintptr_t)value,
		    GetCurrentProcess(), &map, 0, FALSE,
		    DUPLICATE_SAME_ACCESS))
			break;
		if (win32_pass_map(p, map) != 0) {
			CloseHandle(map);
			break;
		}
		if (memcmp(p->shared->nonce, nonce, sizeof nonce) != 0) {
			UnmapViewOfFile(p->shared);
			p->shared = NULL;
			CloseHandle(p->map);
			p->map = NULL;
			SetLastError(ERROR_INVALID_DATA);
			break;
		}
		return (1);
	}

fail:
	win32_log("pass: no shared memory with process %lu (%#x, error %lu)",
	    e->peer_pid, (u_char)p->buf[magic], GetLastError());
	errno = ECONNRESET;
	return (-1);
}

/*
 * Who is at the other end: the user of the process there, as a user ID (see
 * getuid() and win32_sid_uid()).
 */

/* The user a token is for, as a user ID; (uid_t)-1 if it cannot be read. */
static uid_t
win32_fd_token_uid(HANDLE token)
{
	TOKEN_USER	*tu;
	DWORD		 size = 0;
	uid_t		 uid = (uid_t)-1;

	GetTokenInformation(token, TokenUser, NULL, 0, &size);
	if (size != 0 && (tu = malloc(size)) != NULL) {
		if (GetTokenInformation(token, TokenUser, tu, size, &size))
			uid = win32_sid_uid(tu->User.Sid);
		free(tu);
	}
	return (uid);
}

int
getpeereid(int fd, uid_t *uid, gid_t *gid)
{
	struct win32_fd	*e = win32_fd_find(fd);
	HANDLE		 process, token;
	struct timeval	 tv;
	fd_set		 rfds;
	u_int		 tries;

	if (e == NULL || e->peer_pid == 0) {
		errno = ENOTCONN;
		return (-1);
	}
	*uid = (uid_t)-1;

	/* Ask Windows who the process at the other end belongs to. */
	if (e->pass != NULL)
		process = win32_pass_peer(e, 0);
	else {
		process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,
		    FALSE, e->peer_pid);
	}
	if (process != NULL) {
		if (OpenProcessToken(process, TOKEN_QUERY, &token)) {
			*uid = win32_fd_token_uid(token);
			CloseHandle(token);
		}
		if (e->pass == NULL)
			CloseHandle(process);
	}
	/*
	 * If it has more privileges than we have, we may not; but then it
	 * has told us itself, at the very start of the connection: see
	 * win32_pass_announce(). tmux asks as soon as it has accepted the
	 * connection, so wait a moment for that to arrive.
	 */
	if (*uid == (uid_t)-1 && e->pass != NULL) {
		for (tries = 0; tries < 200 && e->pass->shared == NULL;
		    tries++) {
			FD_ZERO(&rfds);
			FD_SET(e->s, &rfds);
			tv.tv_sec = 0;
			tv.tv_usec = 10000;
			if (select(0, &rfds, NULL, NULL, &tv) == SOCKET_ERROR)
				break;
			if (win32_pass_preamble(e) != -1 || errno != EAGAIN)
				break;
		}
		if (e->pass->peer_token != NULL)
			*uid = win32_fd_token_uid(e->pass->peer_token);
	}

	if (*uid == (uid_t)-1) {
		errno = EPERM;
		return (-1);
	}
	*gid = *uid;
	return (0);
}

/* Add the descriptor to this side's ring, to go with the next byte sent. */
static int
win32_pass_send(struct win32_fd *e, int fd)
{
	struct win32_pass	*p = e->pass;
	struct win32_pass_ring	*ring;
	struct win32_pass_entry	*entry;
	struct win32_fd		*passed = win32_fd_find(fd);
	HANDLE			 copy;
	u_int			 slot;

	if (p == NULL || p->shared == NULL || passed == NULL ||
	    e->peer_pid == 0) {
		errno = EINVAL;
		return (-1);
	}
	if (p->marked)
		return (0);

	ring = &p->shared->rings[p->side];
	if ((ULONG)(ring->head - ring->tail) >= WIN32_PASS_SLOTS) {
		errno = EAGAIN;
		return (-1);
	}
	entry = WIN32_PASS_ENTRY(ring, ring->head);
	/*
	 * Windows puts the socket into the other process. It will not if
	 * that process has more privileges than we have (a server started by
	 * an administrator's ssh login, a client on the desktop): then a
	 * second handle to the socket is kept here for the other process,
	 * which may open us, to take. Taking it closes it here, so that as
	 * on Unix we are left with nothing of a descriptor passed and closed.
	 * (A slot comes round again only after its entry was taken.)
	 */
	slot = (ULONG)ring->head % WIN32_PASS_SLOTS;
	win32_pass_unkeep(p, slot);
	memset(entry, 0, sizeof *entry);
	if (win32_pass_leave_sockets ||
	    WSADuplicateSocketW(passed->s, e->peer_pid, &entry->info) != 0) {
		if (!DuplicateHandle(GetCurrentProcess(), (HANDLE)passed->s,
		    GetCurrentProcess(), &copy, 0, FALSE,
		    DUPLICATE_SAME_ACCESS)) {
			errno = EIO;
			return (-1);
		}
		entry->take = 1;
		entry->handle = (uintptr_t)copy;
		p->kept[slot] = copy;
	}
	entry->offset = p->sent;
	entry->type = passed->type;
	entry->lazy = passed->lazy;
	/*
	 * Our terminal: its mode and size are kept in this connection's
	 * shared memory from here on, where the other side can reach them.
	 */
	if (passed->type == WIN32_FD_TTY &&
	    win32_tty_share(passed, p->map) != 0)
		entry->type = WIN32_FD_SOCKET;
	InterlockedIncrement(&ring->head);
	p->marked = 1;
	return (0);
}

/* Take the descriptor at the front of the other side's ring. */
static int
win32_pass_receive(struct win32_fd *from, struct win32_pass_ring *ring)
{
	struct win32_pass	*p = from->pass;
	struct win32_pass_entry	*shared, entry;
	struct win32_fd		*e;
	SOCKET			 s = INVALID_SOCKET;
	HANDLE			 process, h;

	/*
	 * The entry is in memory the other process can write: work from one
	 * copy of it.
	 */
	shared = WIN32_PASS_ENTRY(ring, ring->tail);
	memcpy(&entry, shared, sizeof entry);
	if (entry.take) {
		/* It is in the other process: go and get it. */
		if ((process = win32_pass_peer(from, 1)) != NULL &&
		    DuplicateHandle(process, (HANDLE)(uintptr_t)entry.handle,
		    GetCurrentProcess(), &h, 0, FALSE,
		    DUPLICATE_SAME_ACCESS|DUPLICATE_CLOSE_SOURCE)) {
			s = (SOCKET)h;
			InterlockedExchange(&shared->taken, 1);
		} else {
			win32_log("pass: cannot take a socket from process "
			    "%lu: %lu", from->peer_pid, GetLastError());
		}
	} else {
		s = WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO,
		    FROM_PROTOCOL_INFO, &entry.info, 0,
		    WSA_FLAG_OVERLAPPED|WSA_FLAG_NO_HANDLE_INHERIT);
	}
	if (s != INVALID_SOCKET) {
		if ((e = win32_fd_add(s, WIN32_FD_SOCKET)) == NULL) {
			closesocket(s);
			s = INVALID_SOCKET;
		} else if (entry.type == WIN32_FD_TTY)
			win32_tty_attach(e, p->map);
		else
			e->lazy = entry.lazy;
	}
	InterlockedIncrement(&ring->tail);
	return (s == INVALID_SOCKET ? -1 : (int)s);
}

ssize_t
win32_sendmsg(int fd, const struct msghdr *msg, __unused int flags)
{
	struct win32_fd	*e = win32_fd_find(fd), *passing = NULL;
	struct cmsghdr	*cmsg;
	WSABUF		 bufs[IOV_MAX];
	DWORD		 sent;
	int		 i, n = msg->msg_iovlen;

	if (e == NULL) {
		errno = EBADF;
		return (-1);
	}
	if (n > IOV_MAX)
		n = IOV_MAX;
	for (i = 0; i < n; i++) {
		bufs[i].buf = msg->msg_iov[i].iov_base;
		bufs[i].len = (ULONG)msg->msg_iov[i].iov_len;
	}

	cmsg = CMSG_FIRSTHDR(msg);
	if (cmsg != NULL && cmsg->cmsg_level == SOL_SOCKET &&
	    cmsg->cmsg_type == SCM_RIGHTS) {
		if (win32_pass_send(e, *(int *)CMSG_DATA(cmsg)) != 0)
			return (-1);
		passing = win32_fd_find(*(int *)CMSG_DATA(cmsg));
	}

	if (WSASend(e->s, bufs, n, &sent, 0, NULL, NULL) != 0) {
		win32_fd_set_error();
		return (-1);
	}
	if (e->pass != NULL && sent != 0) {
		e->pass->sent += sent;
		e->pass->marked = 0;
		/*
		 * The other process has the descriptor now: closing ours
		 * must not end what is behind it.
		 */
		if (passing != NULL)
			passing->passed = 1;
	}
	return (sent);
}

/*
 * Take up to len bytes from a socket that descriptors may be passed on.
 * *passed is the descriptor which came with the first of them, or -1.
 */
static ssize_t
win32_pass_read(struct win32_fd *e, void *buf, size_t len, int *passed)
{
	struct win32_pass	*p = e->pass;
	struct win32_pass_ring	*ring;
	uint64_t		 offset;
	size_t			 want = len > INT_MAX ? INT_MAX : len;
	int			 n, have = 0;

	*passed = -1;
	if (p->preamble != 0 && (n = win32_pass_preamble(e)) != 1)
		return (n);
	if (p->shared == NULL) {
		errno = ECONNRESET;
		return (-1);
	}

	/*
	 * Look at what is here first. An entry is added before its byte is
	 * sent, so once the byte can be seen the entry can be too.
	 */
	n = recv(e->s, buf, (int)want, MSG_PEEK);
	if (n == SOCKET_ERROR) {
		win32_fd_set_error();
		return (-1);
	}
	if (n == 0)
		return (0);
	want = n;

	ring = &p->shared->rings[!p->side];
	if (ring->tail != ring->head) {
		offset = WIN32_PASS_ENTRY(ring, ring->tail)->offset;
		if (offset < p->received) {
			/* For a byte already taken: the other end is broken. */
			errno = ECONNRESET;
			return (-1);
		}
		if (offset == p->received)
			have = 1;
		else if (offset - p->received < want)
			want = offset - p->received;
	}
	if (have) {
		*passed = win32_pass_receive(e, ring);
		/* Stop before the next one, if it is here too. */
		if (ring->tail != ring->head) {
			offset = WIN32_PASS_ENTRY(ring, ring->tail)->offset;
			if (offset <= p->received + 1)
				want = 1;
			else if (offset - p->received < want)
				want = offset - p->received;
		}
	}

	n = recv(e->s, buf, (int)want, 0);
	if (n == SOCKET_ERROR) {
		win32_fd_set_error();
		if (*passed != -1)
			win32_close(*passed);
		*passed = -1;
		return (-1);
	}
	p->received += n;
	return (n);
}

ssize_t
win32_recvmsg(int fd, struct msghdr *msg, __unused int flags)
{
	struct win32_fd	*e = win32_fd_find(fd);
	struct cmsghdr	*cmsg;
	size_t		 want;
	ssize_t		 n;
	int		 passed = -1;

	if (e == NULL || msg->msg_iovlen < 1) {
		errno = EBADF;
		return (-1);
	}
	want = msg->msg_iov[0].iov_len;
	if (want > INT_MAX)
		want = INT_MAX;

	/*
	 * What the server wrote to this client's terminal before sending a
	 * message must be on the terminal before the message is acted on.
	 */
	win32_tty_sync();
	win32_bridge_sync();

	win32_fd_wanted(e);
	if (e->pass != NULL)
		n = win32_pass_read(e, msg->msg_iov[0].iov_base, want, &passed);
	else {
		n = recv(e->s, msg->msg_iov[0].iov_base, (int)want, 0);
		if (n == SOCKET_ERROR) {
			win32_fd_set_error();
			n = -1;
		}
	}
	if (n <= 0)
		return (n);

	cmsg = CMSG_FIRSTHDR(msg);
	if (passed != -1 && cmsg != NULL &&
	    msg->msg_controllen >= CMSG_SPACE(sizeof(int))) {
		cmsg->cmsg_len = CMSG_LEN(sizeof(int));
		cmsg->cmsg_level = SOL_SOCKET;
		cmsg->cmsg_type = SCM_RIGHTS;
		*(int *)CMSG_DATA(cmsg) = passed;
		msg->msg_controllen = CMSG_SPACE(sizeof(int));
	} else {
		if (passed != -1)
			win32_close(passed);
		msg->msg_controllen = 0;
	}
	return (n);
}

/*
 * Somebody wants to read from a descriptor. Standard input is not read
 * until then, by the client or by the server it was passed to: what tmux
 * does not ask for must be left for whoever comes next, as when a script
 * runs tmux and then reads more of its own input. The thread waiting to
 * read is told by a byte sent to it the other way through the socket.
 */
static void
win32_fd_wanted(struct win32_fd *e)
{
	if (!e->lazy)
		return;
	e->lazy = 0;
	send(e->s, "", 1, 0);
}

/*
 * Reading and writing.
 */
ssize_t
win32_read(int fd, void *buf, size_t len)
{
	struct win32_fd	*e = win32_fd_find(fd);
	ssize_t		 size;
	int		 n, passed;

	if (e == NULL)
		return (_read(fd, buf, len > INT_MAX ? INT_MAX : (u_int)len));
	win32_fd_wanted(e);
	if (e->pass != NULL) {
		/* Nowhere to put a descriptor that comes with these bytes. */
		size = win32_pass_read(e, buf, len, &passed);
		if (passed != -1)
			win32_close(passed);
		return (size);
	}
	n = recv(e->s, buf, len > INT_MAX ? INT_MAX : (int)len, 0);
	if (n == SOCKET_ERROR) {
		win32_fd_set_error();
		return (-1);
	}
	return (n);
}

ssize_t
win32_write(int fd, const void *buf, size_t len)
{
	struct win32_fd	*e = win32_fd_find(fd);
	int		 n;

	if (e == NULL)
		return (_write(fd, buf, len > INT_MAX ? INT_MAX : (u_int)len));
	n = send(e->s, buf, len > INT_MAX ? INT_MAX : (int)len, 0);
	if (n == SOCKET_ERROR) {
		win32_fd_set_error();
		return (-1);
	}
	/* Every byte counts towards where the next descriptor goes. */
	if (e->pass != NULL)
		e->pass->sent += n;
	return (n);
}

ssize_t
win32_readv(int fd, const struct iovec *iov, int iovcnt)
{
	if (iovcnt < 1) {
		errno = EINVAL;
		return (-1);
	}
	return (win32_read(fd, iov[0].iov_base, iov[0].iov_len));
}

ssize_t
win32_writev(int fd, const struct iovec *iov, int iovcnt)
{
	struct win32_fd	*e = win32_fd_find(fd);
	WSABUF		 bufs[IOV_MAX];
	DWORD		 sent;
	int		 i;

	if (e == NULL || iovcnt < 1) {
		errno = EBADF;
		return (-1);
	}
	if (iovcnt > IOV_MAX)
		iovcnt = IOV_MAX;
	for (i = 0; i < iovcnt; i++) {
		bufs[i].buf = iov[i].iov_base;
		bufs[i].len = (ULONG)iov[i].iov_len;
	}
	if (WSASend(e->s, bufs, iovcnt, &sent, 0, NULL, NULL) != 0) {
		win32_fd_set_error();
		return (-1);
	}
	if (e->pass != NULL)
		e->pass->sent += sent;
	return (sent);
}

int
win32_close(int fd)
{
	struct win32_fd	*e = win32_fd_find(fd);

	if (e == NULL)
		return (_close(fd));

	if (e->type == WIN32_FD_TTY)
		win32_tty_close(e);
	if (e->bridge != NULL)
		win32_bridge_close(e->bridge, e->passed);
	if (e->pass != NULL)
		win32_pass_free(e->pass);
	if (e->lock != NULL)
		win32_flock(fd, LOCK_UN);
	closesocket(e->s);
	win32_fd_remove(e);
	return (0);
}

/* A second descriptor for the same socket. */
static int
win32_fd_dup_socket(struct win32_fd *e)
{
	struct win32_fd	*copy;
	SOCKET		 s;

	if ((s = win32_fd_copy((int)e->s)) == INVALID_SOCKET) {
		win32_fd_set_error();
		return (-1);
	}
	if ((copy = win32_fd_add(s, WIN32_FD_SOCKET)) == NULL) {
		closesocket(s);
		errno = ENOMEM;
		return (-1);
	}
	copy->flags = e->flags;
	copy->family = e->family;
	copy->peer_pid = e->peer_pid;
	copy->lazy = e->lazy;
	return ((int)s);
}

/*
 * dup(). For 0, 1 and 2 this is how tmux gets a descriptor it can wait on
 * and pass to the server: a terminal if it is the console, otherwise a
 * bridge to whatever the standard handle is.
 */
int
win32_dup(int fd)
{
	static int	 given;
	struct win32_fd	*e = win32_fd_find(fd);
	HANDLE		 h, copy;
	intptr_t	 handle;
	DWORD		 mode;

	if (e != NULL)
		return (win32_fd_dup_socket(e));
	if (fd < 0 || fd > 2) {
		errno = EBADF;
		return (-1);
	}

	handle = _get_osfhandle(fd);
	h = (HANDLE)handle;
	if (h == INVALID_HANDLE_VALUE || h == NULL ||
	    !DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(),
	    &copy, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
		/* No such standard handle: as if it were /dev/null. */
		copy = CreateFileA("NUL", GENERIC_READ|GENERIC_WRITE,
		    FILE_SHARE_READ|FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0,
		    NULL);
		if (copy == INVALID_HANDLE_VALUE) {
			errno = EBADF;
			return (-1);
		}
	}
	if (fd == 0 && GetConsoleMode(copy, &mode) &&
	    (e = win32_tty_open_console()) != NULL) {
		/* The console, input and output, for the server to use. */
		CloseHandle(copy);
		given = 1;
	} else if (fd == 0) {
		/*
		 * The first time is to pass to the server, which may never
		 * read it. A second time is to read here and now, and that
		 * goes for lines typed at the console too.
		 */
		e = win32_bridge_open(copy, INVALID_HANDLE_VALUE,
		    given ? 0 : WIN32_BRIDGE_LAZY);
		given = 1;
	} else
		e = win32_bridge_open(INVALID_HANDLE_VALUE, copy, 0);
	if (e == NULL) {
		errno = EMFILE;
		return (-1);
	}
	return ((int)e->s);
}

int
win32_dup2(__unused int from, __unused int to)
{
	/* Only used in the children of fork(), which there are none of. */
	errno = ENOSYS;
	return (-1);
}

int
win32_fcntl(int fd, int cmd, ...)
{
	struct win32_fd	*e = win32_fd_find(fd);
	va_list		 ap;
	u_long		 nonblocking;
	int		 arg;

	switch (cmd) {
	case F_GETFL:
		return (e != NULL ? e->flags : 0);
	case F_SETFL:
		va_start(ap, cmd);
		arg = va_arg(ap, int);
		va_end(ap);
		if (e == NULL)
			return (0);
		/* What tmux makes non-blocking it is about to wait on. */
		if (arg & O_NONBLOCK)
			win32_fd_wanted(e);
		nonblocking = (arg & O_NONBLOCK) != 0;
		if (ioctlsocket(e->s, FIONBIO, &nonblocking) != 0) {
			win32_fd_set_error();
			return (-1);
		}
		e->flags = arg & O_NONBLOCK;
		return (0);
	case F_GETFD:
	case F_SETFD:
		/* No handle is inherited unless it is asked for. */
		return (0);
	}
	errno = EINVAL;
	return (-1);
}

int
win32_ioctl(int fd, unsigned long request, void *arg)
{
	struct win32_fd	*e = win32_fd_find(fd);
	u_long		 n;

	if (e == NULL) {
		errno = EBADF;
		return (-1);
	}
	if (request == (unsigned long)FIONREAD) {
		win32_fd_wanted(e);
		if (ioctlsocket(e->s, FIONREAD, &n) != 0) {
			win32_fd_set_error();
			return (-1);
		}
		*(int *)arg = n > INT_MAX ? INT_MAX : (int)n;
		return (0);
	}
	if (e->type != WIN32_FD_TTY) {
		errno = ENOTTY;
		return (-1);
	}
	return (win32_tty_ioctl(e, request, arg));
}

int
win32_poll(struct pollfd *fds, nfds_t nfds, int timeout)
{
	struct win32_fd	*e;
	nfds_t		 i;
	int		 n;

	/*
	 * Only sockets can be waited for. Anything else, which here can
	 * only be 0, 1 or 2, is said to be ready.
	 */
	if (nfds == 1 && win32_fd_find((int)fds[0].fd) == NULL) {
		fds[0].revents = fds[0].events;
		return (1);
	}
	for (i = 0; i < nfds; i++) {
		if ((fds[i].events & POLLIN) &&
		    (e = win32_fd_find((int)fds[i].fd)) != NULL)
			win32_fd_wanted(e);
	}
	if ((n = WSAPoll(fds, nfds, timeout)) == SOCKET_ERROR) {
		win32_fd_set_error();
		return (-1);
	}
	return (n);
}

void
closefrom(__unused int fd)
{
	/* Only used in the children of fork(), which there are none of. */
}

int
getdtablesize(void)
{
	return (16384);
}

/*
 * Bridges. A bridge has one socket of a pair and up to two handles. One
 * thread reads from the first handle and sends to the socket; another takes
 * from the socket and writes to the second handle. The descriptor tmux has
 * is the other socket of the pair.
 *
 * A handle opened for overlapped I/O can be given up on when the descriptor
 * is closed. Other handles cannot, so a thread stuck reading one is left
 * behind; that only happens for standard input, in a client about to exit.
 */
struct win32_bridge {
	SOCKET			 inner;
	SOCKET			 outer;		/* tmux's end, if it has one */

	HANDLE			 rh;
	HANDLE			 wh;
	int			 overlapped;
	int			 console;	/* wh is a console */
	struct win32_utf8	 utf8;
	int			 text;		/* rh has lines ending CR LF */
	int			 lazy;		/* rh is not read until asked */
	HANDLE			 stop;		/* tmux closed its end */

	HANDLE			 rthread;
	HANDLE			 wthread;
	volatile LONG		 references;
	volatile LONG		 writing;	/* has data not yet written */
	int			 passed;	/* another process has it */

	struct win32_bridge	*next;
};

static CRITICAL_SECTION		 win32_bridges_lock;
static struct win32_bridge	*win32_bridges;

/*
 * Take a reference to a bridge found on the list, unless its last one has
 * just gone and it is about to be freed.
 */
static int
win32_bridge_ref(struct win32_bridge *b)
{
	LONG	old;

	for (;;) {
		if ((old = b->references) == 0)
			return (0);
		if (InterlockedCompareExchange(&b->references, old + 1,
		    old) == old)
			return (1);
	}
}

static void
win32_bridge_unref(struct win32_bridge *b)
{
	struct win32_bridge	**bp;

	if (InterlockedDecrement(&b->references) != 0)
		return;

	EnterCriticalSection(&win32_bridges_lock);
	for (bp = &win32_bridges; *bp != NULL; bp = &(*bp)->next) {
		if (*bp == b) {
			*bp = b->next;
			break;
		}
	}
	LeaveCriticalSection(&win32_bridges_lock);

	closesocket(b->inner);
	if (b->rh != INVALID_HANDLE_VALUE)
		CloseHandle(b->rh);
	if (b->wh != INVALID_HANDLE_VALUE)
		CloseHandle(b->wh);
	if (b->rthread != NULL)
		CloseHandle(b->rthread);
	if (b->wthread != NULL)
		CloseHandle(b->wthread);
	CloseHandle(b->stop);
	free(b);
}

/*
 * Read or write all of a buffer on a handle. For an overlapped handle, stop
 * waiting when the bridge is stopped; a write is then given grace ms more.
 */
static int
win32_bridge_io(struct win32_bridge *b, int writing, char *buf, DWORD len,
    DWORD *done, HANDLE event, DWORD grace)
{
	HANDLE		h = writing ? b->wh : b->rh, events[2];
	OVERLAPPED	ov;
	BOOL		ok;

	*done = 0;
	if (!b->overlapped) {
		if (writing)
			return (WriteFile(h, buf, len, done, NULL) != 0);
		return (ReadFile(h, buf, len, done, NULL) != 0);
	}

	memset(&ov, 0, sizeof ov);
	ov.hEvent = event;
	if (writing)
		ok = WriteFile(h, buf, len, done, &ov);
	else
		ok = ReadFile(h, buf, len, done, &ov);
	if (ok)
		return (1);
	if (GetLastError() != ERROR_IO_PENDING)
		return (0);

	events[0] = event;
	events[1] = b->stop;
	if (WaitForMultipleObjects(2, events, FALSE, INFINITE) !=
	    WAIT_OBJECT_0 &&
	    WaitForSingleObject(event, grace) != WAIT_OBJECT_0) {
		CancelIoEx(h, &ov);
		GetOverlappedResult(h, &ov, done, TRUE);
		return (0);
	}
	return (GetOverlappedResult(h, &ov, done, FALSE) != 0);
}

static DWORD WINAPI
win32_bridge_reader(void *arg)
{
	struct win32_bridge	*b = arg;
	HANDLE			 event = CreateEventA(NULL, TRUE, FALSE, NULL);
	char			 buf[16384 + 1];
	DWORD			 n, i, out;
	int			 cr = 0;

	/* See win32_fd_wanted(): wait to be asked, or for the end. */
	if (b->lazy && recv(b->inner, buf, 1, 0) != 1)
		goto out;

	for (;;) {
		/* The first byte is for a CR kept from the time before. */
		if (!win32_bridge_io(b, 0, buf + 1, sizeof buf - 1, &n, event,
		    0) || n == 0)
			break;
		if (!b->text) {
			if (win32_fd_send_all(b->inner, buf + 1, n) != 0)
				break;
			continue;
		}
		/*
		 * Windows programs end lines with CR LF and tmux expects LF:
		 * take out each CR that has an LF after it.
		 */
		out = 0;
		if (cr && buf[1] != '\n')
			buf[out++] = '\r';
		for (i = 1; i <= n; i++) {
			if (buf[i] == '\r' && (i == n || buf[i + 1] == '\n')) {
				if (i == n)
					break;
				continue;
			}
			buf[out++] = buf[i];
		}
		cr = (i == n);
		if (out != 0 && win32_fd_send_all(b->inner, buf, out) != 0)
			break;
	}
	if (cr)
		win32_fd_send_all(b->inner, "\r", 1);
out:
	/* The end of the handle is the end of the file for tmux. */
	shutdown(b->inner, SD_SEND);
	CloseHandle(event);
	win32_bridge_unref(b);
	return (0);
}

static DWORD WINAPI
win32_bridge_writer(void *arg)
{
	struct win32_bridge	*b = arg;
	HANDLE			 event = CreateEventA(NULL, TRUE, FALSE, NULL);
	fd_set			 rfds;
	char			 buf[16384];
	DWORD			 done, n;
	int			 size;

	for (;;) {
		/*
		 * Say so before taking anything, so that win32_bridge_drain()
		 * never finds the socket empty with something still to write.
		 */
		FD_ZERO(&rfds);
		FD_SET(b->inner, &rfds);
		if (select(0, &rfds, NULL, NULL, NULL) == SOCKET_ERROR)
			break;
		InterlockedExchange(&b->writing, 1);
		size = recv(b->inner, buf, sizeof buf, 0);
		if (size <= 0)
			break;
		if (b->console) {
			/* A console takes characters, not bytes. */
			win32_console_write(b->wh, &b->utf8, buf, size);
			InterlockedExchange(&b->writing, 0);
			continue;
		}
		for (done = 0; done < (DWORD)size; done += n) {
			if (!win32_bridge_io(b, 1, buf + done, size - done,
			    &n, event, 5000) || n == 0)
				break;
		}
		if (done < (DWORD)size)
			break;
		InterlockedExchange(&b->writing, 0);
	}
	InterlockedExchange(&b->writing, 0);
	/* tmux closing its end is the end of the file for the handle. */
	CloseHandle(b->wh);
	b->wh = INVALID_HANDLE_VALUE;
	CloseHandle(event);
	win32_bridge_unref(b);
	return (0);
}

static struct win32_bridge *
win32_bridge_start(SOCKET inner, SOCKET outer, HANDLE rh, HANDLE wh,
    int flags)
{
	struct win32_bridge	*b;
	DWORD			 mode;

	if ((b = calloc(1, sizeof *b)) == NULL)
		return (NULL);
	b->overlapped = (flags & WIN32_BRIDGE_OVERLAPPED) != 0;
	b->text = (flags & WIN32_BRIDGE_TEXT) != 0;
	b->lazy = (flags & WIN32_BRIDGE_LAZY) != 0;
	b->console = !b->overlapped && wh != INVALID_HANDLE_VALUE &&
	    GetConsoleMode(wh, &mode);
	b->inner = inner;
	b->outer = outer;
	b->rh = rh;
	b->wh = wh;
	b->stop = CreateEventA(NULL, TRUE, FALSE, NULL);
	b->references = 1;

	EnterCriticalSection(&win32_bridges_lock);
	b->next = win32_bridges;
	win32_bridges = b;
	LeaveCriticalSection(&win32_bridges_lock);

	if (rh != INVALID_HANDLE_VALUE) {
		InterlockedIncrement(&b->references);
		b->rthread = CreateThread(NULL, 0, win32_bridge_reader, b, 0,
		    NULL);
		if (b->rthread == NULL)
			InterlockedDecrement(&b->references);
	}
	if (wh != INVALID_HANDLE_VALUE) {
		InterlockedIncrement(&b->references);
		b->wthread = CreateThread(NULL, 0, win32_bridge_writer, b, 0,
		    NULL);
		if (b->wthread == NULL)
			InterlockedDecrement(&b->references);
	}
	return (b);
}

/*
 * Make a descriptor for a handle to read from and a handle to write to
 * (either may be INVALID_HANDLE_VALUE). The bridge owns the handles from
 * here on, also if this fails.
 */
struct win32_fd *
win32_bridge_open(HANDLE rh, HANDLE wh, int flags)
{
	struct win32_fd	*e;
	SOCKET		 sv[2];

	if (win32_fd_pair(sv) != 0)
		goto fail;
	if ((e = win32_fd_add(sv[0], WIN32_FD_BRIDGE)) == NULL) {
		closesocket(sv[0]);
		closesocket(sv[1]);
		goto fail;
	}
	e->lazy = (flags & WIN32_BRIDGE_LAZY) != 0;
	e->bridge = win32_bridge_start(sv[1], sv[0], rh, wh, flags);
	if (e->bridge == NULL) {
		win32_close((int)sv[0]);
		closesocket(sv[1]);
		goto fail;
	}
	return (e);

fail:
	if (rh != INVALID_HANDLE_VALUE)
		CloseHandle(rh);
	if (wh != INVALID_HANDLE_VALUE)
		CloseHandle(wh);
	return (NULL);
}

/*
 * Put a bridge between a socket tmux already has the other end of and two
 * overlapped handles. The bridge owns the socket and the handles and lasts
 * until both handles have ended.
 */
int
win32_bridge_attach(SOCKET s, HANDLE rh, HANDLE wh)
{
	struct win32_bridge	*b;

	/* These are the pipes of a program, which writes text. */
	b = win32_bridge_start(s, INVALID_SOCKET, rh, wh,
	    WIN32_BRIDGE_OVERLAPPED|WIN32_BRIDGE_TEXT);
	if (b == NULL) {
		closesocket(s);
		if (rh != INVALID_HANDLE_VALUE)
			CloseHandle(rh);
		if (wh != INVALID_HANDLE_VALUE)
			CloseHandle(wh);
		return (-1);
	}
	win32_bridge_unref(b);
	return (0);
}

/* A socket of this process's own for the same connection as a descriptor. */
SOCKET
win32_fd_copy(int fd)
{
	WSAPROTOCOL_INFOW	info;

	if (WSADuplicateSocketW((SOCKET)fd, GetCurrentProcessId(), &info) != 0)
		return (INVALID_SOCKET);
	return (WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO,
	    FROM_PROTOCOL_INFO, &info, 0,
	    WSA_FLAG_OVERLAPPED|WSA_FLAG_NO_HANDLE_INHERIT));
}

/*
 * tmux has closed its end. If the descriptor was passed to another process,
 * that process has the socket too and the bridge carries on for it until it
 * closes its end. Otherwise, as on Unix, what was written to a file or to
 * standard output is there by the time close() returns.
 */
void
win32_bridge_close(struct win32_bridge *b, int passed)
{
	if (passed) {
		b->outer = INVALID_SOCKET;
		b->passed = 1;
		win32_bridge_unref(b);
		return;
	}
	if (!b->overlapped && b->wthread != NULL &&
	    b->outer != INVALID_SOCKET) {
		shutdown(b->outer, SD_SEND);
		WaitForSingleObject(b->wthread, 5000);
	}
	b->outer = INVALID_SOCKET;
	SetEvent(b->stop);
	if (!b->overlapped && b->rthread != NULL)
		CancelSynchronousIo(b->rthread);
	win32_bridge_unref(b);
}

/*
 * Before the process exits, let what was written through bridges reach the
 * handles: a file being saved, or the output of a command. A bridge whose
 * socket tmux still has is told that this is the end and waited for. One
 * whose socket another process has (the server, given our standard output)
 * will not end until that process closes it, which may be after we have
 * gone, so it is only given the time to write what it has been sent.
 */
void
win32_bridge_drain(void)
{
	struct win32_bridge	*b, *busy[MAXIMUM_WAIT_OBJECTS];
	HANDLE			 threads[MAXIMUM_WAIT_OBJECTS];
	DWORD			 n = 0, nbusy = 0, i, tries;
	u_long			 left;

	EnterCriticalSection(&win32_bridges_lock);
	for (b = win32_bridges; b != NULL; b = b->next) {
		if (b->wthread == NULL)
			continue;
		if (b->outer == INVALID_SOCKET) {
			if (nbusy < nitems(busy) && win32_bridge_ref(b))
				busy[nbusy++] = b;
			continue;
		}
		if (n == nitems(threads))
			continue;
		shutdown(b->outer, SD_SEND);
		if (DuplicateHandle(GetCurrentProcess(), b->wthread,
		    GetCurrentProcess(), &threads[n], 0, FALSE,
		    DUPLICATE_SAME_ACCESS))
			n++;
	}
	LeaveCriticalSection(&win32_bridges_lock);

	if (n != 0)
		WaitForMultipleObjects(n, threads, TRUE, 5000);
	while (n != 0)
		CloseHandle(threads[--n]);

	for (tries = 0; tries < 1000 && nbusy != 0; tries++) {
		for (i = 0; i < nbusy; i++) {
			if (ioctlsocket(busy[i]->inner, FIONREAD, &left) == 0 &&
			    (left != 0 || busy[i]->writing))
				break;
		}
		if (i == nbusy)
			break;
		Sleep(1);
	}
	for (i = 0; i < nbusy; i++)
		win32_bridge_unref(busy[i]);
}

/*
 * Wait until what another process has written to our standard output or
 * standard error through a descriptor we passed it has been written. As
 * with the terminal (win32_tty_sync()), on Unix the server would have
 * written it itself before its next message to us arrived.
 */
static void
win32_bridge_sync(void)
{
	static int		 stuck;
	struct win32_bridge	*b;
	u_long			 left;
	u_int			 tries;
	int			 busy;

	/*
	 * If it did not come to an end last time (whatever our output goes
	 * to has stopped reading), look but do not wait all over again for
	 * each message.
	 */
	for (tries = 0; tries < (stuck ? 1 : 1000); tries++) {
		busy = 0;
		EnterCriticalSection(&win32_bridges_lock);
		for (b = win32_bridges; b != NULL; b = b->next) {
			if (!b->passed || b->wthread == NULL)
				continue;
			if (ioctlsocket(b->inner, FIONREAD, &left) == 0 &&
			    (left != 0 || b->writing)) {
				busy = 1;
				break;
			}
		}
		LeaveCriticalSection(&win32_bridges_lock);
		if (!busy) {
			stuck = 0;
			return;
		}
		Sleep(1);
	}
	stuck = 1;
}

/*
 * Start up, before main().
 */
static void
win32_fd_invalid_parameter(__unused const wchar_t *expression,
    __unused const wchar_t *function, __unused const wchar_t *file,
    __unused unsigned int line, __unused uintptr_t reserved)
{
	/* The C runtime would end the program; let the call fail instead. */
}

static void __attribute__((constructor))
win32_fd_init(void)
{
	WSADATA		 wsa;
	const char	*path;

	_set_invalid_parameter_handler(win32_fd_invalid_parameter);
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
		abort();
	InitializeCriticalSection(&win32_bridges_lock);
	InitializeCriticalSection(&win32_log_lock);
	if ((path = getenv("TMUX_WIN32_LOG")) != NULL && *path != '\0')
		win32_log_path = strdup(path);

	/* No translation of line endings behind tmux's back. */
	_setmode(0, _O_BINARY);
	_setmode(1, _O_BINARY);
	_setmode(2, _O_BINARY);

	win32_environ_init();
	win32_proc_init();
	atexit(win32_bridge_drain);
}
