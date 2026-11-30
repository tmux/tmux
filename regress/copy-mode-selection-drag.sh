#!/bin/sh

# Dragging from a selected word or line should extend it in whole units.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	$TMUX2 kill-server >/dev/null 2>&1
	$TMUX kill-server >/dev/null 2>&1
}
trap cleanup 0
trap 'exit 1' 1 2 3 15

drag()
{
	seq=$(printf '\033[<0;%s;%sM\033[<32;%s;%sM\033[<0;%s;%sm' \
	    "$1" "$2" "$3" "$4" "$3" "$4")
	$TMUX2 send-keys -l "$seq"
}

expect_selection()
{
	wait_for_output "$1" $TMUX show-buffer || {
		echo "$mode: expected [$1], got [$($TMUX show-buffer)]" >&2
		exit 1
	}
}

$TMUX new-session -d -x40 -y8 \
	'printf "header\nalpha beta gamma\ndelta epsilon\n"; exec sleep 100' ||
	exit 1
$TMUX set -g status off \; set -g mouse on \; set -g window-size manual \; \
	set -gw copy-mode-line-numbers off || exit 1
$TMUX2 new-session -d -x40 -y8 "$TMUX attach" || exit 1
wait_for_clients 1 $TMUX || exit 1
wait_for_text 'delta epsilon' $TMUX2 capture-pane -p || exit 1

for mode in emacs vi; do
	$TMUX set -gw mode-keys "$mode" || exit 1
	table=copy-mode
	[ "$mode" = vi ] && table=copy-mode-vi

	# Keep the selection on release and treat consecutive drags separately.
	$TMUX bind -T "$table" DoubleClick1Pane select-pane \; \
	    bind -T "$table" TripleClick1Pane select-pane \; \
	    bind -T "$table" MouseDragEnd1Pane \
	    send -X copy-selection-no-clear -C || exit 1

	# Select beta, then drag from its middle into gamma.
	$TMUX copy-mode \; send -X history-top \; send -X cursor-down \; \
	    send -N7 -X cursor-right \; send -X select-word || exit 1
	drag 8 2 14 2 || exit 1
	expect_selection 'beta gamma'

	# The selection survives mouse-up. Drag from beta in the other direction.
	drag 7 2 3 2 || exit 1
	expect_selection 'alpha beta'

	# A drag outside the selection starts a new character selection.
	drag 1 3 3 3 || exit 1
	if [ "$mode" = emacs ]; then
		expect_selection de
	else
		expect_selection del
	fi

	# Drag from the selected line into the middle of the next line.
	$TMUX send -X history-top \; send -X cursor-down \; \
	    send -X select-line || exit 1
	drag 8 2 4 3 || exit 1
	expect_selection 'alpha beta gamma
delta epsilon'
	$TMUX send -X cancel || exit 1
done

exit 0
