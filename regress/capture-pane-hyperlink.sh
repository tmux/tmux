#!/bin/sh

. ./regress-common.inc

# capture-pane -e for OSC 8 hyperlink

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMP=$(mktemp)
TMP2=$(mktemp)
trap "rm -f $TMP $TMP2" 0 1 15
$TMUX kill-server 2>/dev/null

do_test() {
  pid=$($TMUX -f/dev/null new -dP -F '#{pid}' "
  printf '$1'
  $TMUX capturep -peS0 -E1 >$TMP") || exit 1
  printf "$2\n" > $TMP2
  wait_for_exit "$pid" || exit 1
  cmp $TMP $TMP2 || exit 1
  return 0
}

do_test '\033]8;id=1;https://github.com\033\\test1\033]8;;\033\\\n' '\033]8;id=1;https://github.com\033\\test1\033]8;;\033\\\n' || exit 1
do_test '\033]8;;https://github.com/tmux/tmux\033\\test1\033]8;;\033\\\n' '\033]8;;https://github.com/tmux/tmux\033\\test1\033]8;;\033\\\n' || exit 1

# A URI longer than an OAuth authorization URL is kept, one past the limit is
# dropped (the pane then has no hyperlink at all).
link_sequence() {
  printf '\\033]8;%s;%s\\033\\\\%s\\033]8;;\\033\\\\\\n' "${3:+id=$3}" "$1" "$2"
}
LONG_URI=https://example.com/?$(head -c 1500 /dev/zero | tr '\0' a)
do_test "$(link_sequence "$LONG_URI" test2)" \
    "$(link_sequence "$LONG_URI" test2)" || exit 1
HUGE_URI=https://example.com/?$(head -c 5000 /dev/zero | tr '\0' a)
do_test "$(link_sequence "$HUGE_URI" test3)" 'test3\n' || exit 1

# A single cell can have both a maximum-length ID and URI.
MAX_ID=$(head -c 4096 /dev/zero | tr '\0' i)
MAX_URI=$(head -c 4096 /dev/zero | tr '\0' u)
LINK=$(link_sequence "$MAX_URI" X "$MAX_ID")
do_test "$LINK" "$LINK" || exit 1

# Reject IDs over the limit, even if only escaping makes them too long.
do_test "$(link_sequence https://example.com test4 "${MAX_ID}i")" \
    'test4\n' || exit 1
do_test "$(link_sequence https://example.com test5 "${MAX_ID%i}\177")" \
    'test5\n' || exit 1

# A link wrapped onto the next line is opened again there.
A=$(head -c 80 /dev/zero | tr '\0' a)
B=$(link_sequence https://github.com bbbbb)
do_test "$(link_sequence https://github.com ${A}bbbbb)" \
    "$(link_sequence https://github.com $A)${B%\\n}" || exit 1

$TMUX has 2>/dev/null && exit 1

exit 0
