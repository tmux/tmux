/* $OpenBSD: utf8.c,v 1.90 2026/12/14 16:30:36 nicm Exp $ */

/*
 * Copyright (c) 2008 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "compat.h"
#include "tmux.h"

struct utf8_width_item {
	int				wc;
	u_int				width;
	int				allocated;

	RB_ENTRY(utf8_width_item)	entry;
};

static int
utf8_width_cmp(struct utf8_width_item *uw1, struct utf8_width_item *uw2)
{
	if (uw1->wc < uw2->wc)
		return (-1);
	if (uw1->wc > uw2->wc)
		return (1);
	return (0);
}
RB_HEAD(utf8_width_tree, utf8_width_item);
RB_GENERATE_STATIC(utf8_width_tree, utf8_width_item, entry, utf8_width_cmp);
static struct utf8_width_tree utf8_width_tree = RB_INITIALIZER(utf8_width_tree);

static struct {
	u_int	key;
	u_char	width;
} utf8_width_cache[256];

static int utf8_ambiguous_wide;
static int utf8_cluster_width = UNICODE_CLUSTER_SEPARATE;

static struct utf8_width_item utf8_default_width_cache[] = {
	{ .wc = 0x0270A, .width = 2 },
	{ .wc = 0x0270B, .width = 2 },
	{ .wc = 0x1F1E6, .width = 1 },
	{ .wc = 0x1F1E7, .width = 1 },
	{ .wc = 0x1F1E8, .width = 1 },
	{ .wc = 0x1F1E9, .width = 1 },
	{ .wc = 0x1F1EA, .width = 1 },
	{ .wc = 0x1F1EB, .width = 1 },
	{ .wc = 0x1F1EC, .width = 1 },
	{ .wc = 0x1F1ED, .width = 1 },
	{ .wc = 0x1F1EE, .width = 1 },
	{ .wc = 0x1F1EF, .width = 1 },
	{ .wc = 0x1F1F0, .width = 1 },
	{ .wc = 0x1F1F1, .width = 1 },
	{ .wc = 0x1F1F2, .width = 1 },
	{ .wc = 0x1F1F3, .width = 1 },
	{ .wc = 0x1F1F4, .width = 1 },
	{ .wc = 0x1F1F5, .width = 1 },
	{ .wc = 0x1F1F6, .width = 1 },
	{ .wc = 0x1F1F7, .width = 1 },
	{ .wc = 0x1F1F8, .width = 1 },
	{ .wc = 0x1F1F9, .width = 1 },
	{ .wc = 0x1F1FA, .width = 1 },
	{ .wc = 0x1F1FB, .width = 1 },
	{ .wc = 0x1F1FC, .width = 1 },
	{ .wc = 0x1F1FD, .width = 1 },
	{ .wc = 0x1F1FE, .width = 1 },
	{ .wc = 0x1F1FF, .width = 1 },
	{ .wc = 0x1F385, .width = 2 },
	{ .wc = 0x1F3C2, .width = 2 },
	{ .wc = 0x1F3C3, .width = 2 },
	{ .wc = 0x1F3C4, .width = 2 },
	{ .wc = 0x1F3C7, .width = 2 },
	{ .wc = 0x1F3CA, .width = 2 },
	{ .wc = 0x1F3FB, .width = 2 },
	{ .wc = 0x1F3FC, .width = 2 },
	{ .wc = 0x1F3FD, .width = 2 },
	{ .wc = 0x1F3FE, .width = 2 },
	{ .wc = 0x1F3FF, .width = 2 },
	{ .wc = 0x1F442, .width = 2 },
	{ .wc = 0x1F443, .width = 2 },
	{ .wc = 0x1F446, .width = 2 },
	{ .wc = 0x1F447, .width = 2 },
	{ .wc = 0x1F448, .width = 2 },
	{ .wc = 0x1F449, .width = 2 },
	{ .wc = 0x1F44A, .width = 2 },
	{ .wc = 0x1F44B, .width = 2 },
	{ .wc = 0x1F44C, .width = 2 },
	{ .wc = 0x1F44D, .width = 2 },
	{ .wc = 0x1F44E, .width = 2 },
	{ .wc = 0x1F44F, .width = 2 },
	{ .wc = 0x1F450, .width = 2 },
	{ .wc = 0x1F466, .width = 2 },
	{ .wc = 0x1F467, .width = 2 },
	{ .wc = 0x1F468, .width = 2 },
	{ .wc = 0x1F469, .width = 2 },
	{ .wc = 0x1F46A, .width = 2 },
	{ .wc = 0x1F46B, .width = 2 },
	{ .wc = 0x1F46C, .width = 2 },
	{ .wc = 0x1F46D, .width = 2 },
	{ .wc = 0x1F46E, .width = 2 },
	{ .wc = 0x1F46F, .width = 2 },
	{ .wc = 0x1F470, .width = 2 },
	{ .wc = 0x1F471, .width = 2 },
	{ .wc = 0x1F472, .width = 2 },
	{ .wc = 0x1F473, .width = 2 },
	{ .wc = 0x1F474, .width = 2 },
	{ .wc = 0x1F475, .width = 2 },
	{ .wc = 0x1F476, .width = 2 },
	{ .wc = 0x1F477, .width = 2 },
	{ .wc = 0x1F478, .width = 2 },
	{ .wc = 0x1F47C, .width = 2 },
	{ .wc = 0x1F481, .width = 2 },
	{ .wc = 0x1F482, .width = 2 },
	{ .wc = 0x1F483, .width = 2 },
	{ .wc = 0x1F485, .width = 2 },
	{ .wc = 0x1F486, .width = 2 },
	{ .wc = 0x1F487, .width = 2 },
	{ .wc = 0x1F48F, .width = 2 },
	{ .wc = 0x1F491, .width = 2 },
	{ .wc = 0x1F4AA, .width = 2 },
	{ .wc = 0x1F57A, .width = 2 },
	{ .wc = 0x1F595, .width = 2 },
	{ .wc = 0x1F596, .width = 2 },
	{ .wc = 0x1F645, .width = 2 },
	{ .wc = 0x1F646, .width = 2 },
	{ .wc = 0x1F647, .width = 2 },
	{ .wc = 0x1F64B, .width = 2 },
	{ .wc = 0x1F64C, .width = 2 },
	{ .wc = 0x1F64D, .width = 2 },
	{ .wc = 0x1F64E, .width = 2 },
	{ .wc = 0x1F64F, .width = 2 },
	{ .wc = 0x1F6A3, .width = 2 },
	{ .wc = 0x1F6B4, .width = 2 },
	{ .wc = 0x1F6B5, .width = 2 },
	{ .wc = 0x1F6B6, .width = 2 },
	{ .wc = 0x1F6C0, .width = 2 },
	{ .wc = 0x1F6CC, .width = 2 },
	{ .wc = 0x1F90C, .width = 2 },
	{ .wc = 0x1F90F, .width = 2 },
	{ .wc = 0x1F918, .width = 2 },
	{ .wc = 0x1F919, .width = 2 },
	{ .wc = 0x1F91A, .width = 2 },
	{ .wc = 0x1F91B, .width = 2 },
	{ .wc = 0x1F91C, .width = 2 },
	{ .wc = 0x1F91D, .width = 2 },
	{ .wc = 0x1F91E, .width = 2 },
	{ .wc = 0x1F91F, .width = 2 },
	{ .wc = 0x1F926, .width = 2 },
	{ .wc = 0x1F930, .width = 2 },
	{ .wc = 0x1F931, .width = 2 },
	{ .wc = 0x1F932, .width = 2 },
	{ .wc = 0x1F933, .width = 2 },
	{ .wc = 0x1F934, .width = 2 },
	{ .wc = 0x1F935, .width = 2 },
	{ .wc = 0x1F936, .width = 2 },
	{ .wc = 0x1F937, .width = 2 },
	{ .wc = 0x1F938, .width = 2 },
	{ .wc = 0x1F939, .width = 2 },
	{ .wc = 0x1F93C, .width = 2 },
	{ .wc = 0x1F93D, .width = 2 },
	{ .wc = 0x1F93E, .width = 2 },
	{ .wc = 0x1F977, .width = 2 },
	{ .wc = 0x1F9B5, .width = 2 },
	{ .wc = 0x1F9B6, .width = 2 },
	{ .wc = 0x1F9B8, .width = 2 },
	{ .wc = 0x1F9B9, .width = 2 },
	{ .wc = 0x1F9BB, .width = 2 },
	{ .wc = 0x1F9CD, .width = 2 },
	{ .wc = 0x1F9CE, .width = 2 },
	{ .wc = 0x1F9CF, .width = 2 },
	{ .wc = 0x1F9D1, .width = 2 },
	{ .wc = 0x1F9D2, .width = 2 },
	{ .wc = 0x1F9D3, .width = 2 },
	{ .wc = 0x1F9D4, .width = 2 },
	{ .wc = 0x1F9D5, .width = 2 },
	{ .wc = 0x1F9D6, .width = 2 },
	{ .wc = 0x1F9D7, .width = 2 },
	{ .wc = 0x1F9D8, .width = 2 },
	{ .wc = 0x1F9D9, .width = 2 },
	{ .wc = 0x1F9DA, .width = 2 },
	{ .wc = 0x1F9DB, .width = 2 },
	{ .wc = 0x1F9DC, .width = 2 },
	{ .wc = 0x1F9DD, .width = 2 },
	{ .wc = 0x1FAC3, .width = 2 },
	{ .wc = 0x1FAC4, .width = 2 },
	{ .wc = 0x1FAC5, .width = 2 },
	{ .wc = 0x1FAF0, .width = 2 },
	{ .wc = 0x1FAF1, .width = 2 },
	{ .wc = 0x1FAF2, .width = 2 },
	{ .wc = 0x1FAF3, .width = 2 },
	{ .wc = 0x1FAF4, .width = 2 },
	{ .wc = 0x1FAF5, .width = 2 },
	{ .wc = 0x1FAF6, .width = 2 },
	{ .wc = 0x1FAF7, .width = 2 },
	{ .wc = 0x1FAF8, .width = 2 },
	{ .wc = 0x1FAF9, .width = 2 },
	{ .wc = 0x1FAFA, .width = 2 }
};

struct utf8_item {
	RB_ENTRY(utf8_item)	index_entry;
	u_int			index;

	RB_ENTRY(utf8_item)	data_entry;
	char			data[UTF8_SIZE];
	u_char			size;
};

static int
utf8_data_cmp(struct utf8_item *ui1, struct utf8_item *ui2)
{
	if (ui1->size < ui2->size)
		return (-1);
	if (ui1->size > ui2->size)
		return (1);
	return (memcmp(ui1->data, ui2->data, ui1->size));
}
RB_HEAD(utf8_data_tree, utf8_item);
RB_GENERATE_STATIC(utf8_data_tree, utf8_item, data_entry, utf8_data_cmp);
static struct utf8_data_tree utf8_data_tree = RB_INITIALIZER(utf8_data_tree);

static int
utf8_index_cmp(struct utf8_item *ui1, struct utf8_item *ui2)
{
	if (ui1->index < ui2->index)
		return (-1);
	if (ui1->index > ui2->index)
		return (1);
	return (0);
}
RB_HEAD(utf8_index_tree, utf8_item);
RB_GENERATE_STATIC(utf8_index_tree, utf8_item, index_entry, utf8_index_cmp);
static struct utf8_index_tree utf8_index_tree = RB_INITIALIZER(utf8_index_tree);

static int	utf8_no_width;
static u_int	utf8_next_index;

#define UTF8_GET_SIZE(uc) (((uc) >> 24) & 0x1f)
#define UTF8_GET_WIDTH(uc) (((uc) >> 29) - 1)

#define UTF8_SET_SIZE(size) (((utf8_char)(size)) << 24)
#define UTF8_SET_WIDTH(width) ((((utf8_char)(width)) + 1) << 29)

/* Get a UTF-8 item from data. */
static struct utf8_item *
utf8_item_by_data(const u_char *data, size_t size)
{
	struct utf8_item	ui;

	memcpy(ui.data, data, size);
	ui.size = size;

	return (RB_FIND(utf8_data_tree, &utf8_data_tree, &ui));
}

/* Get a UTF-8 item from data. */
static struct utf8_item *
utf8_item_by_index(u_int index)
{
	struct utf8_item	ui;

	ui.index = index;

	return (RB_FIND(utf8_index_tree, &utf8_index_tree, &ui));
}

/* Find a codepoint in the cache. */
static struct utf8_width_item *
utf8_find_in_width_cache(int wc)
{
	struct utf8_width_item	uw;

	uw.wc = wc;
	return RB_FIND(utf8_width_tree, &utf8_width_tree, &uw);
}

/* Add to width cache. */
static void
utf8_insert_width_cache(int wc, u_int width)
{
	struct utf8_width_item	*uw, *old;

	log_debug("Unicode width cache: %08X=%u", (u_int)wc, width);

	uw = xcalloc(1, sizeof *uw);
	uw->wc = wc;
	uw->width = width;
	uw->allocated = 1;

	old = RB_INSERT(utf8_width_tree, &utf8_width_tree, uw);
	if (old != NULL) {
		RB_REMOVE(utf8_width_tree, &utf8_width_tree, old);
		if (old->allocated)
			free(old);
		RB_INSERT(utf8_width_tree, &utf8_width_tree, uw);
	}
}

/* Parse a single codepoint option. */
static void
utf8_add_to_width_cache(const char *s)
{
	char			*copy, *cp, *endptr;
	u_int			 width;
	const char		*errstr;
	struct utf8_data	*ud;
	int			 wc, wc_start, wc_end;
#ifndef HAVE_UTF8PROC
	wchar_t			 tmp;
#endif
	unsigned long long	 n;

	copy = xstrdup(s);
	if ((cp = strchr(copy, '=')) == NULL) {
		free(copy);
		return;
	}
	*cp++ = '\0';

	width = strtonum(cp, 0, 2, &errstr);
	if (errstr != NULL) {
		free(copy);
		return;
	}

	if (strncmp(copy, "U+", 2) == 0) {
		errno = 0;
		n = strtoull(copy + 2, &endptr, 16);
		if (copy[2] == '\0' ||
		    n == 0 ||
		    n > INT_MAX ||
		    (errno == ERANGE && n == ULLONG_MAX)) {
			free(copy);
			return;
		}
		wc_start = n;
		if (*endptr == '-') {
			endptr++;
			if (strncmp(endptr, "U+", 2) != 0) {
				free(copy);
				return;
			}
			errno = 0;
			n = strtoull(endptr + 2, &endptr, 16);
			if (*endptr != '\0' ||
			    n == 0 ||
			    n > INT_MAX ||
			    (errno == ERANGE && n == ULLONG_MAX) ||
			    (int)n < wc_start) {
				free(copy);
				return;
			}
			wc_end = n;
		} else {
			if (*endptr != '\0') {
				free(copy);
				return;
			}
			wc_end = wc_start;
		}

		wc = wc_start;
		for (;;) {
			utf8_insert_width_cache(wc, width);
			if (wc == wc_end)
				break;
			wc++;
		}
	} else {
		utf8_no_width = 1;
		ud = utf8_fromcstr(copy);
		utf8_no_width = 0;
		if (ud[0].size == 0 || ud[1].size != 0) {
			free(ud);
			free(copy);
			return;
		}
#ifdef HAVE_UTF8PROC
		if (utf8proc_mbtowc(&wc, ud[0].data, ud[0].size) <= 0) {
#else
		if (mbtowc(&tmp, ud[0].data, ud[0].size) <= 0) {
#endif
			free(ud);
			free(copy);
			return;
		}
#ifndef HAVE_UTF8PROC
		wc = tmp;
#endif
		free(ud);

		utf8_insert_width_cache(wc, width);
	}

	free(copy);
}

/* Rebuild cache of widths. */
void
utf8_update_width_cache(void)
{
	struct utf8_width_item		*uw, *uw1;
	struct options			*oo = global_options;
	struct options_entry		*o;
	struct options_array_item	*a;
	u_int				 i;

	memset(utf8_width_cache, 0, sizeof utf8_width_cache);
	RB_FOREACH_SAFE (uw, utf8_width_tree, &utf8_width_tree, uw1) {
		RB_REMOVE(utf8_width_tree, &utf8_width_tree, uw);
		if (uw->allocated)
			free(uw);
	}

	if (options_get_number(oo, "ambiguous-width") == 2)
		utf8_ambiguous_wide = 1;
	else
		utf8_ambiguous_wide = 0;
	utf8_cluster_width = options_get_number(oo, "unicode-cluster-width");

	for (i = 0; i < nitems(utf8_default_width_cache); i++) {
		RB_INSERT(utf8_width_tree, &utf8_width_tree,
		    &utf8_default_width_cache[i]);
	}

	o = options_get(oo, "codepoint-widths");
	a = options_array_first(o);
	while (a != NULL) {
		utf8_add_to_width_cache(options_array_item_value(a)->string);
		a = options_array_next(a);
	}
}

/* Add a UTF-8 item. */
static int
utf8_put_item(const u_char *data, size_t size, u_int *index)
{
	struct utf8_item	*ui;

	ui = utf8_item_by_data(data, size);
	if (ui != NULL) {
		*index = ui->index;
		log_debug("%s: found %.*s = %u", __func__, (int)size, data,
		    *index);
		return (0);
	}

	if (utf8_next_index == 0xffffff + 1)
		return (-1);

	ui = xcalloc(1, sizeof *ui);
	ui->index = utf8_next_index++;
	RB_INSERT(utf8_index_tree, &utf8_index_tree, ui);

	memcpy(ui->data, data, size);
	ui->size = size;
	RB_INSERT(utf8_data_tree, &utf8_data_tree, ui);

	*index = ui->index;
	log_debug("%s: added %.*s = %u", __func__, (int)size, data, *index);
	return (0);
}

/* Get UTF-8 character from data. */
enum utf8_state
utf8_from_data(const struct utf8_data *ud, utf8_char *uc)
{
	u_int	index;

	if (ud->width > 2)
		fatalx("invalid UTF-8 width: %u", ud->width);

	if (ud->size > UTF8_SIZE)
		goto fail;
	if (ud->size <= 3) {
		index = (((utf8_char)ud->data[2] << 16)|
			  ((utf8_char)ud->data[1] << 8)|
			  ((utf8_char)ud->data[0]));
	} else if (utf8_put_item(ud->data, ud->size, &index) != 0)
		goto fail;
	*uc = UTF8_SET_SIZE(ud->size)|UTF8_SET_WIDTH(ud->width)|index;
	log_debug("%s: (%d %d %.*s) -> %08x", __func__, ud->width, ud->size,
	    (int)ud->size, ud->data, *uc);
	return (UTF8_DONE);

fail:
	if (ud->width == 0)
		*uc = UTF8_SET_SIZE(0)|UTF8_SET_WIDTH(0);
	else if (ud->width == 1)
		*uc = UTF8_SET_SIZE(1)|UTF8_SET_WIDTH(1)|0x20;
	else
		*uc = UTF8_SET_SIZE(1)|UTF8_SET_WIDTH(1)|0x2020;
	return (UTF8_ERROR);
}

/* Get UTF-8 data from character. */
void
utf8_to_data(utf8_char uc, struct utf8_data *ud)
{
	struct utf8_item	*ui;
	u_int			 index;

	memset(ud, 0, sizeof *ud);
	ud->size = ud->have = UTF8_GET_SIZE(uc);
	ud->width = UTF8_GET_WIDTH(uc);

	if (ud->size <= 3) {
		ud->data[2] = (uc >> 16);
		ud->data[1] = ((uc >> 8) & 0xff);
		ud->data[0] = (uc & 0xff);
	} else {
		index = (uc & 0xffffff);
		if ((ui = utf8_item_by_index(index)) == NULL)
			memset(ud->data, ' ', ud->size);
		else
			memcpy(ud->data, ui->data, ud->size);
	}

	log_debug("%s: %08x -> (%d %d %.*s)", __func__, uc, ud->width, ud->size,
	    (int)ud->size, ud->data);
}

/* Get UTF-8 character from a single ASCII character. */
u_int
utf8_build_one(u_char ch)
{
	return (UTF8_SET_SIZE(1)|UTF8_SET_WIDTH(1)|ch);
}

/* Match a single-byte, single-width character. */
int
utf8_is_one(utf8_char uc, u_char ch)
{
	/* The middle two bytes are unused for a one-byte character. */
	return ((uc & 0xff0000ff) == utf8_build_one(ch));
}

/* Get a single-byte, single-width character, or -1. */
int
utf8_get_one(utf8_char uc)
{
	if (UTF8_GET_SIZE(uc) != 1 || UTF8_GET_WIDTH(uc) != 1)
		return (-1);
	return (uc & 0xff);
}

/* Set a single character. */
void
utf8_set(struct utf8_data *ud, u_char ch)
{
	static const struct utf8_data empty = { { 0 }, 1, 1, 1 };

	memcpy(ud, &empty, sizeof *ud);
	*ud->data = ch;
}

/* Copy UTF-8 character. */
void
utf8_copy(struct utf8_data *to, const struct utf8_data *from)
{
	u_int	i;

	memcpy(to, from, sizeof *to);

	for (i = to->size; i < sizeof to->data; i++)
		to->data[i] = '\0';
}

/* Ambiguous ranges from EastAsianWidth.txt (Unicode 18.0.0). */
static const struct utf8_range utf8_ambiguous_ranges[] = {
	{ 0x000A1, 0x000A1 },
	{ 0x000A4, 0x000A4 },
	{ 0x000A7, 0x000A8 },
	{ 0x000AA, 0x000AA },
	{ 0x000AD, 0x000AE },
	{ 0x000B0, 0x000B4 },
	{ 0x000B6, 0x000BA },
	{ 0x000BC, 0x000BF },
	{ 0x000C6, 0x000C6 },
	{ 0x000D0, 0x000D0 },
	{ 0x000D7, 0x000D8 },
	{ 0x000DE, 0x000E1 },
	{ 0x000E6, 0x000E6 },
	{ 0x000E8, 0x000EA },
	{ 0x000EC, 0x000ED },
	{ 0x000F0, 0x000F0 },
	{ 0x000F2, 0x000F3 },
	{ 0x000F7, 0x000FA },
	{ 0x000FC, 0x000FC },
	{ 0x000FE, 0x000FE },
	{ 0x00101, 0x00101 },
	{ 0x00111, 0x00111 },
	{ 0x00113, 0x00113 },
	{ 0x0011B, 0x0011B },
	{ 0x00126, 0x00127 },
	{ 0x0012B, 0x0012B },
	{ 0x00131, 0x00133 },
	{ 0x00138, 0x00138 },
	{ 0x0013F, 0x00142 },
	{ 0x00144, 0x00144 },
	{ 0x00148, 0x0014B },
	{ 0x0014D, 0x0014D },
	{ 0x00152, 0x00153 },
	{ 0x00166, 0x00167 },
	{ 0x0016B, 0x0016B },
	{ 0x001CE, 0x001CE },
	{ 0x001D0, 0x001D0 },
	{ 0x001D2, 0x001D2 },
	{ 0x001D4, 0x001D4 },
	{ 0x001D6, 0x001D6 },
	{ 0x001D8, 0x001D8 },
	{ 0x001DA, 0x001DA },
	{ 0x001DC, 0x001DC },
	{ 0x00251, 0x00251 },
	{ 0x00261, 0x00261 },
	{ 0x002C4, 0x002C4 },
	{ 0x002C7, 0x002C7 },
	{ 0x002C9, 0x002CB },
	{ 0x002CD, 0x002CD },
	{ 0x002D0, 0x002D0 },
	{ 0x002D8, 0x002DB },
	{ 0x002DD, 0x002DD },
	{ 0x002DF, 0x002DF },
	{ 0x00300, 0x0036F },
	{ 0x00391, 0x003A1 },
	{ 0x003A3, 0x003A9 },
	{ 0x003B1, 0x003C1 },
	{ 0x003C3, 0x003C9 },
	{ 0x00401, 0x00401 },
	{ 0x00410, 0x0044F },
	{ 0x00451, 0x00451 },
	{ 0x02010, 0x02010 },
	{ 0x02013, 0x02016 },
	{ 0x02018, 0x02019 },
	{ 0x0201C, 0x0201D },
	{ 0x02020, 0x02022 },
	{ 0x02024, 0x02027 },
	{ 0x02030, 0x02030 },
	{ 0x02032, 0x02033 },
	{ 0x02035, 0x02035 },
	{ 0x0203B, 0x0203B },
	{ 0x0203E, 0x0203E },
	{ 0x02074, 0x02074 },
	{ 0x0207F, 0x0207F },
	{ 0x02081, 0x02084 },
	{ 0x020AC, 0x020AC },
	{ 0x02103, 0x02103 },
	{ 0x02105, 0x02105 },
	{ 0x02109, 0x02109 },
	{ 0x02113, 0x02113 },
	{ 0x02116, 0x02116 },
	{ 0x02121, 0x02122 },
	{ 0x02126, 0x02126 },
	{ 0x0212B, 0x0212B },
	{ 0x02153, 0x02154 },
	{ 0x0215B, 0x0215E },
	{ 0x02160, 0x0216B },
	{ 0x02170, 0x02179 },
	{ 0x02189, 0x02189 },
	{ 0x02190, 0x02199 },
	{ 0x021B8, 0x021B9 },
	{ 0x021D2, 0x021D2 },
	{ 0x021D4, 0x021D4 },
	{ 0x021E7, 0x021E7 },
	{ 0x02200, 0x02200 },
	{ 0x02202, 0x02203 },
	{ 0x02207, 0x02208 },
	{ 0x0220B, 0x0220B },
	{ 0x0220F, 0x0220F },
	{ 0x02211, 0x02211 },
	{ 0x02215, 0x02215 },
	{ 0x0221A, 0x0221A },
	{ 0x0221D, 0x02220 },
	{ 0x02223, 0x02223 },
	{ 0x02225, 0x02225 },
	{ 0x02227, 0x0222C },
	{ 0x0222E, 0x0222E },
	{ 0x02234, 0x02237 },
	{ 0x0223C, 0x0223D },
	{ 0x02248, 0x02248 },
	{ 0x0224C, 0x0224C },
	{ 0x02252, 0x02252 },
	{ 0x02260, 0x02261 },
	{ 0x02264, 0x02267 },
	{ 0x0226A, 0x0226B },
	{ 0x0226E, 0x0226F },
	{ 0x02282, 0x02283 },
	{ 0x02286, 0x02287 },
	{ 0x02295, 0x02295 },
	{ 0x02299, 0x02299 },
	{ 0x022A5, 0x022A5 },
	{ 0x022BF, 0x022BF },
	{ 0x02312, 0x02312 },
	{ 0x02460, 0x024E9 },
	{ 0x024EB, 0x0254B },
	{ 0x02550, 0x02573 },
	{ 0x02580, 0x0258F },
	{ 0x02592, 0x02595 },
	{ 0x025A0, 0x025A1 },
	{ 0x025A3, 0x025A9 },
	{ 0x025B2, 0x025B3 },
	{ 0x025B6, 0x025B7 },
	{ 0x025BC, 0x025BD },
	{ 0x025C0, 0x025C1 },
	{ 0x025C6, 0x025C8 },
	{ 0x025CB, 0x025CB },
	{ 0x025CE, 0x025D1 },
	{ 0x025E2, 0x025E5 },
	{ 0x025EF, 0x025EF },
	{ 0x02605, 0x02606 },
	{ 0x02609, 0x02609 },
	{ 0x0260E, 0x0260F },
	{ 0x0261C, 0x0261C },
	{ 0x0261E, 0x0261E },
	{ 0x02640, 0x02640 },
	{ 0x02642, 0x02642 },
	{ 0x02660, 0x02661 },
	{ 0x02663, 0x02665 },
	{ 0x02667, 0x0266A },
	{ 0x0266C, 0x0266D },
	{ 0x0266F, 0x0266F },
	{ 0x0269E, 0x0269F },
	{ 0x026BF, 0x026BF },
	{ 0x026C6, 0x026CD },
	{ 0x026CF, 0x026D3 },
	{ 0x026D5, 0x026E1 },
	{ 0x026E3, 0x026E3 },
	{ 0x026E8, 0x026E9 },
	{ 0x026EB, 0x026F1 },
	{ 0x026F4, 0x026F4 },
	{ 0x026F6, 0x026F9 },
	{ 0x026FB, 0x026FC },
	{ 0x026FE, 0x026FF },
	{ 0x0273D, 0x0273D },
	{ 0x02776, 0x0277F },
	{ 0x02B56, 0x02B59 },
	{ 0x03248, 0x0324F },
	{ 0x0E000, 0x0F8FF },
	{ 0x0FE00, 0x0FE0F },
	{ 0x0FFFD, 0x0FFFD },
	{ 0x1F100, 0x1F10A },
	{ 0x1F110, 0x1F12D },
	{ 0x1F130, 0x1F169 },
	{ 0x1F170, 0x1F18D },
	{ 0x1F18F, 0x1F190 },
	{ 0x1F19B, 0x1F1AC },
	{ 0xE0100, 0xE01EF },
	{ 0xF0000, 0xFFFFD },
	{ 0x100000, 0x10FFFD },
};

/* Are characters with ambiguous East Asian width two columns wide? */
int
utf8_ambiguous_is_wide(void)
{
	return (utf8_ambiguous_wide);
}

/* Get the unicode-cluster-width option. */
int
utf8_get_cluster_width(void)
{
	return (utf8_cluster_width);
}

/* Compare a codepoint with a range. */
static int
utf8_range_cmp(const void *key, const void *value)
{
	const struct utf8_range	*range = value;
	int			 wc = *(const int *)key;

	if (wc < range->first)
		return (-1);
	if (wc > range->last)
		return (1);
	return (0);
}

/* Is this codepoint in a sorted range table? */
int
utf8_in_ranges(int wc, const struct utf8_range *table, u_int n)
{
	return (bsearch(&wc, table, n, sizeof *table, utf8_range_cmp) != NULL);
}

/* Get width of Unicode character. */
static enum utf8_state
utf8_width(struct utf8_data *ud, int *width)
{
	struct utf8_width_item	*uw;
	int			 wc;

	if (utf8_towc(ud, &wc) != UTF8_DONE)
		return (UTF8_ERROR);
	uw = utf8_find_in_width_cache(wc);
	if (uw != NULL) {
		*width = uw->width;
		log_debug("cached width for %08X is %d", (u_int)wc, *width);
		return (UTF8_DONE);
	}
#ifdef HAVE_UTF8PROC
	*width = utf8proc_wcwidth(wc);
	log_debug("utf8proc_wcwidth(%05X) returned %d", (u_int)wc, *width);
#else
	*width = wcwidth(wc);
	log_debug("wcwidth(%05X) returned %d", (u_int)wc, *width);
	if (*width < 0) {
		/*
		 * C1 control characters are nonprintable, so they are always
		 * zero width.
		 */
		*width = (wc >= 0x80 && wc <= 0x9f) ? 0 : 1;
	}
#endif
	if (utf8_ambiguous_is_wide() &&
	    *width == 1 &&
	    UTF8_IN_RANGES(wc, utf8_ambiguous_ranges))
		*width = 2;
	if (*width >= 0 && *width <= 0xff)
		return (UTF8_DONE);
	return (UTF8_ERROR);
}

/* Convert UTF-8 character to wide character. */
enum utf8_state
utf8_towc(const struct utf8_data *ud, int *wc)
{
#ifndef HAVE_UTF8PROC
	wchar_t	tmp;
#endif
	int	n;

#ifdef HAVE_UTF8PROC
	n = utf8proc_mbtowc(wc, ud->data, ud->size);
#else
	n = mbtowc(&tmp, ud->data, ud->size);
	if (n > 0)
		*wc = tmp;
#endif
	switch (n) {
	case -1:
		log_debug("UTF-8 %.*s, mbtowc() %d", (int)ud->size, ud->data,
		    errno);
		mbtowc(NULL, NULL, MB_CUR_MAX);
		return (UTF8_ERROR);
	case 0:
		return (UTF8_ERROR);
	}
	log_debug("UTF-8 %.*s is U+%06X", (int)ud->size, ud->data, (u_int)*wc);
	return (UTF8_DONE);
}

/* Read one codepoint from a cell. */
enum utf8_state
utf8_next_codepoint(const struct utf8_data *ud, u_int *offset, int *wc)
{
	struct utf8_data	tmp;
	u_char			ch;

	if (*offset >= ud->size)
		return (UTF8_ERROR);
	ch = ud->data[*offset];
	if (ch < 0x80) {
		*wc = ch;
		(*offset)++;
		return (UTF8_DONE);
	}
	if (utf8_open(&tmp, ch) != UTF8_MORE)
		return (UTF8_ERROR);
	if (tmp.size > ud->size - *offset)
		return (UTF8_ERROR);
	memcpy(tmp.data, ud->data + *offset, tmp.size);
	tmp.have = tmp.size;
	if (utf8_towc(&tmp, wc) != UTF8_DONE)
		return (UTF8_ERROR);
	*offset += tmp.size;
	return (UTF8_DONE);
}

/* Check for a Unicode whitespace character. */
int
utf8_has_whitespace(const struct utf8_data *ud)
{
	u_int	offset = 0;
	int	wc;

	while (offset < ud->size) {
		if (utf8_next_codepoint(ud, &offset, &wc) != UTF8_DONE)
			return (0);
		switch (wc) {
		case 0x0009:
		case 0x000A:
		case 0x000B:
		case 0x000C:
		case 0x000D:
		case 0x0020:
		case 0x0085:
		case 0x00A0:
		case 0x1680:
		case 0x2000:
		case 0x2001:
		case 0x2002:
		case 0x2003:
		case 0x2004:
		case 0x2005:
		case 0x2006:
		case 0x2007:
		case 0x2008:
		case 0x2009:
		case 0x200A:
		case 0x2028:
		case 0x2029:
		case 0x202F:
		case 0x205F:
		case 0x3000:
			return (1);
		}
	}
	return (0);
}

/* Convert wide character to UTF-8 character. */
enum utf8_state
utf8_fromwc(int wc, struct utf8_data *ud)
{
	int	size, width;

	memset(ud, 0, sizeof *ud);

	if (wc < 0 || wc > 0x10ffff || (wc >= 0xd800 && wc <= 0xdfff))
		return (UTF8_ERROR);

#ifdef HAVE_UTF8PROC
	size = utf8proc_wctomb(ud->data, wc);
#else
	if ((u_int)wc > WCHAR_MAX)
		return (UTF8_ERROR);
	size = wctomb(ud->data, wc);
#endif
	if (size < 0) {
		log_debug("UTF-8 %d, wctomb() %d", wc, errno);
		wctomb(NULL, 0);
		return (UTF8_ERROR);
	}
	if (size == 0)
		return (UTF8_ERROR);
	ud->size = ud->have = size;
	if (utf8_width(ud, &width) == UTF8_DONE) {
		ud->width = width;
		return (UTF8_DONE);
	}
	return (UTF8_ERROR);
}

/*
 * Open UTF-8 sequence.
 *
 * 11000010-11011111 C2-DF start of 2-byte sequence
 * 11100000-11101111 E0-EF start of 3-byte sequence
 * 11110000-11110100 F0-F4 start of 4-byte sequence
 */
enum utf8_state
utf8_open(struct utf8_data *ud, u_char ch)
{
	memset(ud, 0, sizeof *ud);
	if (ch >= 0xc2 && ch <= 0xdf)
		ud->size = 2;
	else if (ch >= 0xe0 && ch <= 0xef)
		ud->size = 3;
	else if (ch >= 0xf0 && ch <= 0xf4)
		ud->size = 4;
	else
		return (UTF8_ERROR);
	utf8_append(ud, ch);
	return (UTF8_MORE);
}

/* Append character to UTF-8, closing if finished. */
enum utf8_state
utf8_append(struct utf8_data *ud, u_char ch)
{
	u_int	key, n;
	int	width;

	if (ud->have >= ud->size)
		fatalx("UTF-8 character overflow");
	if (ud->size > sizeof ud->data)
		fatalx("UTF-8 character size too large");

	if (ud->have != 0 && (ch & 0xc0) != 0x80)
		ud->width = 0xff;

	ud->data[ud->have++] = ch;
	if (ud->have != ud->size)
		return (UTF8_MORE);

	if (utf8_no_width)
		return (UTF8_DONE);
	if (ud->width == 0xff)
		return (UTF8_ERROR);

	memcpy(&key, ud->data, sizeof key);
	n = ((key * 2654435761U) >> 24) & 0xff;
	if (utf8_width_cache[n].key == key)
		ud->width = utf8_width_cache[n].width;
	else {
		if (utf8_width(ud, &width) != UTF8_DONE)
			return (UTF8_ERROR);
		ud->width = width;
		utf8_width_cache[n].key = key;
		utf8_width_cache[n].width = width;
	}

	return (UTF8_DONE);
}

/* Read one multibyte character from a string. */
enum utf8_state
utf8_read(struct utf8_data *ud, const char **s)
{
	const char	*cp = *s;
	enum utf8_state	 more;

	more = utf8_open(ud, *cp);
	while (more == UTF8_MORE && *++cp != '\0')
		more = utf8_append(ud, *cp);
	if (more == UTF8_DONE)
		*s = cp + 1;
	return (more);
}

/*
 * Encode len characters from src into dst, which is guaranteed to have four
 * bytes available for each character from src (for \abc or UTF-8) plus space
 * for \0.
 */
size_t
utf8_strvis(char *dst, const char *src, size_t len, int flag)
{
	struct utf8_data	 ud;
	const char		*start = dst, *end = src + len;
	enum utf8_state		 more;
	size_t			 i;

	while (src < end) {
		if ((more = utf8_open(&ud, *src)) == UTF8_MORE) {
			while (++src < end && more == UTF8_MORE)
				more = utf8_append(&ud, *src);
			if (more == UTF8_DONE) {
				/* UTF-8 character finished. */
				for (i = 0; i < ud.size; i++)
					*dst++ = ud.data[i];
				continue;
			}
			/* Not a complete, valid UTF-8 character. */
			src -= ud.have;
		}
		if ((flag & VIS_DQ) && src[0] == '$' && src < end - 1) {
			if (isalpha((u_char)src[1]) ||
			    src[1] == '_' ||
			    src[1] == '{')
				*dst++ = '\\';
			*dst++ = '$';
		} else if (src < end - 1)
			dst = vis(dst, src[0], flag, src[1]);
		else if (src < end)
			dst = vis(dst, src[0], flag, '\0');
		src++;
	}
	*dst = '\0';
	return (dst - start);
}

/* Same as utf8_strvis but allocate the buffer. */
size_t
utf8_stravis(char **dst, const char *src, int flag)
{
	char	*buf;
	size_t	 len;

	buf = xreallocarray(NULL, 4, strlen(src) + 1);
	len = utf8_strvis(buf, src, strlen(src), flag);

	*dst = xrealloc(buf, len + 1);
	return (len);
}

/* Same as utf8_strvis but allocate the buffer. */
size_t
utf8_stravisx(char **dst, const char *src, size_t srclen, int flag)
{
	char	*buf;
	size_t	 len;

	buf = xreallocarray(NULL, 4, srclen + 1);
	len = utf8_strvis(buf, src, srclen, flag);

	*dst = xrealloc(buf, len + 1);
	return (len);
}

/* Does this string contain anything that isn't valid UTF-8? */
int
utf8_isvalid(const char *s)
{
	struct utf8_data ud;

	while (*s != '\0') {
		if (utf8_read(&ud, &s) == UTF8_DONE)
			continue;
		if (*s != '\t' && *s != '\n' && (*s < 0x20 || *s > 0x7e))
			return (0);
		s++;
	}
	return (1);
}

/*
 * Sanitize a string, changing any UTF-8 characters to '_'. Caller should free
 * the returned string. Anything not valid printable ASCII or UTF-8 is
 * stripped.
 */
char *
utf8_sanitize(const char *src)
{
	char		*dst = NULL;
	size_t		 n = 0;
	struct utf8_data ud;
	u_int		 i;

	while (*src != '\0') {
		dst = xreallocarray(dst, n + 1, sizeof *dst);
		if (utf8_read(&ud, &src) == UTF8_DONE) {
			/* Zero-width characters append nothing, so skip. */
			if (ud.width != 0)
				dst = xreallocarray(dst, n + ud.width, sizeof *dst);
			for (i = 0; i < ud.width; i++)
				dst[n++] = '_';
			continue;
		}
		if (*src > 0x1f && *src < 0x7f)
			dst[n++] = *src;
		else
			dst[n++] = '_';
		src++;
	}
	dst = xreallocarray(dst, n + 1, sizeof *dst);
	dst[n] = '\0';
	return (dst);
}

/* Get UTF-8 buffer length. */
size_t
utf8_strlen(const struct utf8_data *s)
{
	size_t	i;

	for (i = 0; s[i].size != 0; i++)
		/* nothing */;
	return (i);
}

/* Work out how many UTF-8 characters make up one cell and its width. */
size_t
utf8_cellwidth(const struct utf8_data *s, ssize_t n, u_int *width)
{
	struct utf8_data	cell;
	ssize_t			i;

	if (n == 0 || s->size == 0) {
		*width = 0;
		return (0);
	}
	*width = s->width;
	if (n == 1 || !utf8_starts_cluster(s))
		return (1);

	memcpy(&cell, s, sizeof cell);
	for (i = 1; i != n && s[i].size != 0; i++) {
		if (cell.size + s[i].size > sizeof cell.data)
			break;
		if (!utf8_join(&cell, &s[i], width)) {
			if (s[i].width != 0 || utf8_is_vs(&s[i]))
				break;
		}
		memcpy(cell.data + cell.size, s[i].data, s[i].size);
		cell.size += s[i].size;
		cell.have = cell.size;
		cell.width = *width;
	}
	return (i);
}

/* Get UTF-8 string width. */
u_int
utf8_strwidth(const struct utf8_data *s, ssize_t n)
{
	size_t	used;
	u_int	width = 0, cw;

	while ((used = utf8_cellwidth(s, n, &cw)) != 0) {
		width += cw;
		s += used;
		if (n > 0)
			n -= used;
	}
	return (width);
}

/*
 * Convert a string into a buffer of UTF-8 characters. Terminated by size == 0.
 * Caller frees.
 */
struct utf8_data *
utf8_fromcstr(const char *src)
{
	struct utf8_data	*dst;
	size_t			 n = 0;

	dst = xreallocarray(NULL, strlen(src) + 1, sizeof *dst);
	while (*src != '\0') {
		if (utf8_read(&dst[n], &src) == UTF8_DONE) {
			n++;
			continue;
		}
		utf8_set(&dst[n], *src);
		n++;
		src++;
	}
	dst[n].size = 0;
	return (dst);
}

/* Convert from a buffer of UTF-8 characters into a string. Caller frees. */
char *
utf8_tocstr(struct utf8_data *src)
{
	char	*dst = NULL;
	size_t	 n = 0;

	for(; src->size != 0; src++) {
		dst = xreallocarray(dst, n + src->size, 1);
		memcpy(dst + n, src->data, src->size);
		n += src->size;
	}
	dst = xreallocarray(dst, n + 1, 1);
	dst[n] = '\0';
	return (dst);
}

/* Get width of UTF-8 string. */
u_int
utf8_cstrwidth(const char *s)
{
	struct utf8_data	tmp;
	u_int			width;

	width = 0;
	while (*s != '\0') {
		if (utf8_read(&tmp, &s) == UTF8_DONE) {
			s = utf8_join_cluster(&tmp, s);
			width += tmp.width;
			continue;
		}
		if (*s > 0x1f && *s != 0x7f)
			width++;
		s++;
	}
	return (width);
}

/* Pad UTF-8 string to width on the left. Caller frees. */
char *
utf8_padcstr(const char *s, u_int width)
{
	size_t	 slen;
	char	*out;
	u_int	 n, i;

	n = utf8_cstrwidth(s);
	if (n >= width)
		return (xstrdup(s));

	slen = strlen(s);
	out = xmalloc(slen + 1 + (width - n));
	memcpy(out, s, slen);
	for (i = n; i < width; i++)
		out[slen++] = ' ';
	out[slen] = '\0';
	return (out);
}

/* Pad UTF-8 string to width on the right. Caller frees. */
char *
utf8_rpadcstr(const char *s, u_int width)
{
	size_t	 slen;
	char	*out;
	u_int	 n, i;

	n = utf8_cstrwidth(s);
	if (n >= width)
		return (xstrdup(s));

	slen = strlen(s);
	out = xmalloc(slen + 1 + (width - n));
	for (i = 0; i < width - n; i++)
		out[i] = ' ';
	memcpy(out + i, s, slen);
	out[i + slen] = '\0';
	return (out);
}

/* Check if a string contains UTF-8 data. */
int
utf8_cstrhas(const char *s, const struct utf8_data *ud)
{
	struct utf8_data	*copy, *loop;
	int			 found = 0;

	copy = utf8_fromcstr(s);
	for (loop = copy; loop->size != 0; loop++) {
		if (loop->size != ud->size)
			continue;
		if (memcmp(loop->data, ud->data, loop->size) == 0) {
			found = 1;
			break;
		}
	}
	free(copy);

	return (found);
}
