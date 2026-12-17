#!/bin/sh

. ./regress-common.inc

# Lines are allocated in multiples of 16 cells, up to the width of the pane,
# so short lines in a wide pane do not take a large part of the width.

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

for n in 3 16 17 40 190 199 200; do
	printf "%${n}s\n" '' | tr ' ' x
done >$TMPDIR/lines

$TMUX new -d -x200 -y10 "cat $TMPDIR/lines; printf done; cat" || exit 1
wait_for_text done $TMUX capture-pane -p || exit 1

# Used and allocated cells of the first seven lines.
$TMUX capture-pane -pR | awk '$1 == "L" && n < 7 {
	for (i = 1; i <= NF; i++)
		if ($i ~ /^[0-9]+\/[0-9]+$/)
			print $i
	n++
}' | tr '\n' ' ' >$TMPDIR/got
printf '3/16 16/16 17/32 40/48 190/192 199/200 200/200 ' >$TMPDIR/want
if ! cmp -s $TMPDIR/got $TMPDIR/want; then
	echo "got: $(cat $TMPDIR/got)" >&2
	echo "want: $(cat $TMPDIR/want)" >&2
	exit 1
fi

exit 0
