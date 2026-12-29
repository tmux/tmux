. ./regress-common.inc

# Shared setup for the image-*-noflash.sh tests: each drives some mouse or
# keyboard interaction that must not retransmit an unrelated pane's image,
# checked by counting DCS (\033P) sequences in the client's raw output.

. ./image-common.inc

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

# A small, distinctive 26x26-pixel SIXEL raster, used across these tests as a
# stand-in image whose retransmission (or lack of it) is being checked for.
SIXEL_HEADER='\033Pq"1;1;26;26#0;2;100;100;100#0!26~-!26~-!26~-!26~-!26B\033\\'

cleanup()
{
	stop_server $TMUX || exit 1
	stop_server $TMUX2 || exit 1
}
fail()
{
	echo "$*" >&2
	cleanup
	exit 1
}

cleanup

TMP=$(mktemp)
trap "cleanup; rm -f $TMP" 0 1 15

# Sanity check: the image reached the client at all.
assert_image_reached()
{
	wait_until grep -qa '"1;1;26;26' "$TMP" ||
	    fail "sanity: image never reached the client"
}

# assert_no_retransmit CONTEXT - no DCS sequence should have been sent since
# $TMP was last cleared. Expected to fail before the fix each test guards -
# see that test's header comment.
assert_no_retransmit()
{
	[ -s "$TMP" ] || fail "no client output $1"
	if grep -aqE "$(printf '\033P')[0-9;]*q" "$TMP"; then
		fail "image was retransmitted $1"
	elif [ "$?" -ne 1 ]; then
		fail "could not check client output $1"
	fi
}
