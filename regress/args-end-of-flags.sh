#!/bin/sh

. ./regress-common.inc

# A -- which ends the flags must be kept when a command is turned back into a
# string, or an argument starting with - will be taken as a flag when the string
# is parsed again. This happens for list-keys output and for the commands in a
# menu.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

IN=$(mktemp)
OUT=$(mktemp)
OUT2=$(mktemp)

cleanup()
{
	$TMUX kill-server >/dev/null 2>&1
	$TMUX2 kill-server >/dev/null 2>&1
	rm -f $IN $OUT $OUT2
}
fail()
{
	echo "$*" >&2
	cleanup
	exit 1
}
trap cleanup 0 1 15

$TMUX new-session -d -s inner -x 80 -y 24 'sleep 100' || fail "no session"

cat <<'EOF' >$IN
bind-key -T test a { send-keys -l -- -v }
bind-key -T test b { send-keys -- -5 Enter }
bind-key -T test c { display-message -- "#{pane_title}" }
bind-key -T test d { if-shell -F 1 { set-buffer -b x -- --help } }
bind-key -T test e { choose-tree -y -- -Z }
bind-key -T test f { send-keys -l -- -- }
bind-key -T test g { send-keys -l - }
bind-key -T test h { send-keys x -- -y }
EOF
$TMUX source-file $IN || fail "source failed"
$TMUX list-keys -T test >$OUT || fail "list-keys failed"
[ $(wc -l <$OUT) -eq 8 ] || fail "wrong number of keys"

$TMUX unbind-key -a -T test || fail "unbind-key failed"
$TMUX source-file $OUT || fail "source of list-keys output failed"
$TMUX list-keys -T test >$OUT2 || fail "second list-keys failed"
cmp $OUT $OUT2 || fail "keys changed"

grep -Fq 'send-keys -l -- -v' $OUT || fail "a: -- missing"
grep -Fq 'send-keys -- -5 Enter' $OUT || fail "b: -- missing"
grep -Fq 'display-message -- "#{pane_title}"' $OUT || fail "c: -- missing"
grep -Fq 'set-buffer -b x -- --help' $OUT || fail "d: -- missing"
grep -Fq 'send-keys -l -- --' $OUT || fail "f: -- missing"
grep -Eq 'send-keys -l -$' $OUT || fail "g: -- added"
grep -Fq 'send-keys x -- -y' $OUT || fail "h: arguments changed"

# Now a menu command where the argument only starts with - once it has been
# expanded.
$TMUX2 new-session -d -x 80 -y 24 "$TMUX attach -t inner" ||
	fail "no outer session"
wait_for_clients 1 $TMUX || fail "inner client did not attach"
cat <<'EOF' >$IN
set-option -g @line "-rw-r--r-- 1 file"
display-menu Copy c { set-buffer -b menu -- "#{q:@line}" }
EOF
$TMUX source-file $IN || fail "display-menu failed"
wait_for_text "Copy" $TMUX2 capture-pane -p || fail "menu did not open"
$TMUX2 send-keys c || fail "send-keys failed"
wait_for_output "-rw-r--r-- 1 file" $TMUX show-buffer -b menu 2>/dev/null ||
	fail "menu command did not set buffer"

cleanup
exit 0
