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

#ifndef WIN_TEST_H
#define WIN_TEST_H

/*
 * Shared by the tests of the Windows layer that run on Windows. They use
 * the layer as tmux does, through the POSIX names, and reach Windows itself
 * only to start a second copy of the test where two processes are needed.
 */

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "compat.h"

#ifndef nitems
#define nitems(_a) (sizeof((_a)) / sizeof((_a)[0]))
#endif

static int	 test_failed;
static int	 test_count;
static char	*test_self;

#define CHECK(cond, ...) do {						\
	int	ok_ = (cond);						\
	char	message_[2048];						\
									\
	/* The message may use errno, which printing changes. */	\
	snprintf(message_, sizeof message_, __VA_ARGS__);		\
	test_count++;							\
	if (ok_)							\
		printf("PASS %s\n", message_);				\
	else {								\
		printf("FAIL %s:%d %s\n", __FILE__, __LINE__,		\
		    message_);						\
		test_failed++;						\
	}								\
	fflush(stdout);							\
} while (0)
#define NOTE(...) do {							\
	printf("NOTE ");						\
	printf(__VA_ARGS__);						\
	printf("\n");							\
	fflush(stdout);							\
} while (0)

static __unused int
test_done(void)
{
	printf("%s: %d checks, %d failed\n", test_failed ? "FAILED" : "OK",
	    test_count, test_failed);
	fflush(stdout);
	return (test_failed != 0);
}

/*
 * A directory of this test's own under the temporary directory. Process
 * IDs come round again quickly, so the time is part of the name.
 */
static __unused const char *
test_dir(const char *name)
{
	static char	dir[PATH_MAX];

	snprintf(dir, sizeof dir, "/tmp/tmux-%s-%lu-%lx", name,
	    (unsigned long)GetCurrentProcessId(),
	    (unsigned long)GetTickCount());
	return (dir);
}

/*
 * Start this program again with the given arguments. Its standard output
 * goes to the handle given, or to ours. Returns the process handle.
 */
static __unused HANDLE
test_start(HANDLE out, HANDLE in, const char *fmt, ...)
{
	STARTUPINFOA		si;
	PROCESS_INFORMATION	pi;
	char			args[1024], cmd[2048];
	va_list			ap;

	va_start(ap, fmt);
	vsnprintf(args, sizeof args, fmt, ap);
	va_end(ap);
	snprintf(cmd, sizeof cmd, "\"%s\" %s", test_self, args);

	memset(&si, 0, sizeof si);
	si.cb = sizeof si;
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdInput = in != NULL ? in : GetStdHandle(STD_INPUT_HANDLE);
	si.hStdOutput = out != NULL ? out : GetStdHandle(STD_OUTPUT_HANDLE);
	si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
	if (out != NULL)
		SetHandleInformation(out, HANDLE_FLAG_INHERIT,
		    HANDLE_FLAG_INHERIT);
	if (in != NULL)
		SetHandleInformation(in, HANDLE_FLAG_INHERIT,
		    HANDLE_FLAG_INHERIT);
	if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si,
	    &pi)) {
		printf("FAIL cannot start %s: %lu\n", cmd, GetLastError());
		fflush(stdout);
		test_failed++;
		return (NULL);
	}
	CloseHandle(pi.hThread);
	return (pi.hProcess);
}

/* Wait for a process started by test_start(); its exit code, or -1. */
static __unused int
test_wait(HANDLE process, DWORD ms)
{
	DWORD	code = (DWORD)-1;

	if (process == NULL)
		return (-1);
	if (WaitForSingleObject(process, ms) != WAIT_OBJECT_0) {
		TerminateProcess(process, 99);
		CloseHandle(process);
		return (-1);
	}
	GetExitCodeProcess(process, &code);
	CloseHandle(process);
	return ((int)code);
}

/* Read up to len bytes from a descriptor, waiting ms for each piece. */
static __unused ssize_t
test_read_all(int fd, char *buf, size_t len, int ms)
{
	struct pollfd	pfd;
	size_t		have = 0;
	ssize_t		n;

	while (have < len) {
		pfd.fd = fd;
		pfd.events = POLLIN;
		if (poll(&pfd, 1, ms) <= 0)
			break;
		n = read(fd, buf + have, len - have);
		if (n <= 0)
			break;
		have += n;
	}
	return (have);
}

#endif /* WIN_TEST_H */
