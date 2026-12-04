#!/bin/sh

. ./regress-common.inc

# A session with a set-hook -B monitor in its own options is freed when it is
# killed. The monitor holds a reference to the session and the session options
# are only freed with the session, so the monitor must be freed when the
# session is destroyed.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)

TMPDIR=$(test_tmpdir) || exit 1
TMUX="$TEST_TMUX -S$TMPDIR/tmux.sock -f/dev/null"

cleanup()
{
	stop_server $TMUX || exit 1
	rm -rf "$TMPDIR"
}
trap cleanup 0 1 15

cd $TMPDIR || exit 1
$TMUX -v new-session -d -s keep || exit 1
log=$(echo $TMPDIR/tmux-server-*.log)

# A session without a monitor, as a control.
$TMUX new-session -d -s plain || exit 1
$TMUX kill-session -t plain || exit 1
wait_until grep -q 'session plain freed' $log || exit 1

# Session, window and pane scoped monitors on a session which is killed.
$TMUX new-session -d -s gone || exit 1
$TMUX set-hook -t gone -B '@s::#{session_windows}' 'display-message s' || exit 1
$TMUX set-hook -w -t gone -B '@w::#{window_panes}' 'display-message w' || \
	exit 1
$TMUX set-hook -p -t gone -B '@p::#{pane_id}' 'display-message p' || exit 1
$TMUX kill-session -t gone || exit 1
wait_until grep -q 'session gone freed' $log || exit 1

$TMUX has-session -t keep || exit 1
exit 0
