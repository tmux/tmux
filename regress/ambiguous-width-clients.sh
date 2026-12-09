#!/bin/sh

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"
trap 'stop_servers' 0
trap 'exit 1' 1 2 15

$TMUX2 new-session -d -x40 -y12 'exec cat' || exit 1
$TMUX2 set -g status off \; set -w pane-border-lines double \; \
    split-window -dh 'exec cat' || exit 1

# Both clients attach while the border is Unicode. Only the screen client
# has an ACS map when the server switches to wide ambiguous characters.
$TMUX2 set -as terminal-overrides ',screen-256color:acsc@' || exit 1
$TMUX new-session -d -x40 -y12 -n acs "TERM=screen $TMUX2 -u attach" || exit 1
$TMUX new-window -d -n ascii "TERM=screen-256color $TMUX2 -u attach" || exit 1
for window in acs ascii; do
	wait_for_text '║' $TMUX capture-pane -pt ":$window" || exit 1
done

$TMUX2 set -s ambiguous-width 2 || exit 1
wait_for_text 'data=(1,1,x) flags=NONE[0] attr=CHARSET[' \
    $TMUX capture-pane -pRt :acs || exit 1
wait_for_text 'data=(1,1,|) flags=NONE[0] attr=NONE[0]' \
    $TMUX capture-pane -pRt :ascii || exit 1

# A line drawn by a pane occupies two columns on a non-UTF-8 client too.
$TMUX2 respawn-pane -k "printf 'A─B'; exec cat" || exit 1
$TMUX new-window -d -n nonutf \
    "env -i TERM=screen LC_ALL=C $TMUX2 attach" || exit 1
wait_for_text 'A__B' $TMUX capture-pane -pt :nonutf || exit 1

$TMUX2 set -s ambiguous-width 1 || exit 1
for window in acs ascii; do
	wait_for_text '║' $TMUX capture-pane -pt ":$window" || exit 1
done
