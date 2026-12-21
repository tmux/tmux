#!/bin/sh

. ./regress-common.inc

# Lines in the history are compacted when no more lines have been added for a
# while: cleared cells at the end of a line are dropped unless they have a
# background colour, and wrapped lines are left alone.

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

{
	printf 'abc\n'
	printf '\033[41mred\033[K\033[0m\n'
	printf '%050d\n' 0
	printf 'xyz\n'
	printf '1\n2\n3\n'
} >$TMPDIR/lines

$TMUX new -d -x40 -y3 "cat $TMPDIR/lines; printf done; cat" || exit 1
wait_for_text done $TMUX capture-pane -p || exit 1

# Used and allocated cells of each line in the history.
sizes()
{
	$TMUX capture-pane -pR -S - | awk '$1 == "L" && $3 == "(-)" {
		for (i = 1; i <= NF; i++)
			if ($i ~ /^[0-9]+\/[0-9]+$/)
				print $i
	}' | tr '\n' ' '
}
compacted()
{
	[ "$(sizes)" = "$1" ]
}

want='3/3 3/40 40/40 10/10 3/3 1/1 '
if ! wait_until compacted "$want"; then
	echo "got: $(sizes)" >&2
	echo "want: $want" >&2
	exit 1
fi

exit 0
