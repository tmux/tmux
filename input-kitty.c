/* $OpenBSD$ */

/*
 * Copyright (c) 2026 Michael Grant <mgrant@grant.org>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING
 * OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include <sys/types.h>
#include <string.h>
#include "tmux.h"

/* Track pane keyboard state and encode keys for applications. */

struct input_kitty_key {
	key_code	 key;
	u_int		 number;
	char		 final;
};

static const struct input_kitty_key input_kitty_keys[] = {
	{ C0_ESC, 27, 'u' },
	{ C0_CR, 13, 'u' },
	{ C0_HT, 9, 'u' },
	{ KEYC_BSPACE, 127, 'u' },
	{ KEYC_IC, 2, '~' },
	{ KEYC_DC, 3, '~' },
	{ KEYC_LEFT|KEYC_CURSOR, 1, 'D' },
	{ KEYC_RIGHT|KEYC_CURSOR, 1, 'C' },
	{ KEYC_UP|KEYC_CURSOR, 1, 'A' },
	{ KEYC_DOWN|KEYC_CURSOR, 1, 'B' },
	{ KEYC_PPAGE, 5, '~' },
	{ KEYC_NPAGE, 6, '~' },
	{ KEYC_HOME, 1, 'H' },
	{ KEYC_END, 1, 'F' },
	{ KEYC_F1, 1, 'P' },
	{ KEYC_F2, 1, 'Q' },
	{ KEYC_F3, 13, '~' },
	{ KEYC_F4, 1, 'S' },
	{ KEYC_F5, 15, '~' },
	{ KEYC_F6, 17, '~' },
	{ KEYC_F7, 18, '~' },
	{ KEYC_F8, 19, '~' },
	{ KEYC_F9, 20, '~' },
	{ KEYC_F10, 21, '~' },
	{ KEYC_F11, 23, '~' },
	{ KEYC_F12, 24, '~' },
	{ KEYC_CAPSLOCK, 57358, 'u' },
	{ KEYC_SCROLLLOCK, 57359, 'u' },
	{ KEYC_NUMLOCK, 57360, 'u' },
	{ KEYC_PRINTSCREEN, 57361, 'u' },
	{ KEYC_PAUSE, 57362, 'u' },
	{ KEYC_MENU, 57363, 'u' },
	{ KEYC_F13, 57376, 'u' },
	{ KEYC_F14, 57377, 'u' },
	{ KEYC_F15, 57378, 'u' },
	{ KEYC_F16, 57379, 'u' },
	{ KEYC_F17, 57380, 'u' },
	{ KEYC_F18, 57381, 'u' },
	{ KEYC_F19, 57382, 'u' },
	{ KEYC_F20, 57383, 'u' },
	{ KEYC_F21, 57384, 'u' },
	{ KEYC_F22, 57385, 'u' },
	{ KEYC_F23, 57386, 'u' },
	{ KEYC_F24, 57387, 'u' },
	{ KEYC_F25, 57388, 'u' },
	{ KEYC_F26, 57389, 'u' },
	{ KEYC_F27, 57390, 'u' },
	{ KEYC_F28, 57391, 'u' },
	{ KEYC_F29, 57392, 'u' },
	{ KEYC_F30, 57393, 'u' },
	{ KEYC_F31, 57394, 'u' },
	{ KEYC_F32, 57395, 'u' },
	{ KEYC_F33, 57396, 'u' },
	{ KEYC_F34, 57397, 'u' },
	{ KEYC_F35, 57398, 'u' },
	{ KEYC_KP_ZERO|KEYC_KEYPAD, 57399, 'u' },
	{ KEYC_KP_ONE|KEYC_KEYPAD, 57400, 'u' },
	{ KEYC_KP_TWO|KEYC_KEYPAD, 57401, 'u' },
	{ KEYC_KP_THREE|KEYC_KEYPAD, 57402, 'u' },
	{ KEYC_KP_FOUR|KEYC_KEYPAD, 57403, 'u' },
	{ KEYC_KP_FIVE|KEYC_KEYPAD, 57404, 'u' },
	{ KEYC_KP_SIX|KEYC_KEYPAD, 57405, 'u' },
	{ KEYC_KP_SEVEN|KEYC_KEYPAD, 57406, 'u' },
	{ KEYC_KP_EIGHT|KEYC_KEYPAD, 57407, 'u' },
	{ KEYC_KP_NINE|KEYC_KEYPAD, 57408, 'u' },
	{ KEYC_KP_PERIOD|KEYC_KEYPAD, 57409, 'u' },
	{ KEYC_KP_SLASH|KEYC_KEYPAD, 57410, 'u' },
	{ KEYC_KP_STAR|KEYC_KEYPAD, 57411, 'u' },
	{ KEYC_KP_MINUS|KEYC_KEYPAD, 57412, 'u' },
	{ KEYC_KP_PLUS|KEYC_KEYPAD, 57413, 'u' },
	{ KEYC_KP_ENTER|KEYC_KEYPAD, 57414, 'u' },
	{ KEYC_KP_EQUAL|KEYC_KEYPAD, 57415, 'u' },
	{ KEYC_KP_SEPARATOR|KEYC_KEYPAD, 57416, 'u' },
	{ KEYC_KP_LEFT|KEYC_KEYPAD, 57417, 'u' },
	{ KEYC_KP_RIGHT|KEYC_KEYPAD, 57418, 'u' },
	{ KEYC_KP_UP|KEYC_KEYPAD, 57419, 'u' },
	{ KEYC_KP_DOWN|KEYC_KEYPAD, 57420, 'u' },
	{ KEYC_KP_PPAGE|KEYC_KEYPAD, 57421, 'u' },
	{ KEYC_KP_NPAGE|KEYC_KEYPAD, 57422, 'u' },
	{ KEYC_KP_HOME|KEYC_KEYPAD, 57423, 'u' },
	{ KEYC_KP_END|KEYC_KEYPAD, 57424, 'u' },
	{ KEYC_KP_IC|KEYC_KEYPAD, 57425, 'u' },
	{ KEYC_KP_DC|KEYC_KEYPAD, 57426, 'u' },
	{ KEYC_KP_BEGIN|KEYC_KEYPAD, 57427, '~' },
	{ KEYC_MEDIA_PLAY, 57428, 'u' },
	{ KEYC_MEDIA_PAUSE, 57429, 'u' },
	{ KEYC_MEDIA_PLAYPAUSE, 57430, 'u' },
	{ KEYC_MEDIA_REVERSE, 57431, 'u' },
	{ KEYC_MEDIA_STOP, 57432, 'u' },
	{ KEYC_MEDIA_FASTFORWARD, 57433, 'u' },
	{ KEYC_MEDIA_REWIND, 57434, 'u' },
	{ KEYC_MEDIA_NEXT, 57435, 'u' },
	{ KEYC_MEDIA_PREVIOUS, 57436, 'u' },
	{ KEYC_MEDIA_RECORD, 57437, 'u' },
	{ KEYC_VOLUME_DOWN, 57438, 'u' },
	{ KEYC_VOLUME_UP, 57439, 'u' },
	{ KEYC_VOLUME_MUTE, 57440, 'u' },
	{ KEYC_LEFT_SHIFT, 57441, 'u' },
	{ KEYC_LEFT_CTRL, 57442, 'u' },
	{ KEYC_LEFT_ALT, 57443, 'u' },
	{ KEYC_LEFT_SUPER, 57444, 'u' },
	{ KEYC_LEFT_HYPER, 57445, 'u' },
	{ KEYC_LEFT_META, 57446, 'u' },
	{ KEYC_RIGHT_SHIFT, 57447, 'u' },
	{ KEYC_RIGHT_CTRL, 57448, 'u' },
	{ KEYC_RIGHT_ALT, 57449, 'u' },
	{ KEYC_RIGHT_SUPER, 57450, 'u' },
	{ KEYC_RIGHT_HYPER, 57451, 'u' },
	{ KEYC_RIGHT_META, 57452, 'u' },
	{ KEYC_ISO_LEVEL3_SHIFT, 57453, 'u' },
	{ KEYC_ISO_LEVEL5_SHIFT, 57454, 'u' },

	/* Accept alternate encodings after the preferred ones above. */
	{ KEYC_HOME, 7, '~' },
	{ KEYC_END, 8, '~' },
	{ KEYC_F1, 11, '~' },
	{ KEYC_F2, 12, '~' },
	{ KEYC_F4, 14, '~' },
	{ KEYC_MENU, 29, '~' },
	{ KEYC_KP_BEGIN|KEYC_KEYPAD, 1, 'E' },
	{ KEYC_KP_BEGIN|KEYC_KEYPAD, 57427, 'u' }
};

/* Return the modifier bit carried by a modifier's own press. */
u_int
input_kitty_modifier(key_code key)
{
	switch (key & KEYC_MASK_KEY) {
	case KEYC_LEFT_SHIFT:
	case KEYC_RIGHT_SHIFT:
		return (KITTY_MOD_SHIFT);
	case KEYC_LEFT_CTRL:
	case KEYC_RIGHT_CTRL:
		return (KITTY_MOD_CTRL);
	case KEYC_LEFT_ALT:
	case KEYC_RIGHT_ALT:
		return (KITTY_MOD_ALT);
	case KEYC_LEFT_SUPER:
	case KEYC_RIGHT_SUPER:
		return (KITTY_MOD_SUPER);
	case KEYC_LEFT_HYPER:
	case KEYC_RIGHT_HYPER:
		return (KITTY_MOD_HYPER);
	case KEYC_LEFT_META:
	case KEYC_RIGHT_META:
		return (KITTY_MOD_META);
	}
	return (0);
}

/* Decode a functional key, leaving ordinary Unicode to the caller. */
key_code
input_kitty_key(u_int number, char final)
{
	const struct input_kitty_key	*ikk;
	u_int				 i;

	if (final == 'u' &&
	    number >= 32 &&
	    number != 127 &&
	    (number < 57344 || number > 63743)) {
		return (KEYC_NONE);
	}
	for (i = 0; i < nitems(input_kitty_keys); i++) {
		ikk = &input_kitty_keys[i];
		if (ikk->number == number && ikk->final == final)
			return (ikk->key);
	}
	if (final == 'u')
		return (KEYC_NONE);
	return (KEYC_UNKNOWN);
}

/* Clear both keyboard stacks. */
void
input_kitty_reset(struct screen *s)
{
	memset(&s->kitty_keys, 0, sizeof s->kitty_keys);
	memset(&s->saved_kitty_keys, 0, sizeof s->saved_kitty_keys);
}

/* Exchange the keyboard stacks when switching screens. */
void
input_kitty_swap(struct screen *s)
{
	struct kitty_key_state	tmp;

	memcpy(&tmp, &s->kitty_keys, sizeof tmp);
	memcpy(&s->kitty_keys, &s->saved_kitty_keys, sizeof tmp);
	memcpy(&s->saved_kitty_keys, &tmp, sizeof tmp);
}

/* Apply a keyboard mode change from the application. */
void
input_kitty_set(struct screen *s, u_int flags, enum kitty_key_action action)
{
	flags &= KITTY_KEY_SUPPORTED;
	if (action == KITTY_KEY_ENABLE)
		s->kitty_keys.flags |= flags;
	else if (action == KITTY_KEY_DISABLE)
		s->kitty_keys.flags &= ~flags;
	else
		s->kitty_keys.flags = flags;
}

/* Save the current flags and enable the requested enhancements. */
void
input_kitty_push(struct screen *s, u_int flags)
{
	struct kitty_key_state	*kks = &s->kitty_keys;

	/* Evict the oldest saved mode when the stack is full. */
	if (kks->nstack == nitems(kks->stack)) {
		kks->nstack--;
		memmove(kks->stack, kks->stack + 1,
		    kks->nstack * sizeof *kks->stack);
	}
	kks->stack[kks->nstack++] = kks->flags;
	kks->flags = flags & KITTY_KEY_SUPPORTED;
}

/* Restore saved flags, or clear them when the stack is exhausted. */
void
input_kitty_pop(struct screen *s, u_int count)
{
	struct kitty_key_state	*kks = &s->kitty_keys;

	if (count == 0)
		return;
	if (count > kks->nstack) {
		kks->flags = 0;
		kks->nstack = 0;
		return;
	}
	kks->nstack -= count;
	kks->flags = kks->stack[kks->nstack];
}

/* Convert tmux modifiers to the Kitty wire value. */
static u_int
input_kitty_modifiers(key_code key)
{
	u_int	modifiers = 1;

	if (key & KEYC_SHIFT)
		modifiers += KITTY_MOD_SHIFT;
	if (key & KEYC_META)
		modifiers += KITTY_MOD_ALT;
	if (key & KEYC_CTRL)
		modifiers += KITTY_MOD_CTRL;
	if (key & KEYC_SUPER)
		modifiers += KITTY_MOD_SUPER;
	if (key & KEYC_HYPER)
		modifiers += KITTY_MOD_HYPER;
	return (modifiers);
}

/* Find the Kitty encoding for a function key. */
static const struct input_kitty_key *
input_kitty_lookup(key_code key)
{
	key_code	lookup;
	u_int		i;

	if (!KEYC_IS_SPECIAL(key) && (key & KEYC_MASK_KEY) >= 32)
		return (NULL);
	lookup = key & (KEYC_MASK_KEY|KEYC_KEYPAD);
	for (i = 0; i < nitems(input_kitty_keys); i++) {
		if ((input_kitty_keys[i].key & ~KEYC_CURSOR) == lookup)
			return (&input_kitty_keys[i]);
	}
	return (NULL);
}

/* Write associated text when the application expects ordinary text. */
static int
input_kitty_write_text(struct bufferevent *bev, struct key_event *event)
{
	struct kitty_key	*kk;
	struct utf8_data	 ud;
	const char		*p, *end;
	u_int			 number;

	if (event == NULL || event->buf == NULL || !event->kitty.valid)
		return (-1);
	kk = &event->kitty;
	if (kk->text_size == 0 || (kk->modifiers & ~KITTY_MOD_TEXT))
		return (-1);

	/* The decoder validated this colon-separated list. */
	p = event->buf + kk->text_offset;
	end = p + kk->text_size;
	while (p != end) {
		number = 0;
		while (p != end && *p != ':') {
			number = (number * 10) + (*p - '0');
			p++;
		}
		utf8_fromwc(number, &ud);
		bufferevent_write(bev, ud.data, ud.size);
		if (p != end)
			p++;
	}
	return (0);
}

/* Encode a key using the enhancements requested by the application. */
int
input_key_kitty(struct screen *s, struct bufferevent *bev, key_code key,
    struct key_event *event)
{
	const struct input_kitty_key	*ikk;
	struct kitty_key		*kk = NULL;
	struct utf8_data		 ud;
	int				 wc, result;
	key_code			 modifiers, onlykey;
	u_int				 flags, number, modifier, shifted = 0;
	u_int				 base = 0, text;
	const char			*textp = NULL;
	char				 tmp[64], textbuf[16], final = 'u';
	size_t				 size, text_size = 0;

	flags = s->kitty_keys.flags;
	if (KEYC_IS_MODIFIER(key) && (~flags & KITTY_KEY_REPORT_ALL))
		return (0);
	if ((flags & (KITTY_KEY_DISAMBIGUATE|KITTY_KEY_REPORT_ALL)) == 0) {
		result = input_kitty_write_text(bev, event);
		return (result);
	}
	if (event != NULL && event->buf != NULL && event->kitty.valid)
		kk = &event->kitty;
	if (kk != NULL &&
	    (flags & (KITTY_KEY_REPORT_ALL|KITTY_KEY_TEXT)) ==
	    (KITTY_KEY_REPORT_ALL|KITTY_KEY_TEXT)) {
		textp = event->buf + kk->text_offset;
		text_size = kk->text_size;
	}
	if ((key & KEYC_MASK_KEY) == KEYC_BTAB)
		key = C0_HT|(key & ~KEYC_MASK_KEY)|KEYC_SHIFT;

	modifiers = key &
	    (KEYC_SHIFT|KEYC_META|KEYC_CTRL|KEYC_SUPER|KEYC_HYPER);
	ikk = input_kitty_lookup(key);
	if (ikk != NULL) {
		/* Keep unmodified keys usable after a crash. */
		if ((flags & KITTY_KEY_REPORT_ALL) == 0 &&
		    modifiers == 0 &&
		    (ikk->key == C0_CR || ikk->key == C0_HT ||
		     ikk->key == KEYC_BSPACE)) {
			return (-1);
		}
		number = ikk->number;
		modifier = input_kitty_modifiers(key);
		final = ikk->final;
		if (kk != NULL && (flags & KITTY_KEY_REPORT_ALL))
			modifier = kk->modifiers + 1;
		if (KEYC_IS_MODIFIER(key))
			modifier = ((modifier - 1)|input_kitty_modifier(key)) + 1;
		goto encode;
	}

	if ((flags & KITTY_KEY_REPORT_ALL) == 0 &&
	    (modifiers & (KEYC_META|KEYC_CTRL|KEYC_SUPER|KEYC_HYPER)) == 0) {
		result = input_kitty_write_text(bev, event);
		return (result);
	}

	/* Retain the original layout and text for client keys. */
	if (kk != NULL) {
		number = kk->number;
		modifier = kk->modifiers + 1;
		if (~flags & KITTY_KEY_REPORT_ALL)
			modifier = (kk->modifiers & ~KITTY_MOD_LOCKS) + 1;
		if (kk->modifiers & KITTY_MOD_SHIFT)
			shifted = kk->shifted;
		base = kk->base;
	} else {
		onlykey = key & KEYC_MASK_KEY;
		if (KEYC_IS_UNICODE(key)) {
			utf8_to_data(onlykey, &ud);
			if (utf8_towc(&ud, &wc) != UTF8_DONE)
				return (-1);
			number = wc;
		} else if (onlykey <= 0x7f)
			number = onlykey;
		else
			return (-1);

		/* Infer ASCII letter case for synthetic keys. */
		if (number >= 'A' && number <= 'Z') {
			shifted = number;
			number += 'a' - 'A';
			key |= KEYC_SHIFT;
		} else if (number >= 'a' && number <= 'z' &&
		    (key & KEYC_SHIFT)) {
			shifted = number - 'a' + 'A';
		}
		modifier = input_kitty_modifiers(key);
		if ((flags & (KITTY_KEY_REPORT_ALL|KITTY_KEY_TEXT)) ==
		    (KITTY_KEY_REPORT_ALL|KITTY_KEY_TEXT) &&
		    (key & (KEYC_MASK_MODIFIERS & ~KEYC_SHIFT)) == 0 &&
		    number >= 0x20 &&
		    (number < 0x7f || number > 0x9f)) {
			text = number;
			if (shifted != 0)
				text = shifted;
			text_size = xsnprintf(textbuf, sizeof textbuf, "%u",
			    text);
			textp = textbuf;
		}
	}
encode:
	if (~flags & KITTY_KEY_ALTERNATE) {
		shifted = 0;
		base = 0;
	}

	if (final != 'u' && final != '~' && modifier == 1 && text_size == 0)
		size = xsnprintf(tmp, sizeof tmp, "\033[");
	else
		size = xsnprintf(tmp, sizeof tmp, "\033[%u", number);
	if (shifted != 0 || base != 0) {
		tmp[size++] = ':';
		if (shifted != 0) {
			size += xsnprintf(tmp + size, sizeof tmp - size, "%u",
			    shifted);
		}
		if (base != 0) {
			size += xsnprintf(tmp + size, sizeof tmp - size, ":%u",
			    base);
		}
	}
	if (modifier != 1 || text_size != 0) {
		tmp[size++] = ';';
		if (modifier != 1) {
			size += xsnprintf(tmp + size, sizeof tmp - size, "%u",
			    modifier);
		}
	}
	if (text_size == 0)
		tmp[size++] = final;
	else
		tmp[size++] = ';';

	log_debug("%s: %.*s (%zu text bytes)", __func__, (int)size, tmp,
	    text_size);
	bufferevent_write(bev, tmp, size);

	/* Write long text directly from the validated input span. */
	if (text_size != 0) {
		bufferevent_write(bev, textp, text_size);
		bufferevent_write(bev, &final, 1);
	}
	return (0);
}
