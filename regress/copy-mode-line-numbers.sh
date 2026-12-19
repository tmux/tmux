#!/bin/sh

. ./regress-common.inc

# Read the display from an outer tmux because capture-pane on the inner
# server reads the backing grid.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
TMUX_TMPDIR=$DIR
export TMUX_TMPDIR
INNER="$TEST_TMUX -Li$$ -f/dev/null"
OUTER="$TEST_TMUX -Lo$$ -f/dev/null"

cleanup()
{
	stop_server $OUTER || exit 1
	stop_server $INNER || exit 1
	rm -rf "$DIR"
}
trap cleanup 0
trap 'exit 1' 1 2 3 15

line()
{
	row=$1
	shift
	$OUTER capture-pane -p -S "$row" -E "$row" "$@"
}

check()
{
	expected=$1
	shift
	wait_for_output "$expected" line "$@" || {
		printf 'expected: %s\nactual:   %s\n' "$expected" "$(line "$@")" >&2
		exit 1
	}
}

full=ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789wXyZ
wrapped=${full%wXyZ}ABCD
wide=界界界界界界界界界界界界界界界界界界界終
$INNER new-session -d -s inner -x 40 -y 8 \
    "printf '%s\n' '$full' '${wrapped}continued' '$wide';
    printf '\033]2;ready\007'; exec sleep 100" || exit 1
$INNER set -g status off || exit 1
$INNER set -g window-size manual || exit 1
$INNER set -w mode-keys vi || exit 1
$INNER set -w copy-mode-line-numbers absolute || exit 1
$INNER set -w copy-mode-current-match-style bg=red || exit 1
$INNER set -w copy-mode-selection-style bg=blue || exit 1
wait_for_output ready $INNER display -p '#{pane_title}' || exit 1

$OUTER new-session -d -s outer -x 40 -y 8 'exec sleep 100' || exit 1
$OUTER set -g status off || exit 1
$OUTER set -g window-size manual || exit 1
$OUTER respawn-pane -k "$INNER attach -t inner" || exit 1
wait_for_clients 1 $INNER || exit 1
check "$full" 0

$INNER copy-mode -H || exit 1
$INNER send -X history-top || exit 1
check "  1 ${full%wXyZ}" 0
$INNER send -X begin-selection || exit 1
$INNER send -X end-of-line || exit 1
check "  1 ${full#ABCD}" 0
wait_for_text "$(printf '\033[44m%s' "${full#ABCD}")" line 0 -e || exit 1
$INNER send -X copy-selection -C || exit 1
output_is "$full" $INNER show-buffer || exit 1

$INNER send -X start-of-line || exit 1
check "  1 ${full%wXyZ}" 0
# The match starts at the last visible column and extends past it.
$INNER send -X cursor-down || exit 1
$INNER send -X search-backward '9wXyZ' || exit 1
check "  1 ${full#ABCD}" 0
wait_for_text "$(printf '\033[41m9wXyZ')" line 0 -e || exit 1

# A wrapped row still has its right edge, and the last wide glyph fits.
check "  2 ${wrapped#ABCD}" 1
$INNER send -X search-forward '終' || exit 1
check "  4 ${wide#界界}" 3

$INNER send -X line-numbers-off || exit 1
check "$full" 0
$INNER send -X cancel || exit 1
check "$full" 0

# Fold controls share the horizontal viewport with line numbers.
$INNER copy-mode -H -U || exit 1
$INNER send -X history-top || exit 1
check "  1    ${full%789wXyZ}" 0
$INNER send -X begin-selection || exit 1
$INNER send -X end-of-line || exit 1
check "  1    ${full#ABCDEFG}" 0
$INNER send -X copy-selection -C || exit 1
output_is "$full" $INNER show-buffer || exit 1

# The fold gutter still pans when line numbers are off.
$INNER send -X line-numbers-off || exit 1
$INNER send -X start-of-line || exit 1
check "   ${full%XyZ}" 0
$INNER send -X end-of-line || exit 1
check "   ${full#ABC}" 0
$INNER send -X cancel || exit 1
check "$full" 0

exit 0
