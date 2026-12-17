#!/bin/sh

. ./regress-common.inc

# capture-pane -N without -T gives every line at the full width of the pane,
# whatever its length, and changes back to the default style before the
# trailing spaces. -N -T gives only the cells that have been used.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMPDIR=$(test_tmpdir) || exit 1
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"

cleanup()
{
	stop_server $TMUX || exit 1
	rm -rf "$TMPDIR"
}
trap cleanup 0 1 15

printf 'abcde\n12345678901\n123456789012345678901\nthree   \n' >$TMPDIR/lines
printf 'x\033[41m \033[m\n' >>$TMPDIR/lines

$TMUX new -d -x40 -y10 "cat $TMPDIR/lines; printf done; cat" || exit 1
wait_for_text done $TMUX capture-pane -p || exit 1

fail()
{
	echo "$*" >&2
	exit 1
}

# Every line is the full width with -N, whatever its length.
$TMUX capture-pane -pN -S0 -E4 >$TMPDIR/N || exit 1
awk 'length($0) != 40 { print NR ": " length($0); bad = 1 } END { exit bad }' \
    $TMPDIR/N || fail "-N lines not 40 columns"

# With -N -T only the used cells, including spaces that were written.
$TMUX capture-pane -pNT -S0 -E4 >$TMPDIR/NT || exit 1
printf 'abcde\n12345678901\n123456789012345678901\nthree   \nx \n' |
    cmp - $TMPDIR/NT || fail "-N -T output wrong"

# With -e the style changes back to default before the padding, and a
# written space with a background colour is kept.
$TMUX capture-pane -peN -S4 -E4 >$TMPDIR/eN || exit 1
printf 'x\033[41m \033[49m%38s\n' '' | cmp - $TMPDIR/eN ||
    fail "-e -N output wrong"

# Without -N, trailing spaces are still trimmed.
$TMUX capture-pane -p -S0 -E4 >$TMPDIR/p || exit 1
printf 'abcde\n12345678901\n123456789012345678901\nthree\nx\n' |
    cmp - $TMPDIR/p || fail "output without -N wrong"
$TMUX capture-pane -pe -S4 -E4 >$TMPDIR/e || exit 1
printf 'x\033[41m \033[49m\n' | cmp - $TMPDIR/e || fail "-e output wrong"

exit 0
