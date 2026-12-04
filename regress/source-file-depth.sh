#!/bin/sh

. ./regress-common.inc

# source-file's nesting limit counts files inside each other, not every file
# sourced while the configuration loads, and the count goes back down once
# the configuration has loaded.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMP=$(test_tmpdir) || exit 1
TMUX="$TEST_TMUX -LtestA$$"
TMUX2="$TEST_TMUX -LtestB$$"

cleanup()
{
	stop_server $TMUX || exit 1
	stop_server $TMUX2 || exit 1
	rm -rf "$TMP"
}
trap cleanup EXIT

fail()
{
	echo "$1" >&2
	exit 1
}

# Bound a command that would not return if the limit failed, with timeout(1)
# where it exists.
run_bounded()
{
	if command -v timeout >/dev/null 2>&1; then
		timeout 20 "$@"
	else
		"$@"
	fi
}

cat <<'EOF' >$TMP/inc.conf
set -gF @n "#{e|+:#{?@n,#{@n},0},1}"
EOF

# Sixty files one after another, none nested.
i=0
while [ "$i" -lt 60 ]; do
	echo "source-file $TMP/inc.conf"
	i=$((i + 1))
done >$TMP/start.conf

$TMUX -f$TMP/start.conf new-session -d || exit 1
n=$($TMUX show -gv @n)
[ "$n" = 60 ] || fail "startup sourced $n files, expected 60"

# After startup source-file still works from a hook, which has no client.
$TMUX set-hook -g session-renamed "source-file $TMP/inc.conf" || exit 1
$TMUX rename-session renamed || exit 1
wait_for_output 61 $TMUX show -gv @n || fail "hook did not source the file"

# A file that sources itself still stops at the limit during startup: the
# top-level file and fifty nested ones.
cat <<EOF >$TMP/self.conf
set -gF @n "#{e|+:#{?@n,#{@n},0},1}"
source-file $TMP/self.conf
EOF
run_bounded $TMUX2 -f$TMP/self.conf new-session -d ||
    fail "self.conf did not stop"
n=$($TMUX2 show -gv @n)
[ "$n" = 51 ] || fail "self.conf ran $n times, expected 51"

exit 0
