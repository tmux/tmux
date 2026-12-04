#!/bin/sh

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMP=$(test_tmpdir) || exit 1
trap 'rm -rf "$TMP"' EXIT

# Link the decoder from the configured build. Give tmux's own main a
# different name so the test can call the decoder without starting a server.
cat >"$TMP/test.c" <<'END'
#include "tmux.h"

int
main(void)
{
	char	storage = 'x', **argv = NULL;

	/* The empty slice has a real preceding byte that must be preserved. */
	if (cmd_unpack_argv(&storage + 1, 0, 1, &argv) != -1 ||
	    storage != 'x' || argv != NULL)
		return (1);
	return (cmd_unpack_argv(&storage + 1, 0, 0, &argv) != 0);
}
END

cd "$(dirname "$TEST_TMUX")" || exit 1
make -f Makefile -f - TESTDIR="$TMP" check-command-argv <<'END'
check-command-argv: $(tmux_OBJECTS) $(LDADD)
	$(COMPILE) -Dmain=tmux_program_main -c $(srcdir)/tmux.c -o $(TESTDIR)/main.o
	$(COMPILE) $(TESTDIR)/test.c $(TESTDIR)/main.o $(filter-out tmux.o,$(tmux_OBJECTS)) $(LDADD) $(LDFLAGS) $(LIBS) -o $(TESTDIR)/test
	$(TESTDIR)/test
END
