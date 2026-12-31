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
#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include "tmux.h"

/* Detect support in the outside terminal and decode its key sequences. */

/* Parse an unsigned field, keeping its default when empty. */
static int
tty_kitty_parse_number(const char **ptr, const char *end, u_int *value)
{
	const char	*p = *ptr;
	u_int		 number = 0, digit;

	while (p != end && isdigit((u_char)*p)) {
		digit = *p - '0';
		if (number > (UINT_MAX - digit) / 10)
			return (-1);
		number = (number * 10) + digit;
		p++;
	}
	if (p != *ptr)
		*value = number;
	*ptr = p;
	return (0);
}

/* Parse a bounded list of colon-separated values from the input span. */
static int
tty_kitty_parse_list(const char **ptr, const char *end, u_int *values,
    u_int maximum)
{
	const char	*p = *ptr;
	u_int		 n;

	for (n = 0; n < maximum; n++) {
		if (tty_kitty_parse_number(&p, end, &values[n]) != 0)
			return (-1);
		if (p == end || *p == ';') {
			*ptr = p;
			return (0);
		}
		if (*p != ':')
			return (-1);
		p++;
	}
	return (-1);
}

/* Validate associated text and retain its first code point. */
static int
tty_kitty_parse_text(const char *p, const char *end, struct kitty_key *kk)
{
	struct utf8_data	ud;
	u_int			number;

	if (p == end)
		return (0);
	for (;;) {
		number = 0;
		if (tty_kitty_parse_number(&p, end, &number) != 0 ||
		    number < 0x20 ||
		    (number >= 0x7f && number <= 0x9f) ||
		    utf8_fromwc(number, &ud) != UTF8_DONE) {
			return (-1);
		}
		if (kk->first_text == 0)
			kk->first_text = number;
		if (p == end)
			return (0);
		if (*p != ':')
			return (-1);
		p++;
	}
}

/* Convert a Unicode scalar value into a tmux key. */
static int
tty_kitty_unicode(u_int number, key_code *key)
{
	struct utf8_data	 ud;
	utf8_char		 uc;

	if (number <= 0x7f)
		*key = number;
	else if (utf8_fromwc(number, &ud) != UTF8_DONE ||
	    utf8_from_data(&ud, &uc) != UTF8_DONE) {
		return (-1);
	} else
		*key = uc;
	return (0);
}

/* Find the final byte of a Kitty key sequence. */
static int
tty_kitty_find_end(const char *buf, size_t len, size_t *end)
{
	size_t	i;

	for (i = 2; i < len; i++) {
		if (buf[i] == 'u' ||
		    buf[i] == '~' ||
		    buf[i] == 'A' ||
		    buf[i] == 'B' ||
		    buf[i] == 'C' ||
		    buf[i] == 'D' ||
		    buf[i] == 'E' ||
		    buf[i] == 'F' ||
		    buf[i] == 'H' ||
		    buf[i] == 'P' ||
		    buf[i] == 'Q' ||
		    buf[i] == 'S') {
			*end = i;
			return (0);
		}
		if (!isdigit((u_char)buf[i]) && buf[i] != ';' && buf[i] != ':')
			return (-1);
	}
	return (1);
}

/* Parse a keyboard query reply and apply it once accepted. */
int
tty_keys_kitty_query(struct tty *tty, const char *buf, size_t len,
    size_t *size, int apply)
{
	struct client	*c = tty->client;
	size_t		 i;
	u_int		 flags = 0;

	*size = 0;
	if (~tty->flags & TTY_WAITKKB)
		return (-1);

	if (buf[0] != '\033')
		return (-1);
	if (len == 1)
		return (1);
	if (buf[1] != '[')
		return (-1);
	if (len == 2)
		return (1);
	if (buf[2] != '?')
		return (-1);
	if (len == 3)
		return (1);

	for (i = 3; i < len && isdigit((u_char)buf[i]); i++) {
		if (flags > (UINT_MAX - (buf[i] - '0')) / 10)
			return (-1);
		flags = (flags * 10) + (buf[i] - '0');
	}
	if (i == len)
		return (1);
	if (i == 3 || buf[i] != 'u')
		return (-1);

	*size = i + 1;
	if (!apply)
		return (0);

	tty->flags &= ~TTY_WAITKKB;
	log_debug("%s: received Kitty keyboard flags %u", c->name, flags);
	tty_parse_client_features(c, "kittykeys", ",");
	tty_update_features(tty);
	return (0);
}

/* Match the terminal keyboard mode to the active screen. */
void
tty_update_kitty(struct tty *tty, struct screen *s)
{
	u_int	flags;
	char	buf[32];

	if (options_get_number(global_options, "extended-keys") == 0 ||
	    (~tty->term->flags & TERM_KITTYKEYS)) {
		if (tty->flags & TTY_KKBPUSHED) {
			tty_puts(tty, "\033[<u");
			tty->flags &= ~TTY_KKBPUSHED;
		}
		return;
	}
	flags = 0;
	if (s != NULL)
		flags = s->kitty_keys.flags & KITTY_KEY_SUPPORTED;
	if ((flags & (KITTY_KEY_DISAMBIGUATE|KITTY_KEY_REPORT_ALL)) == 0)
		flags = KITTY_KEY_DISAMBIGUATE;

	/* Retain shifted characters even for legacy applications. */
	flags |= KITTY_KEY_ALTERNATE;
	if ((tty->flags & TTY_KKBPUSHED) == 0) {
		xsnprintf(buf, sizeof buf, "\033[>%uu", flags);
		tty_puts(tty, buf);
		tty->flags |= TTY_KKBPUSHED;
	} else if (tty->kitty_keys != flags) {
		xsnprintf(buf, sizeof buf, "\033[=%uu", flags);
		tty_puts(tty, buf);
	}
	tty->kitty_keys = flags;
}

/* Decode a Kitty key and retain its wire values for pane delivery. */
int
tty_keys_kitty(struct tty *tty, const char *buf, size_t len, size_t *size,
    key_code *key, struct kitty_key *kk)
{
	struct client	*c = tty->client;
	const char	*p, *end;
	size_t		 last;
	char		 final;
	u_int		 codes[3] = { 0 }, mods[2] = { 1, 1 };
	u_int		 i, number, modifiers;
	key_code	 nkey, onlykey, shifted;
	int		 result, text = 0;

	*size = 0;
	if ((tty->flags & TTY_KKBPUSHED) == 0)
		return (-1);
	if (len == 0 || buf[0] != '\033')
		return (-1);
	if (len == 1)
		return (1);
	if (buf[1] != '[')
		return (-1);
	if (len == 2)
		return (1);
	if (buf[2] == '?')
		return (-1);

	result = tty_kitty_find_end(buf, len, &last);
	if (result != 0)
		return (result);
	*size = last + 1;
	final = buf[last];
	p = buf + 2;
	end = buf + last;

	/* Parse the small key and modifier lists without copying the packet. */
	if ((p == end || *p == ';') && final != 'u')
		codes[0] = 1;
	if (tty_kitty_parse_list(&p, end, codes, nitems(codes)) != 0)
		return (-2);
	if (p != end) {
		p++;
		if (tty_kitty_parse_list(&p, end, mods, nitems(mods)) != 0)
			return (-2);
	}

	if (mods[0] == 0 || mods[1] == 0 || mods[1] >= 3)
		return (-2);
	modifiers = mods[0] - 1;

	/* Retain validated text as a span in the key event buffer. */
	if (p != end) {
		p++;
		kk->text_offset = p - buf;
		kk->text_size = end - p;
		if (tty_kitty_parse_text(p, end, kk) != 0)
			return (-2);
	}

	/* Reject invalid alternate keys. */
	for (i = 1; i < nitems(codes); i++) {
		if (codes[i] == 0)
			continue;
		if (codes[i] >= 57344 && codes[i] <= 63743)
			return (-2);
		if (tty_kitty_unicode(codes[i], &shifted) != 0)
			return (-2);
	}
	number = codes[0];
	nkey = KEYC_NONE;
	if (number == 0) {
		if (final != 'u' || kk->text_size == 0)
			return (-2);
		number = kk->first_text;
	} else
		nkey = input_kitty_key(number, final);
	if (nkey == KEYC_NONE) {
		if (final != 'u')
			return (-1);
		if ((codes[0] >= 57344 && codes[0] <= 63743) ||
		    tty_kitty_unicode(number, &nkey) != 0) {
			return (-2);
		}
		text = 1;
	} else if (nkey == KEYC_UNKNOWN)
		return (-1);

	kk->number = codes[0];
	kk->shifted = codes[1];
	kk->base = codes[2];
	kk->modifiers = modifiers;

	/* Bind modifier presses by name and retain other held modifiers. */
	if (KEYC_IS_MODIFIER(nkey))
		modifiers &= ~input_kitty_modifier(nkey);
	if (modifiers & KITTY_MOD_META)
		return (-2);
	kk->valid = 1;

	/* Control uses the base layout key if the key is not ASCII. */
	if (text &&
	    (modifiers & KITTY_MOD_CTRL) &&
	    kk->number > 0x7f &&
	    kk->base >= ' ' &&
	    kk->base <= '~') {
		nkey = kk->base;
	}

	if (modifiers & KITTY_MOD_SHIFT)
		nkey |= KEYC_SHIFT;
	if (modifiers & KITTY_MOD_ALT)
		nkey |= KEYC_META|KEYC_IMPLIED_META;
	if (modifiers & KITTY_MOD_CTRL)
		nkey |= KEYC_CTRL;
	if (modifiers & KITTY_MOD_SUPER)
		nkey |= KEYC_SUPER;
	if (modifiers & KITTY_MOD_HYPER)
		nkey |= KEYC_HYPER;

	/* Shift-Tab has a dedicated tmux key code. */
	onlykey = nkey & KEYC_MASK_KEY;
	if (onlykey == C0_HT && (nkey & KEYC_SHIFT))
		nkey = KEYC_BTAB|(nkey & ~KEYC_MASK_KEY & ~KEYC_SHIFT);

	/* Match shifted text to ordinary bindings, including Meta bindings. */
	if ((nkey & (KEYC_MASK_MODIFIERS & ~KEYC_META)) == KEYC_SHIFT) {
		if (text && kk->shifted != 0) {
			tty_kitty_unicode(kk->shifted, &shifted);
			nkey &= ~(KEYC_MASK_KEY|KEYC_SHIFT);
			nkey |= shifted;
		} else if (onlykey >= 'a' && onlykey <= 'z') {
			nkey &= ~(KEYC_MASK_KEY|KEYC_SHIFT);
			nkey |= onlykey - 'a' + 'A';
		} else if (onlykey >= 'A' && onlykey <= 'Z')
			nkey &= ~KEYC_SHIFT;
	}

	/* Text also accounts for composition and lock modifiers. */
	if (text && kk->text_size != 0 && !(modifiers & ~KITTY_MOD_TEXT))
		tty_kitty_unicode(kk->first_text, &nkey);

	if (log_get_level() != 0) {
		log_debug("%s: Kitty key %.*s is %llx (%s)", c->name,
		    (int)*size, buf, nkey, key_string_lookup_key(nkey, 1));
	}
	*key = nkey;
	return (0);
}
