#!/bin/sh

# list-keys output must give the same key bindings when it is loaded again. An
# argument with a trailing semicolon has to be escaped or it is treated as the
# end of the command.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
$TMUX kill-server 2>/dev/null

IN=$(mktemp)
OUT=$(mktemp)
OUT2=$(mktemp)
trap "$TMUX kill-server 2>/dev/null; rm -f $IN $OUT $OUT2" 0 1 15

$TMUX new-session -d || exit 1

cat <<'EOF' >$IN
bind-key -T test a { send-keys "select 1;" Enter }
bind-key -T test b { send-keys ";" }
bind-key -T test c { send-keys ";;" }
bind-key -T test d { send-keys 'x\;' }
bind-key -T test e { send-keys "a;b" ; send-keys "c;" ; send-keys d }
bind-key -T test f { display-message -F "x;" }
bind-key -T test g { display-popup -T ";" true }
bind-key -T test h { if-shell -F 1 { send-keys "y;" Enter } }
EOF
$TMUX source-file $IN || exit 1
$TMUX list-keys -T test >$OUT || exit 1
[ $(wc -l <$OUT) -eq 8 ] || exit 1

$TMUX unbind-key -a -T test || exit 1
$TMUX source-file $OUT || exit 1
$TMUX list-keys -T test >$OUT2 || exit 1
cmp $OUT $OUT2 || exit 1

$TMUX list-keys -T test a | grep -Fq 'send-keys "select 1\\;" Enter' || exit 1

exit 0
