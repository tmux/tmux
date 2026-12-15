#!/bin/sh

# Check completion of session names after -t and -s in the command prompt.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export TERM LC_ALL
. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"
trap '$TMUX2 kill-server 2>/dev/null; $TMUX kill-server 2>/dev/null' EXIT

$TMUX new-session -d -s alpha || exit 1
$TMUX new-session -d -s alpine || exit 1
$TMUX new-session -d -s beta || exit 1
$TMUX2 new-session -d -x 80 -y 24 "$TMUX attach -t alpha" || exit 1
$TMUX2 set -g status off || exit 1
wait_for_clients 1 $TMUX || exit 1

# Open the prompt with some text, press Tab and check what is accepted.
complete()
{
	$TMUX command-prompt -b -p cmd -I "$1" 'set -g @result "%%"' ||
		return 1
	$TMUX2 send-keys Tab || return 1
	wait_for_text "cmd ${2% }" $TMUX2 capture-pane -p || return 1
	$TMUX2 send-keys Enter || return 1
	wait_for_output "$2" $TMUX show -gv @result
}

# A unique match is completed in full with a following space.
complete 'switch-client -t be' 'switch-client -t beta ' || exit 1
complete 'join-pane -s be' 'join-pane -s beta ' || exit 1
complete 'attach -dt be' 'attach -dt beta ' || exit 1
complete 'attach -tbe' 'attach -tbeta ' || exit 1
complete 'switch-client -t =be' 'switch-client -t =beta ' || exit 1

# Several matches insert the common prefix, then a second Tab lists them.
$TMUX command-prompt -b -p cmd -I 'switch-client -t al' \
    'set -g @result "%%"' || exit 1
$TMUX2 send-keys Tab || exit 1
wait_for_text 'cmd switch-client -t alp' $TMUX2 capture-pane -p || exit 1
$TMUX2 send-keys Tab || exit 1
wait_for_text 'cmd switch-client -t alp alpha alpine' $TMUX2 capture-pane -p ||
	exit 1
$TMUX2 send-keys Enter || exit 1
wait_for_output 'switch-client -t alp' $TMUX show -gv @result || exit 1

# Window and pane targets and command names are left as before.
complete 'switch-client -t be:' 'switch-client -t be:' || exit 1
complete 'kill-ses' 'kill-session ' || exit 1

exit 0
