#!/bin/sh
# The tests of the Windows layer that need no Windows: the path translation
# and the built-in terminal description (checked against the real ncurses,
# 6.4 or later). Run from the top of the source tree on any Unix:
#   sh regress/win32/unix-tests.sh
# NCURSES=/prefix picks an ncurses outside the default paths.
set -e
: "${CC:=cc}"
OUT=${TMPDIR:-/tmp}/tmux-win32-tests.$$
mkdir -p "$OUT"
trap 'rm -rf "$OUT"' 0

$CC -Wall -Wextra -o "$OUT/path-test" regress/win32/path-test.c \
    compat/win32-path.c
"$OUT/path-test"

R="-Dsetupterm=w_setupterm -Ddel_curterm=w_del_curterm"
R="$R -Dtigetstr=w_tigetstr -Dtigetnum=w_tigetnum"
R="$R -Dtigetflag=w_tigetflag -Dtiparm_s=w_tiparm_s -Dcur_term=w_cur_term"
if [ -n "$NCURSES" ]; then
	NCFLAGS="-I$NCURSES/include -L$NCURSES/lib"
	TERMINFO=$NCURSES/share/terminfo
	export TERMINFO
fi
$CC -Wall -Wextra $R -c compat/win32-term.c -o "$OUT/win32-term.o"
$CC -Wall -Wextra $NCFLAGS -o "$OUT/term-test" regress/win32/term-test.c \
    "$OUT/win32-term.o" -lncurses
"$OUT/term-test" xterm-256color tmux-256color screen-256color linux vt100 \
    rxvt-unicode-256color xterm-kitty alacritty wezterm ansi vt220
