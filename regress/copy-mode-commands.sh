#!/bin/sh

. ./regress-common.inc

# Exercise the broad non-mouse copy-mode command surface: navigation, search,
# jumps, state toggles, line/end-of-line copies, append, and pipe variants.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
TMUX_TMPDIR=$DIR
export TMUX_TMPDIR
TMUX="$TEST_TMUX -Ltest$$ -f/dev/null"

fail()
{
	echo "$*" >&2
	exit 1
}

cleanup()
{
	stop_server $TMUX || exit 1
	rm -rf "$DIR"
}
trap cleanup 0 1 15

x()
{
	$TMUX send-keys -t copy:0 -X "$@" || fail "copy command failed: $*"
}

wait_mode()
{
	wait_for_output "$1" $TMUX display -p -t copy:0 '#{pane_in_mode}' ||
	    fail "expected pane_in_mode $1"
}

check_buffer()
{
	printf '%s' "$1" >"$DIR/expected"
	shift
	$TMUX save-buffer "$@" "$DIR/actual" || exit 1
	cmp "$DIR/expected" "$DIR/actual" || fail "$command: incorrect buffer"
}

fresh()
{
	$TMUX copy-mode -t copy:0 || exit 1
	wait_mode 1
	x history-top
	x start-of-line
}

select_text()
{
	fresh
	x back-to-indentation
	x begin-selection
	x cursor-right
	x cursor-right
}

$TMUX new-session -d -s copy -x40 -y8 '
	printf "  line-00 \033]8;;https://example.com/\007needle\033]8;;\007"
	printf " (a[b]c) end\n"
	i=1
	while [ "$i" -lt 40 ]; do
		printf "  line-%02d needle (a[b]c) end\n" "$i"
		i=$((i + 1))
	done
	printf "\nparagraph two needle\n\nparagraph three\n"
	printf "\033]133;A\007prompt-one\n\033]133;C\007output-one\n"
	printf "\033]133;A\007prompt-two\n\033]133;C\007output-two\n"
	printf "\033]2;ready\007"
	exec sleep 100' || exit 1
$TMUX set-option -g status off || exit 1
$TMUX set-option -w mode-keys emacs || exit 1
wait_for_output ready $TMUX display -p '#{pane_title}' || exit 1

# Check the linked word and the match at the cursor.
first='  line-00 needle (a[b]c) end'
fresh
$TMUX send-keys -N 10 -X cursor-right || exit 1
fmt='#{copy_cursor_word}|#{copy_cursor_line}|#{copy_cursor_hyperlink}'
output_is "needle|$first|https://example.com/" $TMUX display -p "$fmt" ||
    fail "incorrect copy-mode cursor formats"
x start-of-line
x search-forward needle
output_is needle $TMUX display -p '#{search_match}' || fail "incorrect match"
x start-of-line

# Exercise movement commands before marking a position and resizing.
for command in back-to-indentation bottom-line top-line middle-line \
    cursor-centre-vertical cursor-centre-horizontal end-of-line history-bottom \
    history-top halfpage-down halfpage-up page-down page-up next-paragraph \
    previous-paragraph next-matching-bracket previous-matching-bracket; do
	x "$command"
done
x goto-line 15

x search-backward-text ree
x set-mark
x cursor-down
$TMUX resize-window -t copy:0 -x10 || exit 1
x jump-to-mark
mark=$($TMUX display-message -p -t copy:0 \
    '#{copy_cursor_x}:#{copy_cursor_line}') || exit 1
[ "$mark" = '2:three' ] || fail "mark after resize: '$mark'"
$TMUX resize-window -t copy:0 -x40 || exit 1

# OSC 133 prompt and output markers support shell-integration navigation.
x history-top
x next-prompt
case "$($TMUX display-message -p -t copy:0 '#{copy_cursor_line}')" in
*prompt-one*) ;;
*) fail "next-prompt did not find prompt-one" ;;
esac
x next-prompt
x previous-prompt
case "$($TMUX display-message -p -t copy:0 '#{copy_cursor_line}')" in
*prompt-one*) ;;
*) fail "previous-prompt did not return to prompt-one" ;;
esac
x next-prompt -o
case "$($TMUX display-message -p -t copy:0 '#{copy_cursor_line}')" in
*output-one*) ;;
*) fail "next-prompt -o did not find output-one" ;;
esac

# Character jumps remember their direction and character for repeat/reverse.
x jump-forward e
x jump-again
x jump-reverse
x jump-backward e
x jump-to-forward e
x jump-to-backward e

# Direct, text and incremental searches cover both directions and the saved
# search used by again/reverse.
x search-forward needle
x search-again
x search-reverse
x search-backward needle
x search-forward-text needle
x search-backward-text needle
x search-forward-incremental '=needle'
x search-forward-incremental '+needle'
x search-backward-incremental '=needle'
x search-backward-incremental '-needle'

# Stateful display and behaviour toggles.
for command in rectangle-on rectangle-off rectangle-toggle \
    line-numbers-on line-numbers-off line-numbers-toggle \
    refresh-on refresh-now refresh-off refresh-toggle \
    scroll-exit-on scroll-exit-off scroll-exit-toggle toggle-position; do
	x "$command"
done
wait_mode 1
x cancel
wait_mode 0

# Start inside the line to distinguish whole-line and end-of-line copies.
for command in copy-line copy-end-of-line copy-line-and-cancel \
    copy-end-of-line-and-cancel copy-selection-and-cancel; do
	$TMUX set-buffer sentinel || exit 1
	fresh
	x back-to-indentation
	if [ "$command" = copy-selection-and-cancel ]; then
		x select-line
	fi
	x "$command"
	case "$command" in
	copy-end-*) check_buffer "${first#  }" ;;
	*) check_buffer "$first" ;;
	esac
	case "$command" in
	*-and-cancel) wait_mode 0 ;;
	*) x cancel ;;
	esac
done

$TMUX set-buffer sentinel || exit 1
select_text
x copy-selection-and-cancel
wait_mode 0
check_buffer li

# Append operates on the most recent automatic buffer. Save its name
# before the append replaces it.
for command in append-selection append-selection-and-cancel; do
	$TMUX set-buffer prefix || exit 1
	buffer=$($TMUX list-buffers -F '#{buffer_name}' | head -1)
	[ -n "$buffer" ] || exit 1
	select_text
	x "$command"
	check_buffer prefixli -b "$buffer"
	if [ "$command" = append-selection ]; then
		x cancel
	else
		wait_mode 0
	fi
done

# Give each pipe job a separate file so earlier output cannot satisfy it.
for command in copy-pipe-line copy-pipe-line-and-cancel \
    copy-pipe-end-of-line copy-pipe-end-of-line-and-cancel \
    copy-pipe-no-clear pipe-no-clear copy-pipe pipe \
    copy-pipe-and-cancel pipe-and-cancel; do
	$TMUX set-buffer sentinel || exit 1
	case "$command" in
	*-line*)
		fresh
		x back-to-indentation
		expected=$first
		;;
	*)
		select_text
		expected=li
		;;
	esac
	case "$command" in
	*-end-of-line*) expected=${first#  } ;;
	esac
	x "$command" "cat >$DIR/$command"
	printf '%s' "$expected" >"$DIR/expected"
	wait_until cmp -s "$DIR/expected" "$DIR/$command" ||
	    fail "$command: incorrect pipe output"
	case "$command" in
	copy-*) check_buffer "$expected" ;;
	*) check_buffer sentinel ;;
	esac
	case "$command" in
	*-and-cancel) wait_mode 0 ;;
	*-no-clear)
		output_is 1 $TMUX display -p '#{selection_present}' ||
		    fail "$command cleared selection"
		x cancel
		;;
	*) x cancel ;;
	esac
done

# Commands which cancel on downward movement have separate handlers.
fresh
x history-bottom
x bottom-line
x cursor-down-and-cancel
wait_mode 0
fresh
x history-bottom
x halfpage-down-and-cancel
wait_mode 0
fresh
x history-bottom
x page-down-and-cancel
wait_mode 0
fresh
x history-bottom
x bottom-line
x scroll-down-and-cancel
wait_mode 0

$TMUX has-session -t copy || fail "server died during copy-mode commands"
exit 0
