#!/bin/sh

# A {best} prefix picks the best of several windows with the same name: the
# current window, then the most recently used, then the lowest index. Without
# it, more than one match is an error.

PATH=/bin:/usr/bin
TERM=screen
export TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	$TMUX kill-server 2>/dev/null
}
trap cleanup 0
trap 'exit 1' 1 2 15

check()
{
	$TMUX select-window -t "$1" || exit 1
	got=$($TMUX display-message -p -t test: '#{window_index}')
	if [ "$got" != "$2" ]; then
		echo "$1 selected window $got, expected $2"
		exit 1
	fi
}

$TMUX new-session -d -s test -n sh || exit 1
$TMUX set-option -g automatic-rename off || exit 1
$TMUX new-window -d -t test:1 -n vim || exit 1
$TMUX new-window -d -t test:2 -n vim || exit 1
$TMUX new-window -d -t test:3 -n vim || exit 1

if $TMUX select-window -t test:vim 2>/dev/null; then
	echo "test:vim did not fail with three matches"
	exit 1
fi

# A bare window target with {best} must not fall back to a session.
for target in '{best}test' '{best}{exact}tes'; do
	if $TMUX select-window -t "$target" 2>/dev/null; then
		echo "$target matched session test"
		exit 1
	fi
done

# No match has been used, so the lowest index.
check '{best}vim' 1

# The most recently used match.
check test:3 3
check test:0 0
check 'test:{best}vim' 3
check test:2 2
check test:0 0
check 'test:{best}vim' 2
check test:0 0
check 'test:{best}=vim' 2
check test:0 0
check 'test:{best}{exact}vim' 2
check test:0 0
check 'test:{best}vi' 2
check test:0 0
check 'test:{best}v*' 2

# The current window if it matches.
check test:3 3
check 'test:{best}vim' 3
check 'test:{best}sh' 0

# After = or {exact}, {best} is part of the name.
$TMUX new-window -d -t test:4 -n '{best}vim' || exit 1
check 'test:={best}vim' 4
check 'test:{exact}{best}vim' 4

# {exact} is = for sessions too.
$TMUX has-session -t tes || exit 1
if $TMUX has-session -t '{exact}tes' 2>/dev/null; then
	echo "{exact}tes matched session test"
	exit 1
fi
$TMUX has-session -t '{exact}test' || exit 1

exit 0
