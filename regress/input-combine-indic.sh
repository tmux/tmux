#!/bin/sh

. ./input-common.inc

# Indic conjuncts (consonant, virama, consonant) and spacing marks are joined
# into one cell when unicode-cluster-wide is on (two columns) or off (one
# column). With separate, the default, each character has its own width.

KA='\340\244\225'
VIRAMA='\340\245\215'
TA='\340\244\244'
AA='\340\244\276'
LA='\340\244\262'
ANUSVARA='\340\244\202'
ZWJ='\342\200\215'
ZWNJ='\342\200\214'
ZWSP='\342\200\213'
NUKTA='\340\244\274'
ACUTE='\314\201'
SHEVA='\326\260'
TONE='\360\237\217\273'

# Fix the width of every character used, so the results do not depend on the
# platform's wcwidth(). The spacing mark is set separately below.
BASE='U+0915=1,U+0924=1,U+0932=1,U+094D=0,U+0902=0,U+093C=0'
BASE="$BASE,U+0301=0,U+05B0=0,U+1F3FB=2,U+200B=0,U+200C=0,U+200D=0"
WIDTHS="$BASE,U+093E=0"

$TMUX new-session -d -s test-setup "$INPUT_HOLD" || exit 1
$TMUX set -s codepoint-widths "$WIDTHS" || exit 1
$TMUX set -s unicode-cluster-wide on || exit 1

start_pane conjunct 10 3 "$KA$VIRAMA${TA}X"
check_capture conjunct 'क्तX'
check_cursor conjunct '3,0'
check_raw_matches conjunct \
    'C 0,0 data=\(2,9,क्त\) flags=NONE\[0\]' \
    'C 0,1 .*flags=PADDING\[[0-9a-f]+\]' \
    'C 0,2 data=\(1,1,X\) flags=NONE\[0\]'

# The vowel sign joins a cell that is already wide without widening it.
start_pane conjunct-sign 10 3 "$LA$KA$VIRAMA$TA${AA}X"
check_capture conjunct-sign 'लक्ताX'
check_cursor conjunct-sign '4,0'
check_raw_matches conjunct-sign 'C 0,1 data=\(2,12,क्ता\) flags=NONE\[0\]'

start_pane spacing-mark 10 3 "$KA${AA}X"
check_capture spacing-mark 'काX'
check_cursor spacing-mark '3,0'
check_raw_matches spacing-mark 'C 0,0 data=\(2,6,का\) flags=NONE\[0\]'

start_pane nonspacing-mark 10 3 "$KA${ANUSVARA}X"
check_capture nonspacing-mark 'कंX'
check_cursor nonspacing-mark '2,0'

# A space after the virama breaks the conjunct.
start_pane broken 10 3 "$KA$VIRAMA ${TA}X"
check_capture broken 'क् तX'
check_cursor broken '4,0'

start_pane half-form 10 3 "$KA$VIRAMA$ZWJ${TA}X"
check_cursor half-form '3,0'

# A nukta after the virama does not break the conjunct, a ZWNJ or ZWSP does.
start_pane nukta 10 3 "$KA$VIRAMA$NUKTA${TA}X\rQ"
check_capture nukta 'Q X'
check_cursor nukta '1,0'
start_pane zwnj 10 3 "$KA$VIRAMA$ZWNJ${TA}X\rQ"
check_capture zwnj 'QतX'
check_cursor zwnj '1,0'
start_pane zwsp 10 3 "$KA$VIRAMA$ZWSP${TA}X\rQ"
check_capture zwsp 'QतX'
check_cursor zwsp '1,0'

# Any extend character may follow the virama, but a vowel sign before it
# breaks the conjunct.
start_pane acute 10 3 "$KA$VIRAMA$ACUTE${TA}X\rQ"
check_capture acute 'Q X'
start_pane sheva 10 3 "$KA$VIRAMA$SHEVA${TA}X\rQ"
check_capture sheva 'Q X'
start_pane sign-virama 10 3 "$KA$AA$VIRAMA${TA}X"
check_cursor sign-virama '4,0'

# A spacing mark joins only an Indic letter, but may follow zero width
# characters in the same cell; formats must count it the same way.
start_pane digit-mark 10 3 "1${AA}X"
check_cursor digit-mark '2,0'
start_pane zwnj-mark 10 3 "$KA$ZWNJ${AA}X"
check_cursor zwnj-mark '3,0'

# A conjunct that becomes wide in the last column moves to the next line.
start_pane edge 5 3 "abcd$KA$VIRAMA${TA}X"
check_capture edge 'abcd
क्तX'
check_cursor edge '3,1'

# Some wcwidth() give spacing marks width 1: the result must be the same.
$TMUX set -s codepoint-widths "$BASE,U+093E=1" || exit 1
start_pane wide-mark 10 3 "$LA$KA$VIRAMA$TA${AA}X"
check_capture wide-mark 'लक्ताX'
check_cursor wide-mark '4,0'
check_raw_matches wide-mark 'C 0,1 data=\(2,12,क्ता\) flags=NONE\[0\]'
start_pane wide-mark-alone 10 3 "$KA${AA}X"
check_cursor wide-mark-alone '3,0'
check_raw_matches wide-mark-alone 'C 0,0 data=\(2,6,का\) flags=NONE\[0\]'
$TMUX set -s codepoint-widths "$WIDTHS" || exit 1

# Formats measure and trim the same clusters.
check_format()
{
	actual=$($TMUX display-message -p "$1")
	if [ "$actual" != "$2" ]; then
		printf "%s\n" "$2" >"$EXP"
		printf "%s\n" "$actual" >"$TMP"
		fail "format $1"
	fi
}
$TMUX set -g @text "$(printf "$LA$KA$VIRAMA$TA${AA}X")" || exit 1
check_format '#{w:@text}' 4
check_format '#{=3:@text}' 'लक्ता'
check_format '#{=2:@text}' 'ल'
check_format '#{=-3:@text}' 'क्ताX'
check_format '#{p6:@text}' 'लक्ताX  '
$TMUX set -g @mark "$(printf "1${AA}X$KA$ZWNJ${AA}X")" || exit 1
check_format '#{w:@mark}' 5

# A style inside a cluster does not split it.
$TMUX set -g @style "$(printf "a$KA$VIRAMA")#[fg=red]$(printf "${TA}b")" ||
    exit 1
check_format '#{w:@style}' 4
check_format '#{=2:@style}' 'a#[fg=red]'
check_format '#{=3:@style}' 'aक्#[fg=red]त'
check_format '#{=-1:@style}' '#[fg=red]b'

# Off: the conjunct is still one cell, but one column wide.
$TMUX set -s unicode-cluster-wide off || exit 1

start_pane narrow 10 3 "$KA$VIRAMA${TA}X"
check_capture narrow 'क्तX'
check_cursor narrow '2,0'
check_raw_matches narrow \
    'C 0,0 data=\(1,9,क्त\) flags=NONE\[0\]' \
    'C 0,1 data=\(1,1,X\) flags=NONE\[0\]'

start_pane narrow-mark 10 3 "$KA${AA}X"
check_capture narrow-mark 'काX'
check_cursor narrow-mark '2,0'
check_raw_matches narrow-mark 'C 0,0 data=\(1,6,का\) flags=NONE\[0\]'

start_pane narrow-sign 10 3 "$LA$KA$VIRAMA$TA${AA}X"
check_capture narrow-sign 'लक्ताX'
check_cursor narrow-sign '3,0'

start_pane narrow-nukta 10 3 "$KA$VIRAMA$NUKTA${TA}X\rQ"
check_capture narrow-nukta 'QX'
check_cursor narrow-nukta '1,0'

start_pane narrow-zwnj 10 3 "$KA$VIRAMA$ZWNJ${TA}X\rQ"
check_capture narrow-zwnj 'QतX'
check_cursor narrow-zwnj '1,0'

start_pane narrow-zwsp 10 3 "$KA$VIRAMA$ZWSP${TA}X\rQ"
check_capture narrow-zwsp 'QतX'
check_cursor narrow-zwsp '1,0'

start_pane narrow-acute 10 3 "$KA$VIRAMA$ACUTE${TA}X\rQ"
check_capture narrow-acute 'QX'
start_pane narrow-sign-virama 10 3 "$KA$AA$VIRAMA${TA}X\rQ"
check_capture narrow-sign-virama 'QतX'

start_pane narrow-edge 5 3 "abcd$KA$VIRAMA${TA}X"
check_capture narrow-edge 'abcdक्त
X'
check_cursor narrow-edge '1,1'

check_format '#{w:@text}' 3
check_format '#{=2:@text}' 'लक्ता'
check_format '#{p6:@text}' 'लक्ताX   '
check_format '#{w:@style}' 3
check_format '#{=2:@style}' 'aक्#[fg=red]त'
check_format '#{=-2:@style}' 'क्#[fg=red]तb'

# Several colour and attribute changes keep a cluster together, as does any
# #[] which leaves drawing in the same part of the line, but a change of
# alignment splits it.
$TMUX set -g @styles "$(printf "$KA$VIRAMA")#[fg=red]#[bold]$(printf "$TA")" ||
    exit 1
check_format '#{w:@styles}' 1
check_format '#{=1:@styles}' 'क्#[fg=red]#[bold]त'
$TMUX set -g @align "$(printf "$KA$VIRAMA")#[align=right]$(printf "$TA")" ||
    exit 1
check_format '#{w:@align}' 2
check_format '#{=1:@align}' 'क्'
check_format '#{=-1:@align}' '#[align=right]त'
$TMUX set -g @same "$(printf "$KA$VIRAMA")#[norange]$(printf "$TA")" || exit 1
check_format '#{w:@same}' 1
R='#[align=right]'
$TMUX set -g @same "$R$(printf "$KA$VIRAMA")$R$(printf "$TA")" || exit 1
check_format '#{w:@same}' 1
check_format '#{=1:@same}' '#[align=right]क्#[align=right]त'
for style in bogus list=focus list=left-marker; do
	$TMUX set -g @same "$(printf "$KA$VIRAMA")#[$style]$(printf "$TA")" ||
	    exit 1
	check_format '#{w:@same}' 1
done

# An extend character with a width, such as an emoji modifier, is not joined.
start_pane narrow-tone 10 3 "$KA${TONE}X"
check_cursor narrow-tone '4,0'
$TMUX set -g @tone "$(printf "$KA${TONE}X")" || exit 1
check_format '#{w:@tone}' 4

# Separate: tmux's usual rules, so the second consonant gets its own cell and
# the formats count each character.
$TMUX set -s unicode-cluster-wide separate || exit 1

start_pane separate 10 3 "$KA$VIRAMA${TA}X"
check_capture separate 'क्तX'
check_cursor separate '3,0'
check_raw_no_matches separate 'data=\(2,'

start_pane separate-sign 10 3 "$LA$KA$VIRAMA$TA${AA}X"
check_capture separate-sign 'लक्ताX'
check_cursor separate-sign '4,0'

check_format '#{w:@text}' 4
check_format '#{p6:@text}' 'लक्ताX  '

$TMUX set -su unicode-cluster-wide || exit 1
[ "$($TMUX show -sv unicode-cluster-wide)" = separate ] || exit 1

exit $exit_status
