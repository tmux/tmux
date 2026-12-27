#!/bin/sh

# list-keys -N lists the prefix and root tables. Either table may have been
# removed with unbind-key -a, which must not crash the server.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestLKNT$$ -f/dev/null"
$TMUX kill-server 2>/dev/null
trap "$TMUX kill-server 2>/dev/null" 0 1 15

$TMUX new -d || exit 1

$TMUX unbind-key -a -T prefix || exit 1
$TMUX list-keys -N >/dev/null || exit 1
$TMUX has-session || exit 1

$TMUX bind-key -n -N 'root note' F12 display-message x || exit 1
$TMUX list-keys -N | grep -q 'F12 *root note$' || exit 1

$TMUX unbind-key -a -T root || exit 1
[ -z "$($TMUX list-keys -N)" ] || exit 1
$TMUX has-session || exit 1

exit 0
