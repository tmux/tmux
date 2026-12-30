#!/bin/sh

. ./input-common.inc

# History is compacted once tmux is idle, so keep a pane with the expected
# result and wait until both have been compacted to the same size.
start_expected()
{
	$TMUX new-session -d -x "$2" -y "$3" -s "$1" \
	    "printf '$4'; printf '\\033]2;input-ready\\007'; $INPUT_HOLD" ||
	    exit 1
	wait_for_output input-ready $TMUX display-message -p -t "$1:" \
	    '#{pane_title}' || exit 1
}

history_bytes()
{
	$TMUX display-message -p -t "$1:" '#{history_bytes}'
}

# The allocations can match before the idle pass clears NEEDS_COMPACT.
compacted()
{
	capture_raw "$1" | awk '
	    $1 == "L" && $2 == 0 && $3 == "(-)" && !/NEEDS_COMPACT/ { ok = 1 }
	    END { exit !ok }' || return 1
	[ "$(history_bytes "$1")" = "$(history_bytes "$2")" ]
}

check_bytes()
{
	if ! wait_until compacted "$1" "$2"; then
		history_bytes "$2" >"$EXP"
		history_bytes "$1" >"$TMP"
		fail "$1 compacted size"
	fi
	$TMUX kill-session -t "=$2"
}

fill='\033[41m\033[2K\033[38;2;1;2;3m'
scroll='\033[0m\r\n2\r\n3\r\n4'

# Appended tabs retain their width after entering history.
start_pane_history tabs 16 3 "A\\tB${scroll}"
wait_for_text '9/9' capture_raw tabs || exit 1
check_raw_matches tabs \
	'C 0,1 data=\(7,7,       \) flags=TAB\[' \
	'C 0,8 data=\(1,1,B\)'

# Removing slots must compact to the same size as writing the result directly.
start_expected direct 16 3 "${fill}CDE${scroll}"
start_pane_history delete 16 3 "${fill}ABCDE\\033[1G\\033[2P${scroll}"
check_bytes delete direct
check_raw_matches delete \
	'C 0,0 data=\(1,1,C\).*fg=#010203\[' \
	'C 0,2 data=\(1,1,E\).*fg=#010203\['

# Removing every extended cell must release its storage.
start_expected blank 16 3 "\\033[41m\\033[2K${scroll}"
start_pane_history remove 16 3 "${fill}ABCDE\\033[1G\\033[5P${scroll}"
check_bytes remove blank

# Keep all live slots even when their offsets are not in screen order.
start_expected ordered 16 3 \
	"\\033[41m\\033[2K\\033[48;2;4;5;6m \\033[41;38;2;1;2;3mABC${scroll}"
start_pane_history insert 16 3 \
	"${fill}ABC\\033[1G\\033[48;2;4;5;6m\\033[@${scroll}"
check_bytes insert ordered
check_raw_matches insert \
	'C 0,0 data=\(1,1, \).*bg=#040506\[' \
	'C 0,1 data=\(1,1,A\).*fg=#010203\[.*bg=red\[1\]' \
	'C 0,3 data=\(1,1,C\).*fg=#010203\[.*bg=red\[1\]'

# Reflow must discard the slots beyond the first split line.
start_expected narrow 4 1 '\033[38;2;1;2;3mABCDEFGH'
start_pane_history split 8 3 '\033[38;2;1;2;3mABCDEFGH'
$TMUX resize-window -t split: -x 4 -y 1 || exit 1
check_bytes split narrow
check_raw_matches split \
	'C 0,0 data=\(1,1,A\).*fg=#010203\[' \
	'C 0,3 data=\(1,1,D\).*fg=#010203\[' \
	'C 1,0 data=\(1,1,E\).*fg=#010203\[' \
	'C 1,3 data=\(1,1,H\).*fg=#010203\['

exit $exit_status
