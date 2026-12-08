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
#define _CRT_RAND_S

#include <sys/types.h>
#include <sys/socket.h>

#include <aclapi.h>
#include <sddl.h>
#include <share.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "compat.h"
#include "win32-internal.h"

#ifndef ACCESS_ALLOWED_CALLBACK_ACE_TYPE
#define ACCESS_ALLOWED_CALLBACK_ACE_TYPE 0x9
#define ACCESS_DENIED_CALLBACK_ACE_TYPE 0xA
#endif

/*
 * Files and directories for native Windows. Every path goes through
 * win32_path_in() on the way in and win32_path_out() on the way out.
 */

static HANDLE	win32_file_inherited_lock;
static HANDLE	win32_file_last_lock;

static void
win32_file_set_error(void)
{
	switch (GetLastError()) {
	case ERROR_FILE_NOT_FOUND:
	case ERROR_PATH_NOT_FOUND:
	case ERROR_INVALID_NAME:
	case ERROR_BAD_PATHNAME:
	case ERROR_BAD_NETPATH:
	case ERROR_INVALID_DRIVE:
		errno = ENOENT;
		break;
	case ERROR_ACCESS_DENIED:
	case ERROR_SHARING_VIOLATION:
	case ERROR_LOCK_VIOLATION:
		errno = EACCES;
		break;
	case ERROR_FILE_EXISTS:
	case ERROR_ALREADY_EXISTS:
		errno = EEXIST;
		break;
	case ERROR_DIRECTORY:
		errno = ENOTDIR;
		break;
	case ERROR_DIR_NOT_EMPTY:
		errno = ENOTEMPTY;
		break;
	case ERROR_NOT_ENOUGH_MEMORY:
	case ERROR_OUTOFMEMORY:
		errno = ENOMEM;
		break;
	case ERROR_DISK_FULL:
		errno = ENOSPC;
		break;
	case ERROR_FILENAME_EXCED_RANGE:
		errno = ENAMETOOLONG;
		break;
	default:
		errno = EIO;
		break;
	}
}

static char *
win32_file_path(const char *path)
{
	char	*translated;

	if (path == NULL) {
		errno = EFAULT;
		return (NULL);
	}
	if ((translated = win32_path_in(path, win32_path_env)) == NULL)
		errno = ENOMEM;
	return (translated);
}

/* The security identifier of the user running tmux; the caller frees it. */
static TOKEN_USER *
win32_file_user(void)
{
	HANDLE		 token;
	TOKEN_USER	*tu = NULL;
	DWORD		 size = 0;

	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
		return (NULL);
	GetTokenInformation(token, TokenUser, NULL, 0, &size);
	if (size != 0 && (tu = malloc(size)) != NULL &&
	    !GetTokenInformation(token, TokenUser, tu, size, &size)) {
		free(tu);
		tu = NULL;
	}
	CloseHandle(token);
	return (tu);
}

/*
 * Who owns a file and whether anybody else is allowed at it. Others are
 * anybody but the owner, the system and administrators, who can get at any
 * file as root can.
 */
static void
win32_file_owner(const char *path, uid_t *uid, int *others)
{
	PSECURITY_DESCRIPTOR	 sd = NULL;
	PSID			 owner = NULL, sid;
	PACL			 dacl = NULL;
	ACCESS_ALLOWED_ACE	*ace;
	TOKEN_USER		*tu;
	BOOL			 member = FALSE;
	u_char			 system[SECURITY_MAX_SID_SIZE];
	u_char			 admins[SECURITY_MAX_SID_SIZE];
	DWORD			 size, i;

	*uid = (uid_t)-1;
	*others = 1;

	if (GetNamedSecurityInfoA(path, SE_FILE_OBJECT,
	    OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION, &owner, NULL,
	    &dacl, NULL, &sd) != ERROR_SUCCESS)
		return;
	size = sizeof system;
	CreateWellKnownSid(WinLocalSystemSid, NULL, system, &size);
	size = sizeof admins;
	CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admins, &size);

	if ((tu = win32_file_user()) == NULL)
		goto out;
	if (EqualSid(owner, admins) &&
	    CheckTokenMembership(NULL, admins, &member) && member) {
		/* What an administrator creates belongs to that group. */
		*uid = getuid();
	} else
		*uid = win32_sid_uid(owner);

	/* No list at all lets everybody in. */
	if (dacl == NULL)
		goto out;
	*others = 0;
	for (i = 0; i < dacl->AceCount; i++) {
		if (!GetAce(dacl, i, (void **)&ace)) {
			*others = 1;
			break;
		}
		switch (ace->Header.AceType) {
		case ACCESS_ALLOWED_ACE_TYPE:
		case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
			break;
		case ACCESS_DENIED_ACE_TYPE:
		case ACCESS_DENIED_CALLBACK_ACE_TYPE:
			continue;
		default:
			/* Something unusual: do not call it private. */
			*others = 1;
			break;
		}
		if (*others)
			break;
		sid = &ace->SidStart;
		if (EqualSid(sid, tu->User.Sid) || EqualSid(sid, system) ||
		    EqualSid(sid, admins))
			continue;
		*others = 1;
		break;
	}

out:
	free(tu);
	LocalFree(sd);
}

static int
win32_file_stat(const char *path, struct win32_stat *sb, int follow)
{
	WIN32_FIND_DATAA	 fd;
	WIN32_FILE_ATTRIBUTE_DATA data;
	HANDLE			 find;
	ULARGE_INTEGER		 u;
	const char		*dot;
	char			*p;
	int			 others;

	memset(sb, 0, sizeof *sb);
	if ((p = win32_file_path(path)) == NULL)
		return (-1);
	if (!GetFileAttributesExA(p, GetFileExInfoStandard, &data)) {
		win32_file_set_error();
		free(p);
		return (-1);
	}

	if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		sb->st_mode = S_IFDIR|0700;
	else {
		sb->st_mode = S_IFREG|0600;
		if ((dot = strrchr(p, '.')) != NULL &&
		    (_stricmp(dot, ".exe") == 0 || _stricmp(dot, ".com") == 0 ||
		    _stricmp(dot, ".bat") == 0 || _stricmp(dot, ".cmd") == 0))
			sb->st_mode |= 0100;
	}
	if (data.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
		sb->st_mode &= ~0200;
	if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
		/*
		 * A socket is a reparse point with a tag of its own. Any
		 * other is a link of some kind (a symbolic link, a
		 * junction), which lstat() must not take for what it
		 * points to.
		 */
		find = FindFirstFileA(p, &fd);
		if (find != INVALID_HANDLE_VALUE) {
			if (fd.dwReserved0 == IO_REPARSE_TAG_AF_UNIX)
				sb->st_mode = S_IFSOCK|0600;
			else if (!follow)
				sb->st_mode = S_IFLNK|0700;
			FindClose(find);
		} else if (!follow)
			sb->st_mode = S_IFLNK|0700;
	}

	win32_file_owner(p, &sb->st_uid, &others);
	sb->st_gid = sb->st_uid;
	if (others)
		sb->st_mode |= (sb->st_mode & 0700) >> 3 |
		    (sb->st_mode & 0700) >> 6;

	u.LowPart = data.nFileSizeLow;
	u.HighPart = data.nFileSizeHigh;
	sb->st_size = u.QuadPart;
	/* 100 ns since 1601 to seconds since 1970. */
	u.LowPart = data.ftLastWriteTime.dwLowDateTime;
	u.HighPart = data.ftLastWriteTime.dwHighDateTime;
	sb->st_mtime = sb->st_ctime = sb->st_atime =
	    (time_t)(u.QuadPart / 10000000ULL - 11644473600ULL);

	free(p);
	return (0);
}

int
win32_stat(const char *path, struct win32_stat *sb)
{
	return (win32_file_stat(path, sb, 1));
}

int
win32_lstat(const char *path, struct win32_stat *sb)
{
	return (win32_file_stat(path, sb, 0));
}

int
win32_fstat(int fd, struct win32_stat *sb)
{
	struct win32_fd	*e = win32_fd_find(fd);

	if (e != NULL && e->path != NULL)
		return (win32_stat(e->path, sb));
	memset(sb, 0, sizeof *sb);
	if (e == NULL) {
		errno = EBADF;
		return (-1);
	}
	sb->st_mode = S_IFSOCK|0600;
	sb->st_uid = sb->st_gid = getuid();
	return (0);
}

int
win32_access(const char *path, int mode)
{
	char	*p;
	DWORD	 attributes;

	if ((p = win32_file_path(path)) == NULL)
		return (-1);
	attributes = GetFileAttributesA(p);
	if (attributes == INVALID_FILE_ATTRIBUTES) {
		win32_file_set_error();
		free(p);
		return (-1);
	}
	free(p);
	if ((mode & W_OK) && (attributes & FILE_ATTRIBUTE_READONLY) &&
	    !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
		errno = EACCES;
		return (-1);
	}
	return (0);
}

int
win32_unlink(const char *path)
{
	char	*p;
	BOOL	 ok;

	if ((p = win32_file_path(path)) == NULL)
		return (-1);
	ok = DeleteFileA(p);
	if (!ok)
		win32_file_set_error();
	free(p);
	return (ok ? 0 : -1);
}

/*
 * Something made for its owner alone (a directory of mode 0700, a file from
 * mkstemp()) is given a list of who may use it that names only the owner,
 * the system and administrators and that it does not inherit from the
 * directory above. What a directory holds gets the same list. The result is
 * to be freed with LocalFree(). If it cannot be made the caller fails: what
 * was to be private is not made with whatever its directory would give it.
 */
static PSECURITY_DESCRIPTOR
win32_file_private(int directory)
{
	PSECURITY_DESCRIPTOR	 sd = NULL;
	TOKEN_USER		*tu;
	const char		*inherit = directory ? "OICI" : "";
	char			*sid = NULL, *sddl = NULL;

	if ((tu = win32_file_user()) == NULL)
		return (NULL);
	if (!ConvertSidToStringSidA(tu->User.Sid, &sid) ||
	    asprintf(&sddl, "O:%sD:P(A;%s;FA;;;%s)(A;%s;FA;;;SY)(A;%s;FA;;;BA)",
	    sid, inherit, sid, inherit, inherit) == -1 ||
	    !ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl,
	    SDDL_REVISION_1, &sd, NULL))
		sd = NULL;
	if (sid != NULL)
		LocalFree(sid);
	free(sddl);
	free(tu);
	return (sd);
}

int
win32_mkdir(const char *path, mode_t mode)
{
	SECURITY_ATTRIBUTES	 sa, *sap = NULL;
	PSECURITY_DESCRIPTOR	 sd = NULL;
	char			*p;
	BOOL			 ok;

	if ((p = win32_file_path(path)) == NULL)
		return (-1);

	if ((mode & 077) == 0) {
		if ((sd = win32_file_private(1)) == NULL) {
			free(p);
			errno = EACCES;
			return (-1);
		}
		memset(&sa, 0, sizeof sa);
		sa.nLength = sizeof sa;
		sa.lpSecurityDescriptor = sd;
		sap = &sa;
	}

	ok = CreateDirectoryA(p, sap);
	if (!ok)
		win32_file_set_error();

	if (sd != NULL)
		LocalFree(sd);
	free(p);
	return (ok ? 0 : -1);
}

int
win32_chdir(const char *path)
{
	char	*p;
	BOOL	 ok;

	if ((p = win32_file_path(path)) == NULL)
		return (-1);
	ok = SetCurrentDirectoryA(p);
	if (!ok)
		win32_file_set_error();
	free(p);
	return (ok ? 0 : -1);
}

char *
win32_getcwd(char *buf, size_t len)
{
	DWORD	n;

	n = GetCurrentDirectoryA(len > INT_MAX ? INT_MAX : (DWORD)len, buf);
	if (n == 0) {
		win32_file_set_error();
		return (NULL);
	}
	if (n >= len) {
		errno = ERANGE;
		return (NULL);
	}
	win32_path_out(buf);
	return (buf);
}

int
win32_chmod(__unused const char *path, __unused mode_t mode)
{
	/*
	 * tmux marks its socket executable while a client is attached, for
	 * people to see with ls. There is nothing like it here.
	 */
	return (0);
}

mode_t
win32_umask(mode_t mask)
{
	static mode_t	current = 022;
	mode_t		old = current;

	current = mask;
	return (old);
}

char *
win32_realpath(const char *path, char *resolved)
{
	char	*p, full[PATH_MAX], *out;
	DWORD	 n;
	size_t	 len;

	if ((p = win32_file_path(path)) == NULL)
		return (NULL);
	n = GetFullPathNameA(p, sizeof full, full, NULL);
	free(p);
	if (n == 0) {
		win32_file_set_error();
		return (NULL);
	}
	if (n >= sizeof full) {
		errno = ENAMETOOLONG;
		return (NULL);
	}
	if (GetFileAttributesA(full) == INVALID_FILE_ATTRIBUTES) {
		win32_file_set_error();
		return (NULL);
	}
	win32_path_out(full);

	/* No slash at the end, except after a drive: "C:/". */
	len = strlen(full);
	while (len > 3 && full[len - 1] == '/')
		full[--len] = '\0';

	if ((out = resolved) == NULL && (out = malloc(PATH_MAX)) == NULL)
		return (NULL);
	strlcpy(out, full, PATH_MAX);
	return (out);
}

FILE *
win32_fopen(const char *path, const char *mode)
{
	char	*p;
	FILE	*f;

	if ((p = win32_file_path(path)) == NULL)
		return (NULL);
	f = fopen(p, mode);
	free(p);
	return (f);
}

/*
 * mkstemp() gives a C runtime descriptor, since what tmux does with it is
 * fdopen(). The name is changed in place and stays in the form it was given
 * in, which may be /tmp.
 */
int
win32_mkstemp(char *template)
{
	static const char	 letters[] =
	    "abcdefghijklmnopqrstuvwxyz0123456789";
	char			*p, *x, *end = template + strlen(template);
	SECURITY_ATTRIBUTES	 sa;
	HANDLE			 h;
	u_int			 value, tries;
	int			 fd = -1, spare;

	for (x = end; x > template && x[-1] == 'X'; x--)
		;
	if (end - x < 6) {
		errno = EINVAL;
		return (-1);
	}

	/* As mode 0600 would be: for the owner alone. */
	memset(&sa, 0, sizeof sa);
	sa.nLength = sizeof sa;
	if ((sa.lpSecurityDescriptor = win32_file_private(0)) == NULL) {
		errno = EACCES;
		return (-1);
	}

	for (tries = 0; tries < 100; tries++) {
		for (p = x; p < end; p++) {
			if (rand_s(&value) != 0) {
				errno = EIO;
				goto out;
			}
			*p = letters[value % (sizeof letters - 1)];
		}
		if ((p = win32_file_path(template)) == NULL)
			goto out;
		h = CreateFileA(p, GENERIC_READ|GENERIC_WRITE,
		    FILE_SHARE_READ|FILE_SHARE_WRITE, &sa, CREATE_NEW,
		    FILE_ATTRIBUTE_NORMAL, NULL);
		if (h == INVALID_HANDLE_VALUE) {
			win32_file_set_error();
			free(p);
			if (errno == EEXIST)
				continue;
			goto out;
		}
		if ((fd = _open_osfhandle((intptr_t)h, _O_RDWR|_O_BINARY)) ==
		    -1) {
			CloseHandle(h);
			DeleteFileA(p);
			free(p);
			goto out;
		}
		free(p);
		/* It must not be mistaken for a socket with that number. */
		while (win32_fd_find(fd) != NULL) {
			spare = fd;
			fd = _dup(spare);
			_close(spare);
			if (fd == -1)
				goto out;
		}
		goto out;
	}
	errno = EEXIST;
out:
	if (sa.lpSecurityDescriptor != NULL)
		LocalFree(sa.lpSecurityDescriptor);
	return (fd);
}

/*
 * open(). The result is a socket with a thread copying from or to the file,
 * so that it can be waited on like any other descriptor.
 */
int
win32_open(const char *path, int flags, ...)
{
	struct win32_fd	*e;
	HANDLE		 h;
	DWORD		 access, disposition;
	char		*p;

	switch (flags & (O_RDONLY|O_WRONLY|O_RDWR)) {
	case O_RDONLY:
		access = GENERIC_READ;
		break;
	case O_WRONLY:
		access = (flags & O_APPEND) ? FILE_APPEND_DATA : GENERIC_WRITE;
		break;
	default:
		/* One thread reads or one writes, not both. */
		errno = EINVAL;
		return (-1);
	}
	switch (flags & (O_CREAT|O_EXCL|O_TRUNC)) {
	case O_CREAT|O_EXCL:
	case O_CREAT|O_EXCL|O_TRUNC:
		disposition = CREATE_NEW;
		break;
	case O_CREAT|O_TRUNC:
		disposition = CREATE_ALWAYS;
		break;
	case O_CREAT:
		disposition = OPEN_ALWAYS;
		break;
	case O_TRUNC:
	case O_TRUNC|O_EXCL:
		disposition = TRUNCATE_EXISTING;
		break;
	default:
		disposition = OPEN_EXISTING;
		break;
	}

	if ((p = win32_file_path(path)) == NULL)
		return (-1);
	h = CreateFileA(p, access,
	    FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE, NULL,
	    disposition, FILE_ATTRIBUTE_NORMAL, NULL);
	if (h == INVALID_HANDLE_VALUE) {
		win32_file_set_error();
		free(p);
		return (-1);
	}

	if (access == GENERIC_READ)
		e = win32_bridge_open(h, INVALID_HANDLE_VALUE, 0);
	else
		e = win32_bridge_open(INVALID_HANDLE_VALUE, h, 0);
	if (e == NULL) {
		free(p);
		errno = EMFILE;
		return (-1);
	}
	e->path = p;
	return ((int)e->s);
}

/*
 * flock(). The lock on a file is a second file beside it which only one
 * handle at a time can have open, and which goes when that handle is
 * closed or its holder exits. Unlike a Windows file lock, the handle can be
 * given to another process, which is what tmux relies on: the client takes
 * the lock and the server it starts lets go of it once the socket is there.
 * It is in tmux's own directory, where nobody else can get in the way.
 */
int
win32_flock(int fd, int operation)
{
	struct win32_fd	*e = win32_fd_find(fd);
	char		 name[PATH_MAX];
	HANDLE		 h;
	DWORD		 error;
	u_int		 denied = 0;

	if (e == NULL || e->path == NULL) {
		errno = EBADF;
		return (-1);
	}
	if (operation & LOCK_UN) {
		if (e->lock != NULL)
			CloseHandle(e->lock);
		if (win32_file_last_lock == e->lock)
			win32_file_last_lock = NULL;
		e->lock = NULL;
		return (0);
	}
	if (e->lock != NULL)
		return (0);

	/* The server takes over the lock of the client which started it. */
	if (win32_server_child) {
		e->lock = win32_file_inherited_lock;
		win32_file_inherited_lock = NULL;
		return (0);
	}

	if ((size_t)snprintf(name, sizeof name, "%s.held", e->path) >=
	    sizeof name) {
		errno = ENAMETOOLONG;
		return (-1);
	}
	for (;;) {
		h = CreateFileA(name, GENERIC_READ|GENERIC_WRITE|DELETE, 0,
		    NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL|
		    FILE_FLAG_DELETE_ON_CLOSE, NULL);
		if (h != INVALID_HANDLE_VALUE)
			break;
		error = GetLastError();
		/*
		 * Held by somebody; or just let go of, when for a moment it
		 * is being deleted and cannot be opened.
		 */
		if (error != ERROR_SHARING_VIOLATION &&
		    (error != ERROR_ACCESS_DENIED || ++denied > 100)) {
			win32_file_set_error();
			return (-1);
		}
		if (operation & LOCK_NB) {
			errno = EAGAIN;
			return (-1);
		}
		Sleep(10);
	}
	e->lock = win32_file_last_lock = h;
	return (0);
}

/* The lock this process holds, to hand to the server it starts. */
HANDLE
win32_file_lock_handle(void)
{
	return (win32_file_last_lock);
}

/* The lock this process, a server, was handed by the client. */
void
win32_file_lock_inherit(HANDLE h)
{
	win32_file_inherited_lock = h;
}
