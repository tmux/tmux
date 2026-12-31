#!/bin/sh

# Check display-menu -W from the command line and from a key binding.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"
. ./regress-common.inc
out=$(mktemp) || exit 1
trap 'rm -f "$out"; stop_servers' EXIT

$TMUX new-session -d -s test cat || exit 1
$TMUX new-window -d -t test:1 cat || exit 1
$TMUX2 new-session -d "$TMUX attach -t test" || exit 1
wait_for_clients 1 $TMUX || exit 1

# The choice runs on the caller's queue before showenv (GitHub issue 6118).
$TMUX display-menu -W 'Option A' 1 'setenv CHOICE a' \
    'Option B' 2 'setenv CHOICE b ; display -p selected' \; \
    showenv CHOICE >"$out" &
pid=$!
wait_for_text 'Option B' $TMUX2 capture-pane -p || exit 1
kill -0 "$pid" || exit 1
$TMUX2 send-keys 2 || exit 1
wait_for_exit "$pid" && wait "$pid" || exit 1
output_is 'selected
CHOICE=b' cat "$out" || exit 1

# Only the binding which opened the menu should wait.
$TMUX bind -n F2 display-menu -W Waiting w 'set -ag @order B' '\;' \
    set -ag @order C || exit 1
$TMUX bind -n F3 set -ag @order A || exit 1
$TMUX2 send-keys F2 || exit 1
wait_for_text Waiting $TMUX2 capture-pane -p || exit 1
$TMUX select-window -t test:1 || exit 1
$TMUX2 send-keys F3 || exit 1
wait_for_output A $TMUX show -gv @order || exit 1
$TMUX select-window -t test:0 || exit 1
$TMUX2 send-keys w || exit 1
wait_for_output ABC $TMUX show -gv @order || exit 1

# Closing the menu without a choice must also release the caller.
for action in escape replace destroy; do
	$TMUX display-menu -W "$action" x 'setenv CHOICE x' &
	pid=$!
	wait_for_text "$action" $TMUX2 capture-pane -p || exit 1
	case $action in
	escape) $TMUX2 send-keys Escape || exit 1 ;;
	replace) $TMUX display-menu Other o '' || exit 1 ;;
	destroy) $TMUX kill-window -t test:0 || exit 1 ;;
	esac
	wait_for_exit "$pid" && wait "$pid" || exit 1
	output_is CHOICE=b $TMUX showenv CHOICE || exit 1
done

exit 0
