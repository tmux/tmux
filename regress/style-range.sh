#!/bin/sh

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
trap '$TMUX kill-server 2>/dev/null' 0 1 2 15

$TMUX -f/dev/null new-session -d || exit 1

# Valid ranges are accepted.
$TMUX set -g status-style 'range=left' || exit 1
$TMUX set -g status-style 'range=control|3' || exit 1
$TMUX set -g status-style 'range=user|abc' || exit 1
$TMUX set -g status-style 'range=user|123456789012345' || exit 1

# An unknown range type is an invalid style, like an unknown alignment.
if $TMUX set -g status-style 'range=bogus,fg=red' 2>/dev/null; then
	echo "range=bogus was accepted"
	exit 1
fi

# A user range argument is at most 15 bytes (see tmux(1)); a longer
# argument must not be silently truncated.
if $TMUX set -g status-style 'range=user|1234567890123456' 2>/dev/null; then
	echo "overlong range=user argument was accepted"
	exit 1
fi

exit 0
