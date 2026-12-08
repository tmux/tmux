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

#ifndef COMPAT_WIN32_INTERNAL_H
#define COMPAT_WIN32_INTERNAL_H

/*
 * What the compat/win32-*.c files share with each other. Nothing here is
 * for tmux itself.
 */

#ifndef nitems
#define nitems(_a) (sizeof((_a)) / sizeof((_a)[0]))
#endif

/*
 * A descriptor: a socket, and what is behind it if it is not just a socket.
 * Only the main thread uses these.
 */
enum win32_fd_type {
	WIN32_FD_SOCKET,	/* a socket and nothing else */
	WIN32_FD_BRIDGE,	/* threads copy to or from other handles */
	WIN32_FD_TTY,		/* a terminal: a console or a pseudo console */
};

struct win32_bridge;
struct win32_pass;
struct win32_tty;

struct win32_fd {
	SOCKET			 s;
	enum win32_fd_type	 type;
	int			 flags;		/* O_NONBLOCK */
	int			 passed;	/* another process has it too */
	int			 lazy;		/* read only when asked */

	int			 family;	/* AF_UNIX, or 0 */
	int			 listening;
	DWORD			 peer_pid;	/* 0 if not known */

	struct win32_bridge	*bridge;
	struct win32_pass	*pass;		/* for passing descriptors */
	struct win32_tty	*tty;

	char			*path;		/* of a file from open() */
	HANDLE			 lock;		/* held by flock(), or NULL */

	struct win32_fd		*next;
};

/*
 * The mode and size of a client's terminal, shared by the client, which has
 * the console, and the server, which sets the one and reads the other.
 */
struct win32_tty_shared {
	volatile LONG	sequence;	/* how many times the mode was set */
	struct termios	tio;
	struct winsize	ws;
};

/* Bytes of a UTF-8 character whose other bytes have not come yet. */
struct win32_utf8 {
	char	held[4];
	u_int	nheld;
};

struct win32_pty;

/* win32-fd.c */
void		 win32_log(const char *, ...)
		     __attribute__((format(printf, 1, 2)));
struct win32_fd	*win32_fd_add(SOCKET, enum win32_fd_type);
struct win32_fd	*win32_fd_find(int);
void		 win32_fd_set_error(void);
void		 win32_fd_random_name(char *, size_t, const char *);
int		 win32_fd_pair(SOCKET[2]);
int		 win32_fd_send_all(SOCKET, const char *, size_t);
/*
 * Read a number that another thread or process writes with one of the
 * Interlocked functions, so that what it wrote before that is seen as well.
 */
static inline LONG
win32_load(volatile LONG *value)
{
	return (InterlockedCompareExchange(value, 0, 0));
}

SOCKET		 win32_fd_copy(int);
#define WIN32_BRIDGE_OVERLAPPED	0x1	/* the handles are overlapped */
#define WIN32_BRIDGE_TEXT	0x2	/* take the CR out of CR LF read */
#define WIN32_BRIDGE_LAZY	0x4	/* read nothing until asked to */
struct win32_fd	*win32_bridge_open(HANDLE, HANDLE, int);
int		 win32_bridge_attach(SOCKET, HANDLE, HANDLE);
void		 win32_bridge_close(struct win32_bridge *, int);
void		 win32_bridge_drain(void);
int		 win32_pass_create(struct win32_fd *);
HANDLE		 win32_pass_handle(struct win32_fd *);
int		 win32_pass_open(struct win32_fd *, HANDLE, int);
int		 win32_pass_leave(struct win32_fd *, SOCKET, HANDLE, DWORD *);
struct win32_fd	*win32_pass_take(HANDLE, DWORD);
extern int	 win32_server_child;
extern int	 win32_pass_leave_sockets;

/* win32-file.c */
void		 win32_file_lock_inherit(HANDLE);
HANDLE		 win32_file_lock_handle(void);

/* win32-tty.c */
struct win32_fd	*win32_tty_open_console(void);
int		 win32_tty_attach(struct win32_fd *, HANDLE);
int		 win32_tty_share(struct win32_fd *, HANDLE);
void		 win32_tty_close(struct win32_fd *);
void		 win32_tty_sync(void);
void		 win32_tty_restore(void);
void		 win32_tty_suspend(void);
int		 win32_tty_ioctl(struct win32_fd *, unsigned long, void *);
struct win32_fd	*win32_tty_open_pty(HPCON, HANDLE, HANDLE,
		     const struct winsize *, char *, size_t,
		     struct win32_pty **);
void		 win32_pty_set_process(struct win32_pty *, HANDLE);
void		 win32_pty_hangup(struct win32_pty *);
void		 win32_pty_unref(struct win32_pty *);
void		 win32_console_write(HANDLE, struct win32_utf8 *, const char *,
		     size_t);

/* win32-proc.c */
void		 win32_proc_init(void);
int		 win32_signal_raise(int);
char		*win32_proc_command_line(char *const *);
int		 win32_proc_runtime(const char *);

/* win32-path.c */
char		*win32_path_in(const char *, const char *(*)(const char *));
void		 win32_path_out(char *);

/* win32-misc.c */
void		 win32_environ_init(void);
const char	*win32_path_env(const char *);
uid_t		 win32_sid_uid(void *);

#endif /* COMPAT_WIN32_INTERNAL_H */
