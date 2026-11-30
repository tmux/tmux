#!/bin/sh

. ./regress-common.inc

# Moving items must keep the client looking at the chooser, including when
# the chooser's own pane or window moves and its old session disappears.
PATH=/bin:/usr/bin
TERM=screen
[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMP=$(test_tmpdir) || exit 1
TMUX_TMPDIR="$TMP"
export TMUX_TMPDIR
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	stop_server $TMUX || exit 1
	stop_server $TMUX2 || exit 1
	rm -rf "$TMP"
}
trap cleanup EXIT

fail()
{
	echo "$case: $1" >&2
	exit 1
}

capture()
{
	$TMUX2 capture-pane -p -t out:0
}

keys()
{
	$TMUX send-keys -t "$host" "$@" || fail "send-keys failed"
}

# Locate the row by stable ID instead of relying on changing indexes.
select_row()
{
	wait_for_text "MOVE $1 END" capture || fail "missing row $1"
	row=$(capture | awk -v text="MOVE $1 END" \
	    'BEGIN {n = 0} /MOVE / {if (index($0, text)) {print n; exit} n++}')
	keys Home
	[ "$row" -eq 0 ] || keys -N "$row" Down
}

# Check the actual client view, not only the mode flag on a hidden pane.
check_view()
{
	wait_for_output "$1 $2 $host tree-mode" $TMUX list-clients \
	    -F '#{session_id} #{window_id} #{pane_id} #{pane_mode}' ||
	    fail "client is no longer looking at choose-tree"
	wait_for_output "$geometry" $TMUX display -p -t "$host" \
	    '#{pane_width}x#{pane_height}' || fail "chooser view was resized"
	wait_for_text MOVE capture || fail "chooser is not visible"
}

format='MOVE #{?pane_format,P#{pane_id},'
format=$format'#{?window_format,W#{window_id},S#{session_id}}} END'
for case in pane window last-pane last-window bulk incoming within failure; do
	stop_server $TMUX || exit 1
	stop_server $TMUX2 || exit 1
	$TMUX new -d -s main -x 100 -y 60 cat || exit 1
	$TMUX new -d -s target -x 100 -y 60 cat || exit 1
	host=$($TMUX display -p -t main:0 '#{pane_id}')
	src_sid=$($TMUX display -p -t "$host" '#{session_id}')
	src_wid=$($TMUX display -p -t "$host" '#{window_id}')
	dst_sid=$($TMUX display -p -t target:0 '#{session_id}')
	dst_wid=$($TMUX display -p -t target:0 '#{window_id}')
	dst_pane=$($TMUX display -p -t target:0 '#{pane_id}')
	case "$case" in
	pane|within|bulk)
		$TMUX splitw -d -t "$host" cat || exit 1
		;;
	window)
		$TMUX neww -d -t main: -n keep cat || exit 1
		;;
	failure)
		$TMUX resize-window -t "$dst_wid" -x 1 -y 1 || exit 1
		;;
	esac
	if [ "$case" = pane ]; then
		$TMUX neww -d -t main: -n destination cat || exit 1
		dst_sid=$src_sid
		dst_wid=$($TMUX display -p -t main:destination '#{window_id}')
	fi
	$TMUX2 new -d -s out -x 100 -y 60 "$TMUX attach -t main" || exit 1
	wait_for_clients 1 $TMUX || fail "client did not attach"
	$TMUX choose-tree -t "$host" -ZN -O index -K '' -F "$format" || exit 1
	wait_for_text MOVE capture || fail "chooser did not open"
	geometry=$($TMUX display -p -t "$host" \
	    '#{pane_width}x#{pane_height}')

	case "$case" in
	window|last-window)
		select_row "W$src_wid"
		keys t
		select_row "S$dst_sid"
		keys p
		wait_for_output "$dst_sid" $TMUX display -p -t "$host" \
		    '#{session_id}' || fail "chooser window did not move"
		check_view "$dst_sid" "$src_wid"
		;;
	incoming)
		select_row "P$dst_pane"
		keys t
		select_row "W$src_wid"
		keys p
		wait_for_output "$src_wid" $TMUX display -p -t "$dst_pane" \
		    '#{window_id}' || fail "incoming pane did not move"
		check_view "$src_sid" "$src_wid"
		;;
	within)
		other=$($TMUX list-panes -t "$src_wid" -F '#{pane_id}' |
		    tail -1)
		select_row "P$host"
		keys t
		select_row "P$other"
		keys p
		check_view "$src_sid" "$src_wid"
		;;
	failure)
		select_row "P$host"
		keys t
		select_row "W$dst_wid"
		keys p
		wait_for_text 'no space' capture || fail "missing move error"
		check_view "$src_sid" "$src_wid"
		keys :
		wait_for_text '(1 tagged)' capture ||
		    fail "failed move lost its tag"
		keys Escape T
		;;
	*)
		if [ "$case" = bulk ]; then
			other=$($TMUX list-panes -t "$src_wid" -F '#{pane_id}' |
			    tail -1)
			select_row "P$other"
			keys t
		fi
		select_row "P$host"
		keys t
		select_row "W$dst_wid"
		keys p
		wait_for_output "$dst_wid" $TMUX display -p -t "$host" \
		    '#{window_id}' || fail "chooser pane did not move"
		check_view "$dst_sid" "$dst_wid"
		if [ "$case" = bulk ]; then
			wait_for_output "$dst_wid" $TMUX display -p \
			    -t "$other" '#{window_id}' ||
			    fail "second pane did not move"
		fi
		;;
	esac

	# Success clears tags and leaves the chooser usable for another action.
	keys :
	wait_for_text '(current)' capture || fail "move did not clear tags"
	keys Escape q
	wait_for_output 0 $TMUX display -p -t "$host" '#{pane_in_mode}' ||
	    fail "chooser could not be exited normally"
done

exit 0
