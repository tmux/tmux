#!/bin/sh

. ./input-common.inc

check_bytes()
{
	actual=$($TMUX display-message -p -t "$1:" '#{history_bytes}')
	if [ "$actual" != "$2" ]; then
		printf '%s\n' "$2" >"$EXP"
		printf '%s\n' "$actual" >"$TMP"
		fail "$1 compacted size"
	fi
}

fill='\033[41m\033[2K\033[38;2;1;2;3m'
scroll='\033[0m\r\n2\r\n3\r\n4'

# Appended tabs retain their width after entering history.
start_pane_history tabs 16 3 "A\\tB${scroll}"
check_raw_matches tabs \
	'C 0,1 data=\(7,7,       \) flags=TAB\[' \
	'C 0,8 data=\(1,1,B\)'

# Removing slots must compact to the same size as writing the result directly.
start_pane_history direct 16 3 "${fill}CDE${scroll}"
expected=$($TMUX display-message -p -t direct: '#{history_bytes}')
start_pane_history delete 16 3 "${fill}ABCDE\\033[1G\\033[2P${scroll}"
check_bytes delete "$expected"
check_raw_matches delete \
	'C 0,0 data=\(1,1,C\).*fg=#010203\[' \
	'C 0,2 data=\(1,1,E\).*fg=#010203\['

# Removing every extended cell must release its storage.
start_pane_history blank 16 3 "\\033[41m\\033[2K${scroll}"
expected=$($TMUX display-message -p -t blank: '#{history_bytes}')
start_pane_history remove 16 3 "${fill}ABCDE\\033[1G\\033[5P${scroll}"
check_bytes remove "$expected"

# Keep all live slots even when their offsets are not in screen order.
start_pane_history ordered 16 3 \
	"\\033[41m\\033[2K\\033[48;2;4;5;6m \\033[41;38;2;1;2;3mABC${scroll}"
expected=$($TMUX display-message -p -t ordered: '#{history_bytes}')
start_pane_history insert 16 3 \
	"${fill}ABC\\033[1G\\033[48;2;4;5;6m\\033[@${scroll}"
check_bytes insert "$expected"
check_raw_matches insert \
	'C 0,0 data=\(1,1, \).*bg=#040506\[' \
	'C 0,1 data=\(1,1,A\).*fg=#010203\[.*bg=red\[1\]' \
	'C 0,3 data=\(1,1,C\).*fg=#010203\[.*bg=red\[1\]'

# Reflow must discard the slots beyond the first split line.
start_pane_history narrow 4 1 '\033[38;2;1;2;3mABCDEFGH'
expected=$($TMUX display-message -p -t narrow: '#{history_bytes}')
start_pane_history split 8 3 '\033[38;2;1;2;3mABCDEFGH'
$TMUX resize-window -t split: -x 4 -y 1 || exit 1
check_bytes split "$expected"
check_raw_matches split \
	'C 0,0 data=\(1,1,A\).*fg=#010203\[' \
	'C 0,3 data=\(1,1,D\).*fg=#010203\[' \
	'C 1,0 data=\(1,1,E\).*fg=#010203\[' \
	'C 1,3 data=\(1,1,H\).*fg=#010203\['

exit $exit_status
