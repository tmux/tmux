#!/bin/sh

# A menu opened for a pane is drawn again after the pane is killed. Drawing it
# must not use the pane. The terminal is a pane of a second server.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -Ltest$$ -f/dev/null"
TMUX2="$TEST_TMUX -Ltest2$$ -f/dev/null"
trap 'stop_servers' 0

$TMUX new -d 'sleep 1000' || exit 1
$TMUX2 new -d "unset TMUX; exec $TMUX attach" || exit 1
wait_for_clients 1 $TMUX || exit 1

P=$($TMUX splitw -d -P -F '#{pane_id}' 'printf TARGET; exec sleep 1000') ||
    exit 1
wait_for_text TARGET $TMUX2 capturep -p || exit 1
$TMUX display-menu -c "$($TMUX lsc -F '#{client_name}')" -t "$P" \
    MENUITEM 1 '' || exit 1
wait_for_text MENUITEM $TMUX2 capturep -p || exit 1
$TMUX kill-pane -t "$P" || exit 1

redrawn()
{
	screen=$($TMUX2 capturep -p) || return 1
	case "$screen" in
	*TARGET*) return 1 ;;
	*MENUITEM*) return 0 ;;
	*) return 1 ;;
	esac
}

wait_until redrawn || exit 1
output_is 1 $TMUX display -p '#{window_panes}' || exit 1

exit 0
