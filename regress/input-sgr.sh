#!/bin/sh

. ./input-common.inc

check_sgr()
{
	$TMUX capture-pane -peC -t "$1:" -S 0 -E 0 >"$TMP" || exit 1
	printf '%s\n' "$2" >"$EXP"
	cmp "$TMP" "$EXP" || fail "$1 attributes"
}

start_pane sgr-basic 20 3 '\033[1;2;3;4;5;7;8;9mA\033[22;23;24;25;27;28;29mB\n'
check_capture sgr-basic 'AB'
check_sgr sgr-basic '\033[1;2;3;4;5;7;8;9mA\033[0mB'

start_pane sgr-colour 20 3 '\033[31;42mA\033[38;5;196;48;5;22mB\033[38;2;1;2;3;48;2;4;5;6mC\033[39;49mD\n'
check_capture sgr-colour 'ABCD'
check_sgr sgr-colour \
    '\033[31m\033[42mA\033[38;5;196m\033[48;5;22mB\033[38;2;1;2;3m\033[48;2;4;5;6mC\033[39m\033[49mD'

start_pane sgr-underline 20 3 '\033[4:1mA\033[4:2mB\033[4:3mC\033[4:4mD\033[4:5mE\033[4:0mF\n'
check_capture sgr-underline 'ABCDEF'
check_sgr sgr-underline \
    '\033[4mA\033[0;4:2mB\033[0;4:3mC\033[0;4:4mD\033[0;4:5mE\033[0mF'

start_pane sgr-uscolour 20 3 '\033[58;5;45;4mA\033[58:2::10:20:30mB\033[59mC\n'
check_capture sgr-uscolour 'ABC'
check_sgr sgr-uscolour \
    '\033[4m\033[58;5;45mA\033[58;2;10;20;30mB\033[0;4mC\033[0m'

start_pane sgr-reset 20 3 '\033[90;100mA\033[0mB\033[91;101mC\033[39;49mD\n'
check_capture sgr-reset 'ABCD'
check_sgr sgr-reset \
    '\033[90m\033[100mA\033[39m\033[49mB\033[91m\033[101mC\033[39m\033[49mD'

exit $exit_status
