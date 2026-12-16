#!/bin/sh

# Check how the command prompt draws, clips and edits Indic clusters.

PATH=/bin:/usr/bin
TERM=screen
export TERM
. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT="$TEST_TMUX -LpromptA$$ -f/dev/null"
IN="$TEST_TMUX -LpromptB$$ -f/dev/null"
trap '$OUT kill-server 2>/dev/null; $IN kill-server 2>/dev/null' EXIT

KA='\340\244\225'
VIRAMA='\340\245\215'
TA='\340\244\244'
AA='\340\244\276'
WIDTHS='U+0915=1,U+0924=1,U+094D=0,U+093E=0'

prompt_line()
{
	$OUT capture-pane -p -S0 -E0 | sed 's/ *$//'
}

start()
{
	mode=$1

	$IN new -d -x40 -y4 'exec sleep 1000' || exit 1
	$OUT new -d -x40 -y4 'exec sleep 1000' || exit 1
	for t in "$IN" "$OUT"; do
		$t set -s codepoint-widths "$WIDTHS" || exit 1
		$t set -s unicode-cluster-width "$mode" || exit 1
	done
	$IN set -g status-position top || exit 1
	$IN set -g mouse on || exit 1
	$IN set -g status-keys emacs || exit 1
	$OUT set -g status off || exit 1
	$OUT respawn-pane -k "TMUX= exec $IN attach" || exit 1
	wait_for_clients 1 $IN || exit 1
	$IN command-prompt -b -p '>' -I "$2" 'set -g @result "%%"' || exit 1
	wait_for_text '>' prompt_line || exit 1
}

stop()
{
	stop_server $OUT || exit 1
	stop_server $IN || exit 1
}

# Type text and check the cursor and the line.
check()
{
	text=$(printf "$2"); cursor=$3

	start "$1"
	$OUT send-keys -l "$text" || exit 1
	wait_for_output "> $text" prompt_line || exit 1
	wait_for_output "$cursor" $OUT display -p '#{cursor_x}' || exit 1
	stop
}

# Start with text which runs past the right edge, go to the start and check
# the line.
edge()
{
	text=$(printf "$2"); want=$(printf "$3")

	start "$1" "$text"
	$OUT send-keys C-a || exit 1
	wait_for_output "$want" prompt_line || exit 1
	stop
}

# Type text, click a column of the prompt, type Z and check the result.
click()
{
	text=$(printf "$2"); column=$(($3 + 1)); want=$(printf "$4")

	start "$1"
	$OUT send-keys -l "$text" || exit 1
	wait_for_output "> $text" prompt_line || exit 1
	$OUT send-keys -l "$(printf '\033[<0;%d;1M\033[<0;%d;1m' \
	    $column $column)" || exit 1
	wait_for_output "$3" $OUT display -p '#{cursor_x}' || exit 1
	$OUT send-keys Z Enter || exit 1
	wait_for_output "$want" $IN show -gqv @result || exit 1
	stop
}

check 1 "$KA$VIRAMA${TA}X" 4
check 2 "$KA$VIRAMA${TA}X" 5
check 1 "$KA$AA${KA}${AA}X" 5
check 2 "$KA$AA${KA}${AA}X" 7
check separate "$KA$VIRAMA${TA}X" 5
check separate "$KA$AA${KA}${AA}X" 5

# Nothing after the last cluster.
check 1 "$KA$VIRAMA$TA" 3
check 2 "$KA$VIRAMA$TA$AA" 4

# A cluster two columns wide in the last column is not drawn.
ZEROS=0000000000000000000000000000000000000
edge 2 "$ZEROS$KA$VIRAMA${TA}Y" "> $ZEROS"
edge 1 "$ZEROS$KA$VIRAMA${TA}Y" "> $ZEROS$KA$VIRAMA$TA"

click 1 "$KA$VIRAMA${TA}X" 3 "$KA$VIRAMA${TA}ZX"
click 2 "$KA$VIRAMA${TA}X" 4 "$KA$VIRAMA${TA}ZX"

# Quote a key between the virama and the final consonant.
for mode in 1 2; do
	start "$mode" "$(printf "$KA$VIRAMA$TA")"
	$OUT send-keys C-b C-v || exit 1
	wait_for_output "$(printf "> $KA$VIRAMA^$TA")" prompt_line || exit 1
	wait_for_output 3 $OUT display -p '#{cursor_x}' || exit 1
	$OUT send-keys '!' Enter || exit 1
	wait_for_output "$(printf "$KA$VIRAMA!$TA")" $IN show -gqv @result ||
	    exit 1
	stop
done

exit 0
