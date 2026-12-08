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

#ifndef COMPAT_WIN32_H
#define COMPAT_WIN32_H

/*
 * The POSIX interfaces tmux uses that native Windows (mingw-w64) does not
 * have. The headers in compat/win32 stand in for the missing system headers
 * and all include this file; the functions are in compat/win32-*.c.
 *
 * Two rules hold everywhere:
 *
 * - A file descriptor is a Winsock socket. libevent can only wait on sockets
 *   on Windows, so anything else (a console, a pseudo console, a file, a
 *   pipe to a child) is reached through a socket with a thread copying
 *   between the two. The exceptions are 0, 1, 2 and the result of mkstemp(),
 *   which are C runtime descriptors.
 *
 * - A path is a Windows path with forward slashes ("C:/Users/me"). Paths
 *   given by the user may be in any form.
 */

#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <afunix.h>

#include <sys/types.h>
#include <sys/stat.h>

#include <direct.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Names from the Windows headers that tmux uses for something else. */
#undef environ
#undef ERROR
#undef small
#undef near
#undef far
#undef interface
#undef min
#undef max

/*
 * Types.
 */
typedef unsigned int	uid_t;
typedef unsigned int	gid_t;
typedef unsigned int	id_t;
typedef char	       *caddr_t;
typedef unsigned char	cc_t;
typedef unsigned int	speed_t;
typedef unsigned int	tcflag_t;
typedef unsigned long long win32_sigset_t;
#define sigset_t win32_sigset_t
typedef int		nfds_t;

extern char	**environ;

/*
 * Paths. A few Unix paths that tmux has compiled in are understood wherever
 * a path is taken: /bin/sh is the command interpreter (%ComSpec%), /dev/null
 * is NUL, /tmp is the user's temporary directory and /etc/tmux.conf is
 * %ProgramData%/tmux/tmux.conf.
 */
#define _PATH_DEFPATH	"C:/Windows/System32;C:/Windows"
#define PATH_IS_ABSOLUTE(path) win32_path_is_absolute(path)
int		 win32_path_is_absolute(const char *);
#define _PATH_VI	"notepad.exe"

/*
 * Files. open() gives a socket, see above.
 */
#define O_NONBLOCK	0x40000000
#define O_NOCTTY	0
#ifndef O_CLOEXEC
#define O_CLOEXEC	0
#endif
#define F_GETFL		3
#define F_SETFL		4
#define F_GETFD		1
#define F_SETFD		2
#define FD_CLOEXEC	1
#define LOCK_SH		1
#define LOCK_EX		2
#define LOCK_NB		4
#define LOCK_UN		8

#define S_IFLNK		0xa000
#define S_IFSOCK	0xc000
#define S_ISLNK(m)	(((m) & S_IFMT) == S_IFLNK)
#define S_ISSOCK(m)	(((m) & S_IFMT) == S_IFSOCK)
#ifndef S_IRWXG
#define S_IRWXG		0070
#define S_IRGRP		0040
#define S_IWGRP		0020
#define S_IXGRP		0010
#define S_IRWXO		0007
#define S_IROTH		0004
#define S_IWOTH		0002
#define S_IXOTH		0001
#endif

struct win32_stat {
	unsigned int	st_mode;
	uid_t		st_uid;
	gid_t		st_gid;
	long long	st_size;
	time_t		st_mtime;
	time_t		st_atime;
	time_t		st_ctime;
};

int		 win32_open(const char *, int, ...);
int		 win32_close(int);
ssize_t		 win32_read(int, void *, size_t);
ssize_t		 win32_write(int, const void *, size_t);
int		 win32_dup(int);
int		 win32_dup2(int, int);
int		 win32_fcntl(int, int, ...);
int		 win32_flock(int, int);
int		 win32_stat(const char *, struct win32_stat *);
int		 win32_lstat(const char *, struct win32_stat *);
int		 win32_fstat(int, struct win32_stat *);
int		 win32_access(const char *, int);
int		 win32_unlink(const char *);
int		 win32_mkdir(const char *, mode_t);
int		 win32_chdir(const char *);
char		*win32_getcwd(char *, size_t);
int		 win32_chmod(const char *, mode_t);
mode_t		 win32_umask(mode_t);
char		*win32_realpath(const char *, char *);
int		 win32_mkstemp(char *);
FILE		*win32_fopen(const char *, const char *);
void		 closefrom(int);
int		 getdtablesize(void);

/*
 * Vectored I/O and sockets. The Winsock functions of the same names take a
 * SOCKET, report errors through WSAGetLastError() and know nothing about
 * descriptor passing, so all are replaced.
 */
#define IOV_MAX		16
struct iovec {
	void	*iov_base;
	size_t	 iov_len;
};

struct msghdr {
	void		*msg_name;
	socklen_t	 msg_namelen;
	struct iovec	*msg_iov;
	int		 msg_iovlen;
	void		*msg_control;
	size_t		 msg_controllen;
	int		 msg_flags;
};

struct cmsghdr {
	size_t		 cmsg_len;
	int		 cmsg_level;
	int		 cmsg_type;
};

#define SCM_RIGHTS	1
#define PF_UNSPEC	AF_UNSPEC
#define SHUT_RD		SD_RECEIVE
#define SHUT_WR		SD_SEND
#define SHUT_RDWR	SD_BOTH
#define INFTIM		(-1)

#undef CMSG_DATA
#undef CMSG_SPACE
#undef CMSG_LEN
#undef CMSG_FIRSTHDR
#undef CMSG_NXTHDR
#define WIN32_CMSG_ALIGN(len)						\
	(((len) + sizeof(size_t) - 1) & ~(sizeof(size_t) - 1))
#define CMSG_DATA(cmsg)							\
	((unsigned char *)(cmsg) + WIN32_CMSG_ALIGN(sizeof(struct cmsghdr)))
#define CMSG_SPACE(len)							\
	(WIN32_CMSG_ALIGN(sizeof(struct cmsghdr)) + WIN32_CMSG_ALIGN(len))
#define CMSG_LEN(len)							\
	(WIN32_CMSG_ALIGN(sizeof(struct cmsghdr)) + (len))
#define CMSG_FIRSTHDR(mhdr)						\
	((mhdr)->msg_controllen >= sizeof(struct cmsghdr) ?		\
	    (struct cmsghdr *)(mhdr)->msg_control : NULL)
#define CMSG_NXTHDR(mhdr, cmsg)						\
	((char *)(cmsg) + WIN32_CMSG_ALIGN((cmsg)->cmsg_len) +		\
	    WIN32_CMSG_ALIGN(sizeof(struct cmsghdr)) >			\
	    (char *)(mhdr)->msg_control + (mhdr)->msg_controllen ?	\
	    NULL : (struct cmsghdr *)((char *)(cmsg) +			\
	    WIN32_CMSG_ALIGN((cmsg)->cmsg_len)))

int		 win32_socket(int, int, int);
int		 win32_socketpair(int, int, int, int[2]);
int		 win32_bind(int, const struct sockaddr *, socklen_t);
int		 win32_listen(int, int);
int		 win32_accept(int, struct sockaddr *, socklen_t *);
int		 win32_connect(int, const struct sockaddr *, socklen_t);
int		 win32_shutdown(int, int);
ssize_t		 win32_sendmsg(int, const struct msghdr *, int);
ssize_t		 win32_recvmsg(int, struct msghdr *, int);
ssize_t		 win32_readv(int, const struct iovec *, int);
ssize_t		 win32_writev(int, const struct iovec *, int);
int		 win32_poll(struct pollfd *, nfds_t, int);
int		 getpeereid(int, uid_t *, gid_t *);

/*
 * Terminals. A terminal is a socket whose far end is a console (the client
 * keeps the real console and copies) or a pseudo console (a pane).
 */
#define NCCS		20
#define VEOF		0
#define VEOL		1
#define VERASE		2
#define VINTR		3
#define VKILL		4
#define VMIN		5
#define VQUIT		6
#define VSTART		7
#define VSTOP		8
#define VSUSP		9
#define VTIME		10
#define VWERASE		11
#define VLNEXT		12
#define VREPRINT	13
#define _POSIX_VDISABLE	0

#define IGNBRK		0x0001
#define BRKINT		0x0002
#define IGNPAR		0x0004
#define PARMRK		0x0008
#define INPCK		0x0010
#define ISTRIP		0x0020
#define INLCR		0x0040
#define IGNCR		0x0080
#define ICRNL		0x0100
#define IXON		0x0200
#define IXOFF		0x0400
#define IXANY		0x0800
#define IUTF8		0x1000

#define OPOST		0x0001
#define ONLCR		0x0002
#define OCRNL		0x0004
#define ONLRET		0x0008

#define CSIZE		0x0030
#define CS8		0x0030
#define CREAD		0x0080
#define PARENB		0x0100
#define HUPCL		0x0400

#define ISIG		0x0001
#define ICANON		0x0002
#define ECHO		0x0008
#define ECHOE		0x0010
#define ECHOK		0x0020
#define ECHONL		0x0040
#define IEXTEN		0x0100
#define ECHOCTL		0x0200
#define ECHOKE		0x0800

#define TCSANOW		0
#define TCSADRAIN	1
#define TCSAFLUSH	2
#define TCIFLUSH	0
#define TCOFLUSH	1
#define TCIOFLUSH	2

struct termios {
	tcflag_t	c_iflag;
	tcflag_t	c_oflag;
	tcflag_t	c_cflag;
	tcflag_t	c_lflag;
	cc_t		c_cc[NCCS];
	speed_t		c_ispeed;
	speed_t		c_ospeed;
};

struct winsize {
	unsigned short	ws_row;
	unsigned short	ws_col;
	unsigned short	ws_xpixel;
	unsigned short	ws_ypixel;
};

#define TIOCGWINSZ	0x5413
#define TIOCSWINSZ	0x5414

int		 tcgetattr(int, struct termios *);
int		 tcsetattr(int, int, const struct termios *);
int		 tcflush(int, int);
speed_t		 cfgetispeed(const struct termios *);
speed_t		 cfgetospeed(const struct termios *);
int		 cfsetispeed(struct termios *, speed_t);
int		 cfsetospeed(struct termios *, speed_t);
int		 win32_ioctl(int, unsigned long, void *);
int		 win32_isatty(int);
char		*win32_ttyname(int);

/*
 * The terminal description. There is no terminfo database and only one
 * terminal, the console host, so it is built in: see compat/win32-term.c.
 */
struct win32_terminal;
typedef struct win32_terminal TERMINAL;
extern TERMINAL	*cur_term;

#define OK		0
#define ERR		(-1)

int		 setupterm(char *, int, int *);
int		 del_curterm(TERMINAL *);
char		*tigetstr(char *);
int		 tigetnum(char *);
int		 tigetflag(char *);
char		*tiparm_s(int, int, const char *, ...);

/*
 * Processes and signals. There is no fork(): each place tmux forks calls one
 * of the win32_spawn functions instead and never enters its child branch.
 * Signals are numbers delivered by this layer through libevent's ordinary
 * signal events, raised by threads watching children and the console.
 */
/*
 * libevent is built with the C runtime's NSIG (23) and drops any signal
 * number above it, so every number here must be below 23 and must not be one
 * the C runtime uses itself (2, 4, 6, 8, 11, 15, 21 and 22).
 */
#define SIGHUP		1
#define SIGQUIT		3
#define SIGTTIN		5
#define SIGTTOU		7
#define SIGKILL		9
#define SIGUSR1		10
#define SIGUSR2		12
#define SIGPIPE		13
#define SIGALRM		14
#define SIGWINCH	16
#define SIGCHLD		17
#define SIGCONT		18
#define SIGSTOP		19
#define SIGTSTP		20

#define SIG_BLOCK	0
#define SIG_UNBLOCK	1
#define SIG_SETMASK	2
#define SA_RESTART	0

struct sigaction {
	void		(*sa_handler)(int);
	sigset_t	 sa_mask;
	int		 sa_flags;
};

int		 sigaction(int, const struct sigaction *, struct sigaction *);
int		 sigprocmask(int, const sigset_t *, sigset_t *);
int		 sigemptyset(sigset_t *);
int		 sigfillset(sigset_t *);
int		 sigaddset(sigset_t *, int);
char		*strsignal(int);

#define WNOHANG		1
#define WUNTRACED	2
#define WIFEXITED(s)	(((s) & 0x7f) == 0)
#define WEXITSTATUS(s)	(((s) >> 8) & 0xff)
#define WIFSIGNALED(s)	(((s) & 0x7f) != 0 && ((s) & 0x7f) != 0x7f)
#define WTERMSIG(s)	((s) & 0x7f)
#define WIFSTOPPED(s)	(((s) & 0xff) == 0x7f)
#define WSTOPSIG(s)	(((s) >> 8) & 0xff)

pid_t		 fork(void);
pid_t		 waitpid(pid_t, int *, int);
int		 win32_kill(pid_t, int);
int		 killpg(pid_t, int);
pid_t		 getppid(void);
pid_t		 setsid(void);
int		 setpgid(pid_t, pid_t);
int		 daemon(int, int);
int		 win32_execl(const char *, const char *, ...);
int		 win32_execvp(const char *, char *const *);

struct win32_spawn {
	const char	 *shell;	/* shell, for cmd or a login shell */
	const char	 *cmd;		/* command for the shell, or NULL */
	char		**argv;		/* or run this directly, or NULL */
	char		**env;		/* ends with NULL; or NULL for ours */
	const char	 *cwd;		/* or NULL for the current directory */
	struct winsize	 *ws;		/* not NULL: in a new pseudo console */
	int		  in;		/* no pseudo console: stdin, or -1 */
	int		  out;		/* stdout, or -1 */
	int		  err;		/* stderr, or -1 */
};
pid_t		 win32_spawn(struct win32_spawn *, int *, char *, size_t);

/* The replacements for tmux's forks, in osdep-win32.c. */
struct environ;
pid_t		 win32_spawn_pane(const char *, int, char **, struct environ *,
		     const char *, struct winsize *, int *, char *);
pid_t		 win32_spawn_job(const char *, const char *, int, char **,
		     struct environ *, const char *, int, struct winsize *,
		     int[2], int *, char *);
pid_t		 win32_spawn_pipe(const char *, int, int, int);
pid_t		 win32_spawn_server(int *);

/*
 * Users. There is one: whoever runs tmux.
 */
struct passwd {
	char	*pw_name;
	uid_t	 pw_uid;
	gid_t	 pw_gid;
	char	*pw_dir;
	char	*pw_shell;
};

uid_t		 getuid(void);
uid_t		 geteuid(void);
gid_t		 getgid(void);
gid_t		 getegid(void);
struct passwd	*getpwuid(uid_t);
struct passwd	*getpwnam(const char *);

struct group {
	char	*gr_name;
	gid_t	 gr_gid;
};
struct group	*getgrgid(gid_t);
struct group	*getgrnam(const char *);

/*
 * Bits of libc.
 */
#define SYS_NMLN	256
struct utsname {
	char	sysname[SYS_NMLN];
	char	nodename[SYS_NMLN];
	char	release[SYS_NMLN];
	char	version[SYS_NMLN];
	char	machine[SYS_NMLN];
};
int		 uname(struct utsname *);

#define CODESET		0
char		*nl_langinfo(int);

#define FNM_NOMATCH	1
#define FNM_NOESCAPE	0x01
#define FNM_PATHNAME	0x02
#define FNM_PERIOD	0x04
#define FNM_LEADING_DIR	0x08
#define FNM_CASEFOLD	0x10
int		 fnmatch(const char *, const char *, int);

#define GLOB_NOSPACE	(-1)
#define GLOB_ABORTED	(-2)
#define GLOB_NOMATCH	(-3)
typedef struct {
	size_t	  gl_pathc;
	char	**gl_pathv;
	size_t	  gl_offs;
} glob_t;
int		 glob(const char *, int, int (*)(const char *, int), glob_t *);
void		 globfree(glob_t *);

char		*win32_getenv(const char *);
int		 win32_setenv(const char *, const char *, int);
int		 win32_unsetenv(const char *);

struct tm	*win32_localtime_r(const time_t *, struct tm *);
struct tm	*win32_gmtime_r(const time_t *, struct tm *);
char		*win32_ctime_r(const time_t *, char *);

int		 getpagesize(void);

/* There is no pty master device to keep open: any descriptor will do. */
#define getptmfd()	(INT_MAX)

/*
 * The names tmux calls. The files of this layer define WIN32_NO_RENAME first
 * so that they can reach the C runtime and Winsock functions underneath.
 */
#ifndef WIN32_NO_RENAME
#undef localtime_r
#undef gmtime_r
#undef ctime_r
#define open		win32_open
#define close		win32_close
#define read		win32_read
#define write		win32_write
#define dup		win32_dup
#define dup2		win32_dup2
#define fcntl		win32_fcntl
#define flock		win32_flock
#define stat		win32_stat
#define lstat		win32_lstat
#define fstat		win32_fstat
#define access		win32_access
#define unlink		win32_unlink
#define mkdir		win32_mkdir
#define chdir		win32_chdir
#define getcwd		win32_getcwd
#define chmod		win32_chmod
#define umask		win32_umask
#define realpath	win32_realpath
#define mkstemp		win32_mkstemp
#define fopen		win32_fopen
#define socket		win32_socket
#define socketpair	win32_socketpair
#define bind		win32_bind
#define listen		win32_listen
#define accept		win32_accept
#define connect		win32_connect
#define shutdown	win32_shutdown
#define sendmsg		win32_sendmsg
#define recvmsg		win32_recvmsg
#define readv		win32_readv
#define writev		win32_writev
#define poll		win32_poll
#define ioctl		win32_ioctl
#define isatty		win32_isatty
#define ttyname		win32_ttyname
#define kill		win32_kill
#define execl		win32_execl
#define execvp		win32_execvp
#define getenv		win32_getenv
#define setenv		win32_setenv
#define unsetenv	win32_unsetenv
#define localtime_r	win32_localtime_r
#define gmtime_r	win32_gmtime_r
#define ctime_r		win32_ctime_r
#endif

#endif /* COMPAT_WIN32_H */
