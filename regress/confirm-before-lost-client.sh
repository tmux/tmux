#!/bin/sh

. ./regress-common.inc

# A client lost while its blocking confirm-before prompt is open is freed, and
# the command it would have confirmed does not run.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMP=$(test_tmpdir) || exit 1
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	stop_server $TMUX2 || exit 1
	stop_server $TMUX || exit 1
	rm -rf "$TMP"
}
trap cleanup EXIT

fail()
{
	echo "$1" >&2
	exit 1
}

client_freed()
{
	awk -v pid="$1" '
	    $4 == "IDENTIFY_CLIENTPID" && $5 == pid { address = $3 }
	    address != "" && $2 == "free" && $3 == "client" &&
	    $4 == address && $5 == "(0" { freed = 1 }
	    END { exit !freed }
	' "$TMP"/tmux-server-*.log
}

confirm_done()
{
	! kill -0 "$cpid" 2>/dev/null
}

cd "$TMP" || exit 1
$TMUX -vv new-session -d -s inner -x80 -y24 cat || exit 1
$TMUX bind -n F6 confirm-before -p CONFIRM 'set -g @confirmed 1' || exit 1

# The prompt must belong to the client that is lost, so press F6 on it.
$TMUX2 new-session -d -s outer -x80 -y24 "$TMUX attach -t inner" || exit 1
wait_for_clients 1 $TMUX || fail "inner client did not attach"
pid=$($TMUX list-clients -F '#{client_pid}')
$TMUX2 send-keys -t outer F6 || exit 1
wait_for_text CONFIRM $TMUX2 capture-pane -p -t outer ||
    fail "prompt was not shown"

kill -HUP "$pid" || fail "kill failed"
wait_until client_freed "$pid" || fail "lost client was not freed"
[ -z "$($TMUX show -gqv @confirmed)" ] || fail "confirmed command ran"

# A confirm-before run from the command line on a client's prompt exits with 1
# if that client detaches without confirming.
$TMUX2 new-session -d -s outer2 -x80 -y24 "$TMUX attach -t inner" || exit 1
wait_for_clients 1 $TMUX || fail "inner client did not attach"
name=$($TMUX list-clients -F '#{client_name}')
$TMUX confirm-before -p CONFIRM -t"$name" 'set -g @confirmed 1' &
cpid=$!
wait_for_text CONFIRM $TMUX2 capture-pane -p -t outer2 ||
    fail "prompt was not shown"
$TMUX detach-client -t"$name" || fail "detach failed"
if ! wait_until confirm_done; then
	kill "$cpid"
	fail "confirm-before did not finish"
fi
wait "$cpid"
[ $? -eq 1 ] || fail "confirm-before did not exit with 1"
[ -z "$($TMUX show -gqv @confirmed)" ] || fail "confirmed command ran"

exit 0
