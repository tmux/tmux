#!/bin/sh

# Check the display and mouse selection of inline command completions.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export TERM LC_ALL
. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"
trap '$TMUX2 kill-server 2>/dev/null; $TMUX kill-server 2>/dev/null' EXIT

$TMUX new-session -d || exit 1
$TMUX set -g mouse on || exit 1
$TMUX set -g message-style 'fg=white,bg=black,fill=black' || exit 1
$TMUX2 new-session -d -x 80 -y 24 "$TMUX attach" || exit 1
$TMUX2 set -g status off || exit 1
wait_for_clients 1 $TMUX || exit 1

# Open the prompt with a word ready for completion.
open_prompt()
{
	$TMUX command-prompt -b -p cmd -I "$1" 'set -g @result "%%"'
}

# Click a terminal column on the prompt row.
click_column()
{
	seq=$(printf '\033[<0;%s;24M\033[<0;%s;24m' "$1" "$1")
	$TMUX2 send-keys -l "$seq"
}

# Show the common prefix and both suffixes.
open_prompt move- || exit 1
$TMUX2 send-keys Tab || exit 1
wait_for_text 'cmd move- move-pane move-window' $TMUX2 capture-pane -p ||
	exit 1

# Check the prefix, suffix and following separator on the rendered line.
cells=$($TMUX2 capture-pane -pR) || exit 1
for expected in '10 .*attr=DIM\[' '15 .*attr=BRIGHT,UNDERSCORE\[' \
    '19 .*attr=NONE\['; do
	printf '%s\n' "$cells" | grep -q "C 23,${expected}" || exit 1
done
$TMUX2 send-keys Enter || exit 1
wait_for_output 'move-' $TMUX show -gv @result || exit 1

# Shorten the labels and click the first cell of the second suffix.
$TMUX set -g prompt-completion-format '#[bold]#{completion_suffix}' || exit 1
open_prompt move- || exit 1
$TMUX2 send-keys Tab || exit 1
wait_for_text 'cmd move- pane window' $TMUX2 capture-pane -p || exit 1
click_column 16 || exit 1
wait_for_text 'cmd move-window' $TMUX2 capture-pane -p || exit 1
$TMUX2 send-keys Enter || exit 1
wait_for_output 'move-window ' $TMUX show -gv @result || exit 1

# Show two wide suffixes after a wide prefix.
$TMUX set -s 'command-alias[102]' 'wide-選字=list-keys' || exit 1
$TMUX set -s 'command-alias[103]' 'wide-選詞=list-keys' || exit 1
open_prompt wide-選 || exit 1
$TMUX2 send-keys Tab || exit 1
wait_for_text 'cmd wide-選 字 詞' $TMUX2 capture-pane -p || exit 1

# With only one column left for 詞, clicking the blank cell selects nothing.
$TMUX2 resize-window -x 16 || exit 1
wait_for_output 'cmd wide-選 字' $TMUX2 capture-pane -p -S 23 -E 23 || exit 1
click_column 16 || exit 1
$TMUX2 send-keys Enter || exit 1
wait_for_output 'wide-選' $TMUX show -gv @result || exit 1

$TMUX2 resize-window -x 80 || exit 1
open_prompt wide-選 || exit 1
$TMUX2 send-keys Tab || exit 1
wait_for_text 'cmd wide-選 字 詞' $TMUX2 capture-pane -p || exit 1

# Either cell of the suffix belongs to its match. Click the second cell.
click_column 17 || exit 1
$TMUX2 send-keys Enter || exit 1
wait_for_output 'wide-選詞 ' $TMUX show -gv @result || exit 1
