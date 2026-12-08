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
 * Test of compat/win32-file.c on Windows: files, directories, ownership and
 * the lock.
 *
 *	file-test			the tests
 *	file-test lock path		try to take the lock; exit 10 if held
 *	file-test hold path		take the lock and exit holding it
 *	file-test drain path size	write a file and exit at once
 *	file-test stdout size		write to standard output and exit
 *	file-test ignore		take standard input and do not read it
 *	file-test first|second		read it through the first descriptor
 *					made for it, or a second one
 */

#include <dirent.h>

#include "win-test.h"

#include <aclapi.h>
#include <sddl.h>

#define BIG	(1024 * 1024)

static char	dir[PATH_MAX];

static const char *
in_dir(const char *name)
{
	static char	path[4][PATH_MAX];
	static u_int	next;
	char		*buf = path[next++ % 4];

	snprintf(buf, PATH_MAX, "%s/%s", dir, name);
	return (buf);
}

/* A byte that depends on where it is, so misplaced data shows. */
static char
pattern(size_t offset)
{
	return ("0123456789abcdefghijklmnopqrstuvw"[offset % 31]);
}

static int
write_pattern(int fd, size_t size)
{
	char	buf[4096];
	size_t	done, i, len;
	ssize_t	n;

	for (done = 0; done < size; done += n) {
		len = size - done < sizeof buf ? size - done : sizeof buf;
		for (i = 0; i < len; i++)
			buf[i] = pattern(done + i);
		if ((n = write(fd, buf, len)) <= 0)
			return (-1);
	}
	return (0);
}

/* How much of a file is the pattern: the size if all of it is. */
static long long
check_pattern(const char *path)
{
	char		 buf[4096];
	long long	 done = 0;
	ssize_t		 n, i;
	int		 fd;

	if ((fd = open(path, O_RDONLY)) == -1)
		return (-1);
	while ((n = read(fd, buf, sizeof buf)) > 0) {
		for (i = 0; i < n; i++) {
			if (buf[i] != pattern(done + i)) {
				close(fd);
				return (-2 - (done + i));
			}
		}
		done += n;
	}
	close(fd);
	return (n == 0 ? done : -1);
}

static int
child(int argc, char **argv)
{
	char	buf[256];
	ssize_t	n;
	int	fd;

	if (strcmp(argv[1], "lock") == 0 || strcmp(argv[1], "hold") == 0) {
		if ((fd = open(argv[2], O_WRONLY|O_CREAT, 0600)) == -1)
			return (11);
		if (flock(fd, LOCK_EX|LOCK_NB) == -1)
			return (errno == EAGAIN ? 10 : 12);
		if (strcmp(argv[1], "lock") == 0) {
			flock(fd, LOCK_UN);
			close(fd);
		}
		return (0);
	}
	if (strcmp(argv[1], "drain") == 0 && argc == 4) {
		fd = open(argv[2], O_WRONLY|O_CREAT|O_TRUNC, 0644);
		if (fd == -1 || write_pattern(fd, atoi(argv[3])) != 0)
			return (11);
		/* No close: what was written must still arrive. */
		exit(0);
	}
	if (strcmp(argv[1], "ignore") == 0) {
		/* Standard input is there but nobody reads it. */
		if (dup(STDIN_FILENO) == -1)
			return (11);
		Sleep(500);
		return (0);
	}
	if (strcmp(argv[1], "first") == 0 || strcmp(argv[1], "second") == 0) {
		/* Read it through the first descriptor, or a second. */
		if ((fd = dup(STDIN_FILENO)) == -1)
			return (11);
		if (strcmp(argv[1], "second") == 0 &&
		    (fd = dup(STDIN_FILENO)) == -1)
			return (11);
		n = test_read_all(fd, buf, sizeof buf, 10000);
		if (n > 0)
			_write(STDOUT_FILENO, buf, n);
		return (0);
	}
	if (strcmp(argv[1], "stdout") == 0 && argc == 3) {
		if ((fd = dup(STDOUT_FILENO)) == -1 ||
		    write_pattern(fd, atoi(argv[2])) != 0)
			return (11);
		exit(0);
	}
	return (13);
}

static void
test_directories(void)
{
	struct stat	sb;
	char		buf[PATH_MAX * 3], resolved[PATH_MAX], *cp;
	uid_t		uid = getuid();

	strlcpy(dir, test_dir("file"), sizeof dir);
	CHECK(mkdir(dir, 0700) == 0, "mkdir %s", dir);
	CHECK(mkdir(dir, 0700) == -1 && errno == EEXIST, "mkdir again");

	/* What make_label() in tmux.c asks of the socket directory. */
	CHECK(stat(dir, &sb) == 0, "stat directory");
	CHECK(S_ISDIR(sb.st_mode), "it is a directory (mode %o)", sb.st_mode);
	CHECK(sb.st_uid == uid, "it is ours (owner %u, we are %u)", sb.st_uid,
	    uid);
	CHECK((sb.st_mode & S_IRWXO) == 0, "nobody else can use it (mode %o)",
	    sb.st_mode);
	CHECK(lstat(dir, &sb) == 0 && S_ISDIR(sb.st_mode), "lstat");

	/* A junction is a link: lstat() must say so, stat() follows it. */
	snprintf(buf, sizeof buf, "%s/real", dir);
	mkdir(buf, 0700);
	realpath(dir, resolved);
	for (cp = resolved; *cp != '\0'; cp++) {
		if (*cp == '/')
			*cp = '\\';
	}
	snprintf(buf, sizeof buf, "mklink /J \"%s\\link\" \"%s\\real\" >nul",
	    resolved, resolved);
	if (system(buf) == 0) {
		snprintf(buf, sizeof buf, "%s/link", dir);
		CHECK(lstat(buf, &sb) == 0 && S_ISLNK(sb.st_mode),
		    "lstat of a junction says it is a link (mode %o)",
		    sb.st_mode);
		CHECK(stat(buf, &sb) == 0 && S_ISDIR(sb.st_mode),
		    "stat of it follows it");
	} else
		NOTE("could not make a junction");

	CHECK(stat("C:/Windows", &sb) == 0 && S_ISDIR(sb.st_mode) &&
	    (sb.st_mode & S_IRWXO) != 0,
	    "everybody can use C:/Windows (mode %o, owner %u)", sb.st_mode,
	    sb.st_uid);
	CHECK(stat("/tmp", &sb) == 0 && S_ISDIR(sb.st_mode), "stat /tmp");
	NOTE("/tmp has mode %o, owner %u", sb.st_mode, sb.st_uid);

	CHECK(stat(in_dir("missing"), &sb) == -1 && errno == ENOENT,
	    "stat of a missing file");
	CHECK(access(in_dir("missing"), F_OK) == -1 && errno == ENOENT,
	    "access of a missing file");
	CHECK(access(dir, R_OK|W_OK|X_OK) == 0, "access of the directory");

	CHECK(realpath(dir, resolved) != NULL, "realpath");
	NOTE("%s is %s", dir, resolved);
	CHECK(strchr(resolved, '\\') == NULL && resolved[1] == ':' &&
	    resolved[2] == '/' && resolved[strlen(resolved) - 1] != '/',
	    "realpath gives C:/ form");
	snprintf(buf, sizeof buf, "%s/", dir);
	CHECK(realpath(buf, buf) != NULL && strcmp(buf, resolved) == 0,
	    "realpath with a slash at the end");
	CHECK(realpath(in_dir("missing"), buf) == NULL && errno == ENOENT,
	    "realpath of a missing file");
	CHECK(realpath("/tmp/", buf) != NULL && buf[1] == ':',
	    "realpath /tmp/");

	CHECK(chdir(dir) == 0, "chdir");
	CHECK(getcwd(buf, sizeof buf) != NULL && strcmp(buf, resolved) == 0,
	    "getcwd is %s", buf);
	CHECK(getcwd(buf, 4) == NULL && errno == ERANGE,
	    "getcwd, small buffer");
	CHECK(chdir(in_dir("missing")) == -1 && errno == ENOENT,
	    "chdir to a missing directory");
	CHECK(realpath(".", buf) != NULL && strcmp(buf, resolved) == 0,
	    "realpath of .");
}

static void
test_files(void)
{
	struct stat		 sb;
	const char		*f1 = in_dir("f1");
	char			 buf[64], template[PATH_MAX], *real;
	PSECURITY_DESCRIPTOR	 sd = NULL;
	PACL			 acl = NULL;
	BOOL			 present = FALSE, defaulted;
	FILE			*f;
	int			 fd;

	fd = open(f1, O_WRONLY|O_CREAT|O_TRUNC, 0644);
	CHECK(fd != -1, "open to write");
	CHECK(write_pattern(fd, 100000) == 0, "write");
	CHECK(fstat(fd, &sb) == 0 && S_ISREG(sb.st_mode), "fstat (mode %o)",
	    sb.st_mode);
	CHECK(close(fd) == 0, "close");
	/* As on Unix: once it is closed, it is all in the file. */
	CHECK(stat(f1, &sb) == 0 && sb.st_size == 100000 &&
	    S_ISREG(sb.st_mode) && sb.st_uid == getuid(),
	    "stat after close: size %lld, mode %o, owner %u", sb.st_size,
	    sb.st_mode, sb.st_uid);
	CHECK(time(NULL) - sb.st_mtime < 120 && time(NULL) >= sb.st_mtime - 2,
	    "modification time is now");
	CHECK(check_pattern(f1) == 100000, "read it back: %lld",
	    check_pattern(f1));

	fd = open(f1, O_WRONLY|O_APPEND);
	CHECK(fd != -1 && write(fd, "tail", 4) == 4 && close(fd) == 0,
	    "append");
	CHECK(stat(f1, &sb) == 0 && sb.st_size == 100004, "size after append");
	fd = open(f1, O_WRONLY|O_CREAT|O_TRUNC, 0644);
	CHECK(fd != -1 && close(fd) == 0 && stat(f1, &sb) == 0 &&
	    sb.st_size == 0, "truncate");

	CHECK(open(f1, O_WRONLY|O_CREAT|O_EXCL, 0644) == -1 && errno == EEXIST,
	    "open O_EXCL of a file that is there");
	CHECK(open(in_dir("missing"), O_RDONLY) == -1 && errno == ENOENT,
	    "open of a missing file");
	CHECK(open(in_dir("no/such/dir"), O_WRONLY|O_CREAT, 0644) == -1 &&
	    errno == ENOENT, "open in a missing directory");

	fd = open("/dev/null", O_RDONLY);
	CHECK(fd != -1 && read(fd, buf, sizeof buf) == 0 && close(fd) == 0,
	    "/dev/null reads as empty");
	fd = open("/dev/null", O_WRONLY);
	CHECK(fd != -1 && write(fd, "x", 1) == 1 && close(fd) == 0,
	    "/dev/null takes writes");

	CHECK(access(f1, R_OK|W_OK) == 0, "access");
	CHECK(unlink(f1) == 0 && stat(f1, &sb) == -1 && errno == ENOENT,
	    "unlink");
	CHECK(unlink(f1) == -1 && errno == ENOENT, "unlink again");

	strlcpy(template, "/tmp/tmux.XXXXXXXX", sizeof template);
	fd = mkstemp(template);
	CHECK(fd != -1 && strncmp(template, "/tmp/tmux.", 10) == 0 &&
	    strchr(template, 'X') == NULL, "mkstemp gives %s", template);
	if (fd != -1) {
		f = fdopen(fd, "w");
		CHECK(f != NULL && fputs("text\n", f) >= 0 && fclose(f) == 0,
		    "fdopen of mkstemp");
		CHECK(stat(template, &sb) == 0 && sb.st_size == 5,
		    "the file is there");
		CHECK((sb.st_mode & 077) == 0 && sb.st_uid == getuid(),
		    "and is for its owner alone (mode %o)",
		    (u_int)sb.st_mode & 0777);
		CHECK(unlink(template) == 0, "and can be removed");
	}
	strlcpy(template, "/tmp/tmux.XXX", sizeof template);
	CHECK(mkstemp(template) == -1 && errno == EINVAL, "mkstemp, short");

	/* In a directory that lets everybody in, the file still does not. */
	CHECK(mkdir(in_dir("open"), 0755) == 0, "mkdir for everybody");
	real = realpath(in_dir("open"), NULL);
	CHECK(real != NULL &&
	    ConvertStringSecurityDescriptorToSecurityDescriptorA(
	    "D:(A;OICI;FA;;;WD)", SDDL_REVISION_1, &sd, NULL) &&
	    GetSecurityDescriptorDacl(sd, &present, &acl, &defaulted) &&
	    present && SetNamedSecurityInfoA(real, SE_FILE_OBJECT,
	    DACL_SECURITY_INFORMATION, NULL, NULL, acl, NULL) == ERROR_SUCCESS,
	    "everybody is let into it");
	CHECK(stat(in_dir("open"), &sb) == 0 && (sb.st_mode & 007) != 0,
	    "which shows in its mode (%o)", (u_int)sb.st_mode & 0777);
	fd = open(in_dir("open/plain"), O_WRONLY|O_CREAT, 0644);
	CHECK(fd != -1 && close(fd) == 0 &&
	    stat(in_dir("open/plain"), &sb) == 0 && (sb.st_mode & 007) != 0,
	    "and in the mode of a file made there (%o)",
	    (u_int)sb.st_mode & 0777);
	snprintf(template, sizeof template, "%s/open/tmux.XXXXXXXX", dir);
	fd = mkstemp(template);
	CHECK(fd != -1 && stat(template, &sb) == 0 &&
	    (sb.st_mode & 077) == 0 && sb.st_uid == getuid(),
	    "mkstemp there is for its owner alone (mode %o)",
	    (u_int)sb.st_mode & 0777);
	CHECK(fd != -1 && close(fd) == 0 && unlink(template) == 0 &&
	    unlink(in_dir("open/plain")) == 0, "both can be removed");
	CHECK(real != NULL && RemoveDirectoryA(real), "and so can it");
	if (sd != NULL)
		LocalFree(sd);
	free(real);

	f = fopen(in_dir("f2"), "wb");
	CHECK(f != NULL && fputs("a\n", f) >= 0 && fclose(f) == 0, "fopen");
	f = fopen(in_dir("f2"), "rb");
	CHECK(f != NULL && fgets(buf, sizeof buf, f) != NULL &&
	    strcmp(buf, "a\n") == 0 && fclose(f) == 0, "fopen to read");
	CHECK(fopen(in_dir("missing"), "rb") == NULL && errno == ENOENT,
	    "fopen of a missing file");
}

static void
test_names(void)
{
	/* "dir-" e-acute "-" two CJK characters "-" an emoji, in UTF-8. */
	static const char name[] = "dir-\303\251-\346\227\245\346\234\254-"
	    "\360\237\230\200";
	struct stat	 sb;
	struct dirent	*de;
	DIR		*d;
	char		 path[PATH_MAX], native[PATH_MAX], cwd[PATH_MAX];
	int		 fd, found = 0;

	snprintf(path, sizeof path, "%s/%s", dir, name);
	CHECK(mkdir(path, 0755) == 0, "mkdir with a UTF-8 name");
	CHECK(stat(path, &sb) == 0 && S_ISDIR(sb.st_mode), "stat of it");
	NOTE("under an owner-only directory: mode %o", sb.st_mode);

	realpath(dir, native);
	if ((d = opendir(native)) != NULL) {
		while ((de = readdir(d)) != NULL) {
			if (strcmp(de->d_name, name) == 0)
				found = 1;
		}
		closedir(d);
	}
	CHECK(found, "readdir gives the name in UTF-8");

	CHECK(chdir(path) == 0 && getcwd(cwd, sizeof cwd) != NULL &&
	    strlen(cwd) > sizeof name &&
	    strcmp(cwd + strlen(cwd) - (sizeof name - 1), name) == 0,
	    "chdir and getcwd with it");
	fd = open("file", O_WRONLY|O_CREAT, 0644);
	CHECK(fd != -1 && write(fd, "x", 1) == 1 && close(fd) == 0,
	    "create a file there");
	snprintf(path, sizeof path, "%s/%s/file", dir, name);
	CHECK(stat(path, &sb) == 0 && sb.st_size == 1, "and find it");
	CHECK(chdir(dir) == 0, "chdir back");
}

static void
test_socket_file(void)
{
	struct sockaddr_un	sa;
	struct stat		sb;
	int			fd;

	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	strlcpy(sa.sun_path, in_dir("sock"), sizeof sa.sun_path);
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(fd != -1 && bind(fd, (struct sockaddr *)&sa, sizeof sa) == 0,
	    "bind a socket at %s: %s", sa.sun_path, strerror(errno));
	CHECK(stat(sa.sun_path, &sb) == 0, "stat of the socket");
	CHECK(S_ISSOCK(sb.st_mode), "it is a socket (mode %o)", sb.st_mode);
	CHECK(sb.st_uid == getuid() && (sb.st_mode & S_IRWXO) == 0,
	    "it is ours alone (owner %u, mode %o)", sb.st_uid, sb.st_mode);
	CHECK(access(sa.sun_path, F_OK) == 0, "access of the socket");
	CHECK(chmod(sa.sun_path, 0700) == 0, "chmod");
	CHECK(fstat(fd, &sb) == 0 && S_ISSOCK(sb.st_mode), "fstat of a socket");
	close(fd);
	CHECK(unlink(sa.sun_path) == 0, "unlink of the socket");
}

static void
test_lock(void)
{
	const char	*path = in_dir("lock");
	int		 fd, fd2;

	fd = open(path, O_WRONLY|O_CREAT, 0600);
	CHECK(fd != -1 && flock(fd, LOCK_EX|LOCK_NB) == 0, "take the lock");
	CHECK(flock(fd, LOCK_EX|LOCK_NB) == 0, "take it again");
	fd2 = open(path, O_WRONLY|O_CREAT, 0600);
	CHECK(fd2 != -1 && flock(fd2, LOCK_EX|LOCK_NB) == -1 &&
	    errno == EAGAIN, "a second descriptor cannot");
	CHECK(test_wait(test_start(NULL, NULL, "lock \"%s\"", path),
	    20000) == 10, "another process cannot");
	CHECK(flock(fd, LOCK_UN) == 0, "unlock");
	CHECK(flock(fd2, LOCK_EX|LOCK_NB) == 0 && flock(fd2, LOCK_UN) == 0,
	    "now the second descriptor can");
	CHECK(test_wait(test_start(NULL, NULL, "lock \"%s\"", path),
	    20000) == 0, "and another process can");
	CHECK(test_wait(test_start(NULL, NULL, "hold \"%s\"", path),
	    20000) == 0, "a process exits holding the lock");
	CHECK(flock(fd, LOCK_EX) == 0, "which lets go of it");
	CHECK(close(fd) == 0, "close with the lock held");
	CHECK(flock(fd2, LOCK_EX|LOCK_NB) == 0, "which lets go of it too");
	close(fd2);
}

static void
test_drain(void)
{
	SECURITY_ATTRIBUTES	 sa = { sizeof sa, NULL, TRUE };
	const char		*path = in_dir("drain");
	HANDLE			 rd, wr, process;
	char			 buf[65536];
	DWORD			 n, i, total = 0;
	int			 ok = 1;

	CHECK(test_wait(test_start(NULL, NULL, "drain \"%s\" %d", path, BIG),
	    30000) == 0, "a process writes a file and exits");
	CHECK(check_pattern(path) == BIG, "all of it is there: %lld",
	    check_pattern(path));

	if (!CreatePipe(&rd, &wr, &sa, 0)) {
		CHECK(0, "CreatePipe");
		return;
	}
	SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
	process = test_start(wr, NULL, "stdout %d", BIG);
	CloseHandle(wr);
	while (ReadFile(rd, buf, sizeof buf, &n, NULL) && n != 0) {
		for (i = 0; i < n; i++) {
			if (buf[i] != pattern(total + i))
				ok = 0;
		}
		total += n;
	}
	CloseHandle(rd);
	CHECK(test_wait(process, 30000) == 0, "a process writes to a pipe");
	CHECK(total == BIG && ok, "all of it arrives in order: %lu", total);
}

/*
 * Standard input belongs to whoever reads it: a program that does not read
 * it leaves it all for the next one.
 */
static void
test_stdin(void)
{
	static const char	 text[] = "line one\nline two\n";
	static const char	*modes[] = { "ignore", "first", "second" };
	SECURITY_ATTRIBUTES	 sa = { sizeof sa, NULL, TRUE };
	HANDLE			 in_rd, in_wr, out_rd, out_wr, process;
	char			 buf[256];
	DWORD			 n, left;
	u_int			 i;

	for (i = 0; i < nitems(modes); i++) {
		if (!CreatePipe(&in_rd, &in_wr, &sa, 0) ||
		    !CreatePipe(&out_rd, &out_wr, &sa, 0)) {
			CHECK(0, "CreatePipe");
			return;
		}
		SetHandleInformation(in_wr, HANDLE_FLAG_INHERIT, 0);
		SetHandleInformation(out_rd, HANDLE_FLAG_INHERIT, 0);
		WriteFile(in_wr, text, sizeof text - 1, &n, NULL);
		if (i != 0)
			CloseHandle(in_wr);
		process = test_start(out_wr, in_rd, "%s", modes[i]);
		CloseHandle(out_wr);
		CHECK(test_wait(process, 30000) == 0, "a process with "
		    "standard input: %s", modes[i]);
		if (i == 0) {
			left = 0;
			PeekNamedPipe(in_rd, NULL, 0, NULL, &left, NULL);
			CHECK(left == sizeof text - 1, "what it did not read "
			    "is still there (%lu of %u bytes)", left,
			    (u_int)(sizeof text - 1));
			CloseHandle(in_wr);
		} else {
			memset(buf, 0, sizeof buf);
			ReadFile(out_rd, buf, sizeof buf - 1, &n, NULL);
			CHECK(strcmp(buf, text) == 0, "it read all of it "
			    "through the %s descriptor", modes[i]);
		}
		CloseHandle(in_rd);
		CloseHandle(out_rd);
	}
}

int
main(int argc, char **argv)
{
	test_self = argv[0];
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc > 1)
		return (child(argc, argv));

	test_directories();
	test_files();
	test_names();
	test_socket_file();
	test_lock();
	test_drain();
	test_stdin();
	return (test_done());
}
