#!/bin/sh

# list-keys -N lists keys in the order they were bound. A key bound again
# keeps its place, as does a default key after unbind; a new key goes last.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestLKSC$$ -f/dev/null"
$TMUX kill-server 2>/dev/null

TMP=$(mktemp)
trap "rm -f $TMP*; $TMUX kill-server 2>/dev/null" 0 1 15

$TMUX new -d || exit 1

F='#{key_table} #{key_string}'

$TMUX list-keys -N -F "$F" >$TMP.exp
[ -s $TMP.exp ] || exit 1

# -O creation is the same as the default for -N.
$TMUX list-keys -N -O creation -F "$F" >$TMP.out
cmp -s $TMP.exp $TMP.out || exit 1

# Two default prefix keys to bind again, and one that is not bound.
set -- $(awk '$1 == "prefix" && $2 ~ /^[a-z]$/ { print $2 }' $TMP.exp)
[ $# -ge 2 ] || exit 1
KEY1=$1
KEY2=$2
NEW=
for k in F12 F11 F10 F9 F8 F7 F6 F5; do
	$TMUX list-keys -T prefix -F '#{key_string}' | grep -qx "$k" && continue
	NEW=$k
	break
done
[ -n "$NEW" ] || exit 1

# In a config file: binding a key again, or unbinding and binding it, keeps
# its place, and a new key goes last.
cat <<EOF >$TMP.conf
bind -N 'again' $KEY1 display-message
unbind $KEY2
bind -N 'unbound' $KEY2 display-message
bind -N 'new' $NEW display-message
EOF
$TMUX source-file $TMP.conf || exit 1
echo "prefix $NEW" >>$TMP.exp
$TMUX list-keys -N -F "$F" >$TMP.out
cmp -s $TMP.exp $TMP.out || exit 1

# Loading the same file again changes nothing.
$TMUX source-file $TMP.conf || exit 1
$TMUX list-keys -N -F "$F" >$TMP.out
cmp -s $TMP.exp $TMP.out || exit 1

exit 0
