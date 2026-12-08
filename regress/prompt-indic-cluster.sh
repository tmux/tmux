#!/bin/sh

# The command prompt must put the cursor after Indic clusters joined by
# unicode-cluster-wide, draw all of them and what follows them, and put the
# cursor for a mouse click at the start of a cell.

PATH=/bin:/usr/bin
TERM=screen
export TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT="$TEST_TMUX -LpromptA$$ -f/dev/null"
IN="$TEST_TMUX -LpromptB$$ -f/dev/null"
trap '$OUT kill-server 2>/dev/null; $IN kill-server 2>/dev/null' EXIT

KA='\340\244\225'
VIRAMA='\340\245\215'
TA='\340\244\244'
AA='\340\244\276'
WIDTHS='U+0915=1,U+0924=1,U+094D=0,U+093E=0'

exit_status=0

start()
{
	mode=$1

	$IN new -d -x40 -y4 'exec sleep 1000' || exit 1
	$OUT new -d -x40 -y4 'exec sleep 1000' || exit 1
	for t in "$IN" "$OUT"; do
		$t set -s codepoint-widths "$WIDTHS" || exit 1
		$t set -s unicode-cluster-wide "$mode" || exit 1
	done
	$IN set -g status-position top || exit 1
	$IN set -g mouse on || exit 1
	$OUT set -g status off || exit 1
	$OUT respawn-pane -k "TMUX= exec $IN attach" || exit 1
	sleep 1
	$IN command-prompt -b -p '>' 'set -g @result "%%"' || exit 1
	sleep 0.5
}

stop()
{
	$OUT kill-server
	$IN kill-server
}

# Type text and check the cursor and the line.
check()
{
	text=$(printf "$2"); cursor=$3

	start "$1"
	$OUT send-keys -l "$text" || exit 1
	sleep 1
	actual=$($OUT display -p '#{cursor_x}')
	line=$($OUT capture-pane -p -S0 -E0 | sed 's/ *$//')
	if [ "$actual" != "$cursor" ] || [ "$line" != "> $text" ]; then
		echo "[FAIL] $1 $2: cursor $actual (want $cursor), [$line]"
		exit_status=1
	fi
	stop
}

# Type text, click a column of the prompt, type Z and check the result.
click()
{
	text=$(printf "$2"); column=$(($3 + 1)); want=$(printf "$4")

	start "$1"
	$OUT send-keys -l "$text" || exit 1
	sleep 0.5
	$OUT send-keys -l "$(printf '\033[<0;%d;1M\033[<0;%d;1m' \
	    $column $column)" || exit 1
	sleep 0.5
	$OUT send-keys -l Z || exit 1
	$OUT send-keys Enter || exit 1
	sleep 1
	actual=$($IN show -gv @result)
	if [ "$actual" != "$want" ]; then
		echo "[FAIL] $1 $2: click gave [$actual], expected [$want]"
		exit_status=1
	fi
	stop
}

check off "$KA$VIRAMA${TA}X" 4
check on "$KA$VIRAMA${TA}X" 5
check off "$KA$AA${KA}${AA}X" 5
check on "$KA$AA${KA}${AA}X" 7
check separate "$KA$VIRAMA${TA}X" 5
check separate "$KA$AA${KA}${AA}X" 5

# Nothing after the last cluster.
check off "$KA$VIRAMA$TA" 3
check on "$KA$VIRAMA$TA$AA" 4

click off "$KA$VIRAMA${TA}X" 3 "$KA$VIRAMA${TA}ZX"
click on "$KA$VIRAMA${TA}X" 4 "$KA$VIRAMA${TA}ZX"

exit $exit_status
