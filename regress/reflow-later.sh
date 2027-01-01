#!/bin/sh

# A resize reflows only the lines near the screen, the rest of the history is
# left until it is used. This must not be visible: whatever uses the history
# must see all of it at the new width.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TEXT=$(mktemp)
OUT=$(mktemp)
WANT=$(mktemp)

cleanup()
{
	$TMUX kill-server >/dev/null 2>&1
	rm -f "$TEXT" "$OUT" "$WANT"
}
trap cleanup 0 1 15

fail()
{
	echo "$*" >&2
	exit 1
}

# Start a window with plain lines of many lengths which can be checked against
# the output of fold.
start()
{
	$TMUX kill-window -t :plain 2>/dev/null
	$TMUX new-window -d -n plain "cat $TEXT; read x; $1; exec sleep 1000" ||
		exit 1
	wait_for_text ready $TMUX capture-pane -t :plain -p || exit 1
}

# Check all lines of the plain window are at this width. The last is empty.
plain()
{
	(fold -w "$1" "$TEXT"; echo) >"$WANT"
	$TMUX capture-pane -t :plain -p -S - >"$OUT" || exit 1
	cmp -s "$OUT" "$WANT" || fail "history is wrong at $1 after $2"
}

# Compare the output of a command for both windows.
check()
{
	what=$1
	command=$2
	shift 2
	now=$($TMUX "$command" -t :now "$@") || exit 1
	later=$($TMUX "$command" -t :later "$@") || exit 1
	[ "$now" = "$later" ] || fail "$what is different"
}

# Resize both windows, use all the history of only one and look at the screen.
resize()
{
	$TMUX resize-window -t :now "$@" || exit 1
	$TMUX capture-pane -t :now -p -S - >/dev/null || exit 1
	$TMUX resize-window -t :later "$@" || exit 1
	check "screen after $*" capture-pane -peN
	check "cursor after $*" display-message -p '#{cursor_x},#{cursor_y}'
}

# Send a copy mode command to both windows.
copy()
{
	$TMUX send-keys -t :now -X "$@" || exit 1
	$TMUX send-keys -t :later -X "$@" || exit 1
}

awk 'BEGIN {
	for (i = 0; i < 2000; i++) {
		line = i ":"
		for (j = 0; j < (i * 7) % 23; j++)
			line = line "word" j "-"
		print line
	}
	print "ready"
}' >"$TEXT"

# Lines of many lengths with tabs, wide characters and colours.
OUTPUT='awk "BEGIN {
	for (i = 0; i < 2000; i++) {
		line = i \":\"
		for (j = 0; j < (i * 7) % 23; j++) {
			if ((i + j) % 11 == 0)
				line = line \"\t\"
			else if ((i + j) % 7 == 0)
				line = line \"\343\201\202\347\225\214\"
			else if ((i + j) % 5 == 0)
				line = line \"\033[3\" j % 8 \"mcolour\033[0m\"
			else
				line = line \"word\" j \" \"
		}
		print line
	}
	printf \"ready\"
}"; exec sleep 1000'

$TMUX new-session -d -x 80 -y 24 || exit 1
$TMUX set -g window-size manual || exit 1
$TMUX set -g history-limit 50000 || exit 1
$TMUX set -g status off || exit 1

# capture-pane.
start :
for width in 79 50 81 20 120; do
	$TMUX resize-window -t :plain -x "$width" || exit 1
	plain "$width" 'width'
done
$TMUX resize-window -t :plain -x 90 || exit 1
$TMUX resize-window -t :plain -x 30 || exit 1
plain 30 'two widths'

# Formats.
for width in 70 35; do
	$TMUX resize-window -t :plain -x "$width" || exit 1
	rows=$(fold -w "$width" "$TEXT" | wc -l)
	size=$($TMUX display-message -t :plain -p '#{history_size}') || exit 1
	[ "$size" -eq $((rows + 1 - 24)) ] ||
		fail "history size is $size but there are $rows rows"
done

# The generation must not change only because the history is used.
$TMUX resize-window -t :plain -x 45 || exit 1
one=$($TMUX display-message -t :plain -p '#{history_generation}') || exit 1
$TMUX display-message -t :plain -p '#{history_size}' >/dev/null || exit 1
two=$($TMUX display-message -t :plain -p '#{history_generation}') || exit 1
[ "$one" = "$two" ] || fail "generation changed from $one to $two"

# Lines which were left are pulled back when the window is made much higher.
$TMUX resize-window -t :plain -x 60 || exit 1
$TMUX resize-window -t :plain -y 600 || exit 1
(fold -w 60 "$TEXT"; echo) | tail -n 600 >"$WANT"
$TMUX capture-pane -t :plain -p >"$OUT" || exit 1
cmp -s "$OUT" "$WANT" || fail "screen is wrong after height"
plain 60 'height'
$TMUX resize-window -t :plain -y 24 || exit 1

# Nothing is left after the history is cleared.
$TMUX resize-window -t :plain -x 70 || exit 1
$TMUX clear-history -t :plain || exit 1
size=$($TMUX display-message -t :plain -p '#{history_size}') || exit 1
[ "$size" -eq 0 ] || fail "history size is $size after clear-history"

# Reaching the limit frees the oldest lines. They may have been wrapped at the
# old width, so leave out the first of the lines which are left.
$TMUX set -g history-limit 4000 || exit 1
start "cat $TEXT; printf again; read x; cat $TEXT; printf done"
$TMUX resize-window -t :plain -x 30 || exit 1
$TMUX send-keys -t :plain Enter || exit 1
wait_for_text again $TMUX capture-pane -t :plain -p || exit 1
$TMUX capture-pane -t :plain -p -S - | tail -n +10 >"$OUT" || exit 1
[ "$(wc -l <"$OUT")" -gt 3000 ] || fail "too few lines at the limit"
(fold -w 30 "$TEXT"; fold -w 30 "$TEXT"; echo again) |
    tail -n "$(wc -l <"$OUT")" >"$WANT"
cmp -s "$OUT" "$WANT" || fail "history is wrong at the limit"

# There is room for more lines after the window is made wider.
$TMUX resize-window -t :plain -x 120 || exit 1
$TMUX send-keys -t :plain Enter || exit 1
wait_for_text done $TMUX capture-pane -t :plain -p || exit 1
size=$($TMUX display-message -t :plain -p '#{history_size}') || exit 1
[ "$size" -gt 3600 ] || fail "only $size lines were kept after width"

# A new limit applies to the lines after they are reflowed.
$TMUX resize-window -t :plain -x 10 || exit 1
$TMUX set -g history-limit 8000 || exit 1
size=$($TMUX display-message -t :plain -p '#{history_size}') || exit 1
[ "$size" -le 8000 ] || fail "history size is $size but the limit is 8000"

# The event for a command may use the history, its mark must be on the screen.
tail -n 400 "$TEXT" >"$OUT" && cp "$OUT" "$TEXT" || exit 1
start 'printf "\033]133;D;3\033\\done"'
$TMUX wait-for -E -F '#{S:#{W:#{P:#{history_size}}}}' pane-command-finished &
wait_for_text client $TMUX wait-for -E -l pane-command-finished || exit 1
$TMUX resize-window -t :plain -x 30 || exit 1
$TMUX send-keys -t :plain Enter || exit 1
wait_for_text done $TMUX capture-pane -t :plain -p || exit 1
$TMUX capture-pane -t :plain -pR | grep -q '([0-9]*) .*END_OUTPUT' ||
	fail "mark is not on the screen"

# Now with lines which are not plain, one window is always used straight away.
$TMUX set -g history-limit 50000 || exit 1
for name in now later; do
	$TMUX new-window -d -n "$name" "$OUTPUT" || exit 1
	wait_for_text ready $TMUX capture-pane -t ":$name" -p || exit 1
done
for width in 79 78 40 41 100 13 120 80; do
	resize -x "$width"
done
check 'history after widths' capture-pane -peN -S -
resize -x 50
resize -y 400
resize -x 30 -y 10
check 'history after heights' capture-pane -peN -S - -E -1

# Copy mode.
resize -x 60
$TMUX copy-mode -t :now || exit 1
$TMUX copy-mode -t :later || exit 1
copy history-top
check 'top in copy mode' capture-pane -pM
copy search-forward 'word21 '
copy cursor-down
check 'search in copy mode' capture-pane -pM
check 'position in copy mode' display-message -p \
    '#{scroll_position} #{copy_cursor_x},#{copy_cursor_y} #{search_count}'
resize -x 77
check 'copy mode after resize' capture-pane -pM

exit 0
