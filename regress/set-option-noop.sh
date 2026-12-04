#!/bin/sh

. ./regress-common.inc

# Setting an option to its existing effective value should not call
# options_push_changes().

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
LANG=C.UTF-8
export PATH TERM LC_ALL LANG

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir)
TMUX_TMPDIR="$OUT"
export TMUX_TMPDIR
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"

fail()
{
	echo "$*" >&2
	exit 1
}

cleanup()
{
	stop_server $TMUX || exit 1
	rm -rf "$OUT"
}
trap cleanup EXIT

# Run the server with -v so options_push_changes calls are logged.
(cd "$OUT" && $TMUX -v new-session -d -s main -n w0 'exec cat') ||
	fail "new-session failed"
pid=$($TMUX display-message -p '#{pid}') || fail "get pid failed"
LOG="$OUT/tmux-server-$pid.log"
[ -f "$LOG" ] || fail "server log not found at $LOG"

push_count()
{
	grep -c "options_push_changes: $1\$" "$LOG" 2>/dev/null || true
}

assert_push_count()
{
	opt=$1
	expected=$2
	actual=$(push_count "$opt")
	[ "$actual" -eq "$expected" ] ||
		fail "expected $expected pushes for $opt, got $actual"
}

# User option: first set pushes, duplicate set does not, new value pushes.
$TMUX set-option -wg @foo 1 || fail "set -wg @foo 1 failed"
assert_push_count @foo 1
$TMUX set-option -wg @foo 1 || fail "repeat set -wg @foo 1 failed"
assert_push_count @foo 1
$TMUX set-option -wg @foo 2 || fail "set -wg @foo 2 failed"
assert_push_count @foo 2

# Setting a pane option to its inherited value and unsetting it does not push.
$TMUX set-option -p -t main:w0.0 @foo 2 || fail "set -p @foo 2 failed"
assert_push_count @foo 2
val=$($TMUX show-options -pqv -t main:w0.0 @foo)
[ "$val" = 2 ] || fail "expected local pane @foo=2, got '$val'"
$TMUX set-option -pu -t main:w0.0 @foo || fail "unset -pu @foo failed"
assert_push_count @foo 2

# A different pane value pushes, and -wU pushes when only a pane had it set.
$TMUX set-option -p -t main:w0.0 @foo 3 || fail "set -p @foo 3 failed"
assert_push_count @foo 3
$TMUX set-option -wU -t main:w0 @foo || fail "unset -wU @foo failed"
assert_push_count @foo 4

# Session option matching the global value.
$TMUX set-option -g @sfoo hello || fail "set -g @sfoo failed"
assert_push_count @sfoo 1
$TMUX set-option -t main @sfoo hello || fail "set -t main @sfoo failed"
assert_push_count @sfoo 1
$TMUX set-option -u -t main @sfoo || fail "unset -t main @sfoo failed"
assert_push_count @sfoo 1

# Flag options: on/1 and off/0 are equivalent.
$TMUX set-option -wg synchronize-panes on || fail "set sync on failed"
assert_push_count synchronize-panes 1
$TMUX set-option -wg synchronize-panes 1 || fail "set sync 1 failed"
assert_push_count synchronize-panes 1
$TMUX set-option -wg synchronize-panes off || fail "set sync off failed"
assert_push_count synchronize-panes 2
$TMUX set-option -wg synchronize-panes 0 || fail "set sync 0 failed"
assert_push_count synchronize-panes 2

# Array options: shadowing a global array pushes; repeating or unsetting a
# missing key does not.
$TMUX set-option -g pane-colours[0] red || fail "set global [0] failed"
$TMUX set-option -g pane-colours[1] blue || fail "set global [1] failed"
assert_push_count pane-colours 2
$TMUX set-option -w -t main:w0 pane-colours[0] red ||
	fail "set window [0] failed"
assert_push_count pane-colours 3
$TMUX set-option -w -t main:w0 pane-colours[0] red ||
	fail "repeat window [0] failed"
assert_push_count pane-colours 3
$TMUX set-option -wu -t main:w0 pane-colours[99] ||
	fail "unset missing key failed"
assert_push_count pane-colours 3

# Expanded cached options: setting window-style to the same format string
# skips pushing while the expanded result is unchanged, but pushes again once
# the referenced option changes.
$TMUX set-option -g mode-style bg=yellow,fg=black ||
	fail "set mode-style yellow failed"
$TMUX set-option -g window-style '#{mode-style}' ||
	fail "set window-style failed"
assert_push_count window-style 1
bg=$($TMUX display-message -pt main:w0.0 '#{pane_bg}')
[ "$bg" = yellow ] || fail "expected pane_bg=yellow, got '$bg'"
$TMUX set-option -g window-style '#{mode-style}' ||
	fail "repeat window-style failed"
assert_push_count window-style 1
$TMUX set-option -g mode-style bg=red || fail "set mode-style red failed"
$TMUX set-option -g window-style '#{mode-style}' ||
	fail "re-evaluate window-style failed"
assert_push_count window-style 2
bg=$($TMUX display-message -pt main:w0.0 '#{pane_bg}')
[ "$bg" = red ] || fail "expected pane_bg=red, got '$bg'"
$TMUX set-option -g window-style '#{mode-style}' ||
	fail "second repeat window-style failed"
assert_push_count window-style 2

# window-active-style follows the same expanded-value check.
$TMUX set-option -g window-active-style '#{mode-style}' ||
	fail "set window-active-style failed"
assert_push_count window-active-style 1
$TMUX set-option -g window-active-style '#{mode-style}' ||
	fail "repeat window-active-style failed"
assert_push_count window-active-style 1
$TMUX set-option -g mode-style bg=green || fail "set mode-style green failed"
$TMUX set-option -g window-active-style '#{mode-style}' ||
	fail "re-evaluate window-active-style failed"
assert_push_count window-active-style 2
bg=$($TMUX display-message -pt main:w0.0 '#{pane_bg}')
[ "$bg" = green ] || fail "expected active pane_bg=green, got '$bg'"
$TMUX set-option -g window-active-style '#{mode-style}' ||
	fail "second repeat window-active-style failed"
assert_push_count window-active-style 2

# pane-scrollbars-style checks the expanded scrollbar style (both option and
# user-option references).
$TMUX set-option -w -t main:w0 pane-scrollbars on ||
	fail "set pane-scrollbars on failed"
$TMUX set-option -g mode-style bg=blue,width=1,pad=0 ||
	fail "set mode-style sb 1 failed"
$TMUX set-option -g pane-scrollbars-style '#{mode-style}' ||
	fail "set pane-scrollbars-style failed"
assert_push_count pane-scrollbars-style 1
w1=$($TMUX display-message -pt main:w0.0 '#{pane_width}')
$TMUX set-option -g pane-scrollbars-style '#{mode-style}' ||
	fail "repeat pane-scrollbars-style failed"
assert_push_count pane-scrollbars-style 1
$TMUX set-option -g mode-style bg=blue,width=3,pad=0 ||
	fail "set mode-style sb 3 failed"
$TMUX set-option -g pane-scrollbars-style '#{mode-style}' ||
	fail "re-evaluate pane-scrollbars-style failed"
assert_push_count pane-scrollbars-style 2
w2=$($TMUX display-message -pt main:w0.0 '#{pane_width}')
[ "$((w1 - w2))" -eq 2 ] ||
	fail "expected pane_width to shrink by 2, got $w1 -> $w2"
$TMUX set-option -g pane-scrollbars-style '#{mode-style}' ||
	fail "second repeat pane-scrollbars-style failed"
assert_push_count pane-scrollbars-style 2
$TMUX set-option -g @sb 'fg=cyan,width=2,pad=0' || fail "set @sb 1 failed"
$TMUX set-option -g pane-scrollbars-style '#{@sb}' ||
	fail "set pane-scrollbars-style @sb failed"
assert_push_count pane-scrollbars-style 3
$TMUX set-option -g pane-scrollbars-style '#{@sb}' ||
	fail "repeat pane-scrollbars-style @sb failed"
assert_push_count pane-scrollbars-style 3
$TMUX set-option -g @sb 'fg=magenta,width=1,pad=0' || fail "set @sb 2 failed"
$TMUX set-option -g pane-scrollbars-style '#{@sb}' ||
	fail "re-evaluate pane-scrollbars-style @sb failed"
assert_push_count pane-scrollbars-style 4
$TMUX set-option -g pane-scrollbars-style '#{@sb}' ||
	fail "second repeat pane-scrollbars-style @sb failed"
assert_push_count pane-scrollbars-style 4

# fill-character checks the expanded inside/outside fill cells.
$TMUX set-option -g @fill X || fail "set @fill X failed"
$TMUX set-option -wg fill-character '#{@fill}' ||
	fail "set fill-character failed"
assert_push_count fill-character 1
$TMUX set-option -wg fill-character '#{@fill}' ||
	fail "repeat fill-character failed"
assert_push_count fill-character 1
$TMUX set-option -g @fill Y || fail "set @fill Y failed"
$TMUX set-option -wg fill-character '#{@fill}' ||
	fail "re-evaluate fill-character failed"
assert_push_count fill-character 2
$TMUX set-option -wg fill-character '#{@fill}' ||
	fail "second repeat fill-character failed"
assert_push_count fill-character 2

# cursor-colour checks the expanded cursor colour.
$TMUX set-option -g @cc red || fail "set @cc red failed"
$TMUX set-option -wg cursor-colour '#{@cc}' || fail "set cursor-colour failed"
assert_push_count cursor-colour 1
cc=$($TMUX display-message -pt main:w0.0 '#{cursor_colour}')
[ "$cc" = red ] || fail "expected cursor_colour=red, got '$cc'"
$TMUX set-option -wg cursor-colour '#{@cc}' ||
	fail "repeat cursor-colour failed"
assert_push_count cursor-colour 1
$TMUX set-option -g @cc blue || fail "set @cc blue failed"
$TMUX set-option -wg cursor-colour '#{@cc}' ||
	fail "re-evaluate cursor-colour failed"
assert_push_count cursor-colour 2
cc=$($TMUX display-message -pt main:w0.0 '#{cursor_colour}')
[ "$cc" = blue ] || fail "expected cursor_colour=blue, got '$cc'"
$TMUX set-option -wg cursor-colour '#{@cc}' ||
	fail "second repeat cursor-colour failed"
assert_push_count cursor-colour 2

# after-set-option still fires when the value is unchanged.
$TMUX set-option -g @after_count '' || fail "init @after_count failed"
$TMUX set-hook -g after-set-option \
	'set-option -gF @after_count "#{@after_count}x"' ||
	fail "set-hook after-set-option failed"
$TMUX set-option -wg @foo 2 || fail "noop set -wg @foo 2 with hook failed"
assert_push_count @foo 4
wait_for_output x $TMUX show-options -gqv @after_count ||
	fail "after-set-option did not fire on no-op set-option"
$TMUX set-hook -gu after-set-option || fail "unset after-set-option failed"

# Repeatedly setting monitor-silence to the same value does not reset the timer.
$TMUX set-option -g silence-action any || fail "set silence-action failed"
$TMUX set-option -w -t main:w0 monitor-silence 2 ||
	fail "set w0 monitor-silence 2 failed"
assert_push_count monitor-silence 1
i=0
fired=0
while [ "$i" -lt 15 ]; do
	sleep 0.4
	$TMUX set-option -w -t main:w0 monitor-silence 2 ||
		fail "repeat w0 monitor-silence 2 failed"
	flag=$($TMUX display-message -pt main:w0 '#{window_silence_flag}')
	if [ "$flag" = 1 ]; then
		fired=1
		break
	fi
	i=$((i + 1))
done
[ "$fired" -eq 1 ] ||
	fail "no-op monitor-silence set reset the silence timer"
assert_push_count monitor-silence 1

exit 0
