#!/bin/sh

# The key-table-changed hook fires only when a client's key table actually
# changes: entering and leaving the prefix table, switch-client -T, and the
# client's table being removed. Root table bindings must not fire it.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir)
TMUX_TMPDIR="$OUT"
export TMUX_TMPDIR
INNER="$TEST_TMUX -LtestI$$ -f/dev/null"
OUTER="$TEST_TMUX -LtestO$$ -f/dev/null"

cleanup()
{
	stop_server $OUTER
	stop_server $INNER
	rm -rf "$OUT"
}
trap cleanup EXIT

fail()
{
	echo "$*" >&2
	exit 1
}

option_is()
{
	[ "$($INNER show-option -gqv "$1" 2>/dev/null)" = "$2" ]
}

expect()
{
	wait_until option_is "$1" "$2" ||
		fail "$1 is '$($INNER show-option -gqv "$1")', expected '$2'"
}

$INNER new-session -d -s inner -x40 -y10 'exec sleep 100' || exit 1
$INNER set-option -g status off || exit 1
$OUTER new-session -d -s outer -x40 -y10 "$INNER attach -t inner" || exit 1
$OUTER set-option -g status off || exit 1
wait_for_clients 1 $INNER || fail "inner client did not attach"
client=$($INNER list-clients -F '#{client_name}')

$INNER set-option -g @kt '' || exit 1
$INNER set-hook -g key-table-changed \
	'set -gF @kt "#{@kt}#{hook_old_key_table}>#{hook_key_table},"' \; \
	set-hook -ga key-table-changed 'set -gF @kc "#{hook_client}"' || exit 1

# A binding in the root table resets the client to the root table it is
# already in, which is not a change.
$INNER bind-key -n F5 set-option -g @root yes || exit 1
$OUTER send-keys F5 || exit 1
expect @root yes

# The prefix enters the prefix table; a bound or unbound key leaves it.
$INNER bind-key x set-option -g @x yes || exit 1
$OUTER send-keys C-b x || exit 1
expect @x yes
$OUTER send-keys C-b F12 || exit 1
expect @kt 'root>prefix,prefix>root,root>prefix,prefix>root,'
expect @kc "$client"

# switch-client -T enters a table and the next key returns to root.
$INNER bind-key -T custom y set-option -g @y yes || exit 1
$INNER switch-client -c "$client" -T custom || exit 1
$OUTER send-keys y || exit 1
expect @y yes
expect @kt 'root>prefix,prefix>root,root>prefix,prefix>root,root>custom,custom>root,'

# Removing the client's current table returns it to the root table.
$INNER bind-key -T gone z set-option -g @z yes || exit 1
$INNER switch-client -c "$client" -T gone || exit 1
$INNER unbind-key -a -T gone || exit 1
expect @kt 'root>prefix,prefix>root,root>prefix,prefix>root,root>custom,custom>root,root>gone,gone>root,'
[ "$($INNER display-message -c "$client" -p '#{client_key_table}')" = root ] ||
	fail "client not returned to root table"

exit 0
