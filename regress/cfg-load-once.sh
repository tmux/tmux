#!/bin/sh

. ./regress-common.inc

# the configuration is loaded once if the client that started it is lost, and
# the next client still waits for it to finish

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)

TMPDIR=$(test_tmpdir) || exit 1
TMUX="$TEST_TMUX -S$TMPDIR/tmux.sock"
OUTER="$TEST_TMUX -S$TMPDIR/outer.sock -f/dev/null"

cleanup()
{
	touch $TMPDIR/go
	stop_server $OUTER || exit 1
	stop_server $TMUX || exit 1
	rm -rf "$TMPDIR"
}
trap cleanup 0 1 15

# Hold the configuration until the go file exists.
cat <<EOF >$TMPDIR/conf
set -ga @runs x
new-session -d -s keep
run-shell 'touch $TMPDIR/started; while [ ! -f $TMPDIR/go ]; do sleep 0.1; done'
set -g @late 1
EOF

# The server holds the control client's output open until it sees the loss.
mkfifo $TMPDIR/control || exit 1
cat <$TMPDIR/control >/dev/null &
reader=$!
$TMUX -C -f$TMPDIR/conf new-session -d -s first </dev/null >$TMPDIR/control &
pid=$!
wait_until test -f $TMPDIR/started || exit 1
kill $pid || exit 1
wait $pid
wait_for_exit $reader && wait $reader || exit 1

# The -CC opening sequence acknowledges the second client before its
# command runs. Record what the command sees when startup releases it.
$OUTER new-session -d \
    "read start; exec $TMUX -CC set -gF @seen '#{@runs} #{@late}'" || exit 1
$OUTER pipe-pane -O "cat >$TMPDIR/out" || exit 1
$OUTER send-keys Enter || exit 1
wait_until grep -Fq "$(printf '\033P1000p')" $TMPDIR/out || exit 1
touch $TMPDIR/go
wait_for_output "x 1" $TMUX show -gqv @seen || exit 1

exit 0
