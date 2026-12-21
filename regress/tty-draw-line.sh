#!/bin/sh

# Exercise tty_draw_line through a real client. An inner tmux is attached
# inside an outer tmux pane; the outer pane is then captured to inspect what
# the inner client actually drew.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

fail() {
	echo "$*" >&2
	exit 1
}

timed() {
	if command -v timeout >/dev/null 2>&1; then
		timeout 5 "$@"
	else
		"$@"
	fi
}

check_line() {
	line=$1
	want=$2
	shift 2
	row=$((line - 1))
	wait_for_output "$want" $TMUX capturep -p -S"$row" -E"$row" "$@" ||
	    fail "line $line: expected '$want'"
}

wait_width() {
	wait_for_output "$1" $TMUX2 display -p '#{client_width}' ||
	    fail "inner client width did not reach $1"
}

$TMUX kill-server 2>/dev/null
$TMUX2 kill-server 2>/dev/null

TMP=$(mktemp)
trap "rm -f $TMP; $TMUX kill-server 2>/dev/null; $TMUX2 kill-server 2>/dev/null" 0 1 15

$TMUX2 -f/dev/null new -d -x20 -y6 -s test \
	"printf 'abcdefghijklmnopqrst'; exec sleep 100" || exit 1
$TMUX2 set -g status off || exit 1
$TMUX2 set -g mode-style "fg=white,bg=red" || exit 1
$TMUX2 setw -g mode-keys vi || exit 1
$TMUX2 set -as terminal-features '*:RGB:usstyle' || exit 1
$TMUX2 neww -d \
	"printf '\033[31;44;1mRED\033[0m\tTAIL\nu:e\314\201:\347\225\214:\360\237\207\272\360\237\207\270:Z\nAAA      BBB'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"printf '12345678\347\225\214Z'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"printf 'wrap-ABCDEFGHIJKLMNOZ'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"printf 'AA    BB'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"printf 'XYZ'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"printf '\347\225\214\347\225\214\347\225\214\347\225\214\347\225\214'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"printf '123456789Z'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"printf 'abcdef\347\225\214GHIJKLMNOPQRSTUVWXYZ'; printf '\033[H'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"printf 'abcdefghijklmnopqrst\r\033[KXYZ\nnext'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"printf 'ab\tcdefghijklmnopqrstuvwxyz'; printf '\033[H'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"printf '\033(0x\033(B'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"awk 'BEGIN { for (i = 0; i < 1100; i++) printf \"a\" }'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"printf 'u\314\245\314\245\314\245\314\245\314\245\314\245\314\245\314\245\314\245\314\245\314\245\314\245\314\245\314\245\314\245\314\245'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"awk 'BEGIN { printf \"\\033[31m\"; for (i = 0; i < 1030; i++) printf \"a\"; printf \"\\033[32mBC\\033[1m  DE\\033[0m\" }'; exec sleep 100" || exit 1
$TMUX2 neww -d \
	"awk 'BEGIN { printf \"\\033[38;2;1;2;3;48;2;4;5;6m\"; for (i = 0; i < 1030; i++) printf \"a\"; printf \"\\033[38;2;7;8;9mBC\\033[48;2;10;11;12mDE\\033[4m\\033[58;2;13;14;15mFG\\033[58;2;16;17;18mHI\\033[0m\\347\\225\\214tail\" }'; exec sleep 100" || exit 1
$TMUX2 selectw -t:0 || exit 1

$TMUX -f/dev/null new -d -x20 -y6 || exit 1
$TMUX set -g status off || exit 1
$TMUX send -l "$TMUX2 attach" || exit 1
$TMUX send Enter || exit 1
wait_for_clients 1 $TMUX2 || fail "inner client did not attach"
CLIENT=$($TMUX2 list-clients -F '#{client_name}' | head -1)
[ -n "$CLIENT" ] || fail "no inner client"

# Clip a rocket at each edge of a floating pane. The result should look
# like the second row, which has two styled spaces in place of each rocket.
row='\033[44mL     \033[46m%s\033[0m.....\033[4;31;44;7m%s\033[0mR\n'
WINDOW=$($TMUX2 neww -PF '#{window_id}' \
	"printf '$row' 🚀 🚀 '  ' '  '; exec sleep 100") || exit 1
$TMUX2 new-pane -d -B none -X7 -Y0 -x7 -y2 \
	"printf 'F\nF'; exec sleep 100" || exit 1
wait_for_output 'L      F       R' $TMUX capturep -pS1 -E1 || exit 1
want=$($TMUX capturep -peS1 -E1) || exit 1
wait_for_output "$want" $TMUX capturep -peS0 -E0 || \
	fail "clipped wide characters changed cell styles"
$TMUX2 killw -t "$WINDOW" || exit 1

# A variation selector which widens the previous character must use window
# coordinates when checking visibility in a pane with a nonzero x offset.
$TMUX2 set -s variation-selector-always-wide on || exit 1
WINDOW=$($TMUX2 neww -dPF '#{window_id}' "exec sleep 100") || exit 1
PANE=$($TMUX2 splitw -dhPF '#{pane_id}' -t "$WINDOW" \
	"exec sleep 100") || exit 1
$TMUX2 selectw -t "$WINDOW" || exit 1
$TMUX2 respawnp -k -t "$PANE" \
	"printf '\nA\342\234\217\357\270\217B'; exec sleep 100" || exit 1
EXPECTED=$(printf 'A\342\234\217\357\270\217B')
wait_for_output "$EXPECTED" $TMUX2 capturep -p -t "$PANE" -S1 -E1 || exit 1
$TMUX2 killw -t "$WINDOW" || exit 1

# Long line, then short line: default cells after cellsize must clear stale text.
check_line 1 "abcdefghijklmnopqrst"
$TMUX2 selectw -t:5 || exit 1
check_line 1 "XYZ"

# Styles, tabs, same runs, Unicode combining/wide/flag cells.
$TMUX2 selectw -t:1 || exit 1
check_line 3 "AAA      BBB"
$TMUX capturep -p >"$TMP" || exit 1
grep -q '^RED[	 ]*TAIL$' "$TMP" || fail 'missing RED and TAIL'
grep -q '^u:e.*:.*:.*:Z$' "$TMP" || fail 'missing Unicode line'
esc=$(printf '\033')
wait_for_text "$esc" $TMUX capturep -pe ||
    fail "styled redraw did not preserve attributes"

# Wide character clipping and padding after resize.
$TMUX2 selectw -t:2 || exit 1
$TMUX resizew -x10 -y6 || exit 1
wait_width 10
$TMUX2 respawnp -k "printf '12345678\347\225\214Z'; exec sleep 100" || exit 1
check_line 1 "12345678界"
$TMUX resizew -x9 -y6 || exit 1
wait_width 9
check_line 1 "12345678"

# Repeated wide characters at the right edge should not leave orphan padding.
$TMUX2 selectw -t:6 || exit 1
$TMUX2 respawnp -k "printf '\347\225\214\347\225\214\347\225\214\347\225\214\347\225\214'; exec sleep 100" || exit 1
check_line 1 "界界界界"

# Tabs should clear stale cells as an empty run.
$TMUX resizew -x10 -y6 || exit 1
$TMUX2 selectw -t:7 || exit 1
check_line 1 "123456789Z"
$TMUX2 respawnp -k "printf '123456789\t'; exec sleep 100" || exit 1
check_line 1 "123456789"

# Tabs clipped at both ends, at the right, and at the left. This is like
# drawing spans over the middle of a tab when an overlay or viewport clips the
# pane line.
$TMUX resizew -x4 -y6 || exit 1
wait_width 4
$TMUX2 selectw -t:10 || exit 1
$TMUX2 resizew -t:10 -x26 -y6 || exit 1
$TMUX2 respawnp -k "printf 'ab\tcdefghijklmnopqrstuvwxyz'; printf '\033[H'; exec sleep 100" || exit 1
$TMUX2 refresh -t"$CLIENT" -c || exit 1
check_line 1 "ab  " -N
$TMUX2 refresh -t"$CLIENT" -R 2 || exit 1
check_line 1 "    " -N
$TMUX2 refresh -t"$CLIENT" -R 4 || exit 1
check_line 1 "  cd" -N
$TMUX2 refresh -t"$CLIENT" -R 2 || exit 1
check_line 1 "cdef" -N
$TMUX2 refresh -t"$CLIENT" -L 8 || exit 1

# Show the first and last 10 cells of a 16-cell underlined tab. At this
# width the renderer can use an erase sequence, which drops the underline.
$TMUX resizew -x11 -y6 || exit 1
$TMUX2 respawnp -k \
	"printf 'L\033[4m%16s\033[0mR\r\033[3g\033[18G\033H\033[2G\t\r'; \
	exec sleep 100" || exit 1
wait_for_text "$(printf '\t')" $TMUX2 capturep -pNS0 -E0 || \
	fail "expected a tab in the pane"
$TMUX2 refresh -t"$CLIENT" -c || exit 1
want=$(printf 'L\033[4m%10s' '')
wait_for_output "$want" $TMUX capturep -peNS0 -E0 || exit 1
$TMUX2 refresh -t"$CLIENT" -R 7 || exit 1
want=$(printf '\033[4m%10s\033[0mR' '')
wait_for_output "$want" $TMUX capturep -peNS0 -E0 || exit 1

# Horizontal clipping that starts in or near a wide character should not draw
# partial padding or stale cells.
$TMUX resizew -x20 -y6 || exit 1
$TMUX2 selectw -t:8 || exit 1
$TMUX2 resizew -t:8 -x26 -y6 || exit 1
$TMUX2 respawnp -k "printf 'abcdef\347\225\214GHIJKLMNOPQRSTUVWXYZ'; printf '\033[H'; exec sleep 100" || exit 1
$TMUX2 refresh -t"$CLIENT" -c || exit 1
wait_width 20
check_line 1 "abcdef界GHIJKLMNOPQR"
$TMUX2 refresh -t"$CLIENT" -R 4 || exit 1
check_line 1 "ef界GHIJKLMNOPQRSTUV"
$TMUX2 refresh -t"$CLIENT" -R 1 || exit 1
check_line 1 "f界GHIJKLMNOPQRSTUVW"
$TMUX2 refresh -t"$CLIENT" -L 5 || exit 1

# Wrapped line redraw.
$TMUX resizew -x20 -y6 || exit 1
$TMUX2 selectw -t:3 || exit 1
check_line 1 "wrap-ABCDEFGHIJKLMNO"
check_line 2 "Z"

# Selection over spaces should still paint attributes for otherwise empty cells.
$TMUX2 selectw -t:4 || exit 1
check_line 1 "AA    BB"
$TMUX2 copy-mode -H || exit 1
$TMUX2 send -X start-of-line || exit 1
$TMUX2 send -X -N 2 cursor-right || exit 1
$TMUX2 send -X begin-selection || exit 1
$TMUX2 send -X -N 3 cursor-right || exit 1
wait_for_text "$esc" $TMUX capturep -peS0 -E0 ||
    fail "selected spaces did not draw attributes"
check_line 1 "AA    BB"

# Selection on a short line should still draw attributes correctly. This line
# was previously expanded, then cleared and rewritten shorter, so cellsize
# remains larger than the visible text.
$TMUX2 selectw -t:9 || exit 1
check_line 2 "next"
$TMUX2 copy-mode -H || exit 1
$TMUX2 send -X history-top || exit 1
$TMUX2 send -X start-of-line || exit 1
$TMUX2 send -X begin-selection || exit 1
$TMUX2 send -X cursor-down || exit 1
wait_for_text "$esc" $TMUX capturep -peNS0 -E0 ||
	fail "selected short-line tail did not draw attributes"
check_line 1 "XYZ"
check_line 2 "next"

# ACS/charset cells should be redrawn correctly.
$TMUX resizew -x20 -y6 || exit 1
$TMUX2 selectw -t:11 || exit 1
check_line 1 "│"

# A long run with the same attributes should flush the internal draw buffer.
$TMUX resizew -x1100 -y6 || exit 1
$TMUX2 resizew -t:12 -x1100 -y6 || exit 1
$TMUX2 selectw -t:12 || exit 1
want=$(printf '%1100s' '' | tr ' ' a)
wait_for_output "$want" $TMUX capturep -pS0 -E0 ||
    fail "long same-style line was truncated"

# Runs crossing the buffer boundary must preserve later styles and spaces.
$TMUX2 resizew -t:14 -x1100 -y6 || exit 1
$TMUX2 selectw -t:14 || exit 1
wait_for_text DE $TMUX2 capturep -pS0 -E0 -t:14 || exit 1
want=$($TMUX2 capturep -peS0 -E0 -t:14) || exit 1
wait_for_output "$want" $TMUX capturep -peS0 -E0 ||
	fail "long styled run differs from pane"

# RGB runs must also stop at colour, underline-colour and Unicode changes.
$TMUX2 resizew -t:15 -x1100 -y6 || exit 1
$TMUX2 selectw -t:15 || exit 1
wait_for_text tail $TMUX2 capturep -pS0 -E0 -t:15 || exit 1
want=$($TMUX2 capturep -peS0 -E0 -t:15) || exit 1
wait_for_output "$want" $TMUX capturep -peS0 -E0 ||
	fail "long RGB run differs from pane"

# Too many combining marks on one base character must not leave a standalone
# width-zero cell that can make tty_draw_line loop forever on redraw.
$TMUX resizew -x20 -y6 || exit 1
timed $TMUX2 selectw -t:13 || fail "zero-width overflow select hung"
wait_until capture_has_text u "$TMP" timed $TMUX capturep -p ||
    fail "zero-width overflow redraw failed"
grep -q '^u' "$TMP" || fail "missing leading u"

exit 0
