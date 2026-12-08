/* $OpenBSD: format-draw.c,v 1.38 2026/10/23 06:37:28 nicm Exp $ */

/*
 * Copyright (c) 2019 Nicholas Marriott <nicholas.marriott@gmail.com>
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

#include <stdlib.h>
#include <string.h>

#include "tmux.h"

/* Format range. */
struct format_range {
	u_int				 index;
	struct screen			*s;

	u_int				 start;
	u_int				 end;

	enum style_range_type		 type;
	u_int				 argument;
	char                             string[16];

	TAILQ_ENTRY(format_range)	 entry;
};
TAILQ_HEAD(format_ranges, format_range);

/* The style at a point in a format. */
struct format_style {
	struct style		sy;
	struct grid_cell	cur_def;
	struct grid_cell	base_def;
	int			fill;
};

/* A single line of a format. */
struct format_line {
	char			*chunk;
	struct format_style	 fs;		/* at the start of the line */
	int			 in_list;
	int			 has_focus;
	int			 marker;	/* 0 = none, 1 = up, 2 = down */
};

/* State when splitting a format into lines. */
struct format_lines {
	struct format_line	*lines;
	u_int			 nlines;
	struct format_line	 current;
};

/* Does this range match this style? */
static int
format_is_type(struct format_range *fr, struct style *sy)
{
	if (fr->type != sy->range_type)
		return (0);
	switch (fr->type) {
	case STYLE_RANGE_NONE:
	case STYLE_RANGE_LEFT:
	case STYLE_RANGE_RIGHT:
	case STYLE_RANGE_CONTROL:
		return (1);
	case STYLE_RANGE_PANE:
	case STYLE_RANGE_WINDOW:
	case STYLE_RANGE_SESSION:
		return (fr->argument == sy->range_argument);
	case STYLE_RANGE_USER:
		return (strcmp(fr->string, sy->range_string) == 0);
	}
	return (1);
}

/* Free a range. */
static void
format_free_range(struct format_ranges *frs, struct format_range *fr)
{
	TAILQ_REMOVE(frs, fr, entry);
	free(fr);
}

/* Fix range positions. */
static void
format_update_ranges(struct format_ranges *frs, struct screen *s, u_int offset,
    u_int start, u_int width)
{
	struct format_range	*fr, *fr1;

	if (frs == NULL)
		return;

	TAILQ_FOREACH_SAFE(fr, frs, entry, fr1) {
		if (fr->s != s)
			continue;

		if (fr->end <= start || fr->start >= start + width) {
			format_free_range(frs, fr);
			continue;
		}

		if (fr->start < start)
			fr->start = start;
		if (fr->end > start + width)
			fr->end = start + width;
		if (fr->start == fr->end) {
			format_free_range(frs, fr);
			continue;
		}

		fr->start -= start;
		fr->end -= start;

		fr->start += offset;
		fr->end += offset;
	}
}

/* Draw a part of the format. */
static void
format_draw_put(struct screen_write_ctx *octx, u_int ocx, u_int ocy,
    struct screen *s, struct format_ranges *frs, u_int offset, u_int start,
    u_int width)
{
	/*
	 * The offset is how far from the cursor on the target screen; start
	 * and width how much to copy from the source screen.
	 */
	screen_write_cursormove(octx, ocx + offset, ocy, 0);
	screen_write_fast_copy(octx, s, start, 0, width, 1);
	format_update_ranges(frs, s, offset, start, width);
}

/* Draw list part of format. */
static void
format_draw_put_list(struct screen_write_ctx *octx,
    u_int ocx, u_int ocy, u_int offset, u_int width, struct screen *list,
    struct screen *list_left, struct screen *list_right, int focus_start,
    int focus_end, struct format_ranges *frs)
{
	u_int	start, focus_centre;

	/* If there is enough space for the list, draw it entirely. */
	if (width >= list->cx) {
		format_draw_put(octx, ocx, ocy, list, frs, offset, 0, width);
		return;
	}

	/* The list needs to be trimmed. Try to keep the focus visible. */
	focus_centre = focus_start + (focus_end - focus_start) / 2;
	if (focus_centre < width / 2)
		start = 0;
	else
		start = focus_centre - width / 2;
	if (start + width > list->cx)
		start = list->cx - width;

	/* Draw <> markers at either side if needed. */
	if (start != 0 && width > list_left->cx) {
		screen_write_cursormove(octx, ocx + offset, ocy, 0);
		screen_write_fast_copy(octx, list_left, 0, 0, list_left->cx, 1);
		offset += list_left->cx;
		start += list_left->cx;
		width -= list_left->cx;
	}
	if (start + width < list->cx && width > list_right->cx) {
		screen_write_cursormove(octx, ocx + offset + width -
		    list_right->cx, ocy, 0);
		screen_write_fast_copy(octx, list_right, 0, 0, list_right->cx,
		    1);
		width -= list_right->cx;
	}

	/* Draw the list screen itself. */
	format_draw_put(octx, ocx, ocy, list, frs, offset, start, width);
}

/* Draw format with no list. */
static void
format_draw_none(struct screen_write_ctx *octx, u_int available, u_int ocx,
    u_int ocy, struct screen *left, struct screen *centre, struct screen *right,
    struct screen *abs_centre, struct format_ranges *frs)
{
	u_int	width_left, width_centre, width_right, width_abs_centre;

	width_left = left->cx;
	width_centre = centre->cx;
	width_right = right->cx;
	width_abs_centre = abs_centre->cx;

	/*
	 * Try to keep as much of the left and right as possible at the expense
	 * of the centre.
	 */
	while (width_left + width_centre + width_right > available) {
		if (width_centre > 0)
			width_centre--;
		else if (width_right > 0)
			width_right--;
		else
			width_left--;
	}

	/* Write left. */
	format_draw_put(octx, ocx, ocy, left, frs, 0, 0, width_left);

	/* Write right at available - width_right. */
	format_draw_put(octx, ocx, ocy, right, frs,
	    available - width_right,
	    right->cx - width_right,
	    width_right);

	/*
	 * Write centre halfway between
	 *     width_left
	 * and
	 *     available - width_right.
	 */
	format_draw_put(octx, ocx, ocy, centre, frs,
	    width_left
	    + ((available - width_right) - width_left) / 2
	    - width_centre / 2,
	    centre->cx / 2 - width_centre / 2,
	    width_centre);

	/*
	 * Write abs_centre in the perfect centre of all horizontal space.
	 */
	if (width_abs_centre > available)
		width_abs_centre = available;
	format_draw_put(octx, ocx, ocy, abs_centre, frs,
	    (available - width_abs_centre) / 2,
	    0,
	    width_abs_centre);
}

/* Append the text after a list to its alignment screen. */
static void
format_draw_merge(struct screen *s, u_int width, struct screen *after,
    u_int width_after, struct format_ranges *frs)
{
	struct screen_write_ctx	 ctx;
	struct format_range	*fr;

	format_update_ranges(frs, s, 0, 0, width);
	format_update_ranges(frs, after, width, 0, width_after);

	if (frs != NULL) {
		TAILQ_FOREACH(fr, frs, entry) {
			if (fr->s == after)
				fr->s = s;
		}
	}

	screen_write_start(&ctx, s);
	screen_write_cursormove(&ctx, width, 0, 0);
	screen_write_fast_copy(&ctx, after, 0, 0, width_after, 1);
	screen_write_cursormove(&ctx, width + width_after, 0, 0);
	screen_write_stop(&ctx);
}

/* Draw format with list on the left. */
static void
format_draw_left(struct screen_write_ctx *octx, u_int available, u_int ocx,
    u_int ocy, struct screen *left, struct screen *centre, struct screen *right,
    struct screen *abs_centre, struct screen *list, struct screen *list_left,
    struct screen *list_right, struct screen *after, int focus_start,
    int focus_end, struct format_ranges *frs)
{
	u_int	width_left, width_centre, width_right;
	u_int	width_list, width_after, width_abs_centre;

	width_left = left->cx;
	width_centre = centre->cx;
	width_right = right->cx;
	width_abs_centre = abs_centre->cx;
	width_list = list->cx;
	width_after = after->cx;

	/*
	 * Trim first the centre, then the list, then the right, then after the
	 * list, then the left.
	 */
	while (width_left +
	    width_centre +
	    width_right +
	    width_list +
	    width_after > available) {
		if (width_centre > 0)
			width_centre--;
		else if (width_list > 0)
			width_list--;
		else if (width_right > 0)
			width_right--;
		else if (width_after > 0)
			width_after--;
		else
			width_left--;
	}

	/* If there is no list left, pass off to the no list function. */
	if (width_list == 0) {
		format_update_ranges(frs, list, 0, 0, 0);
		format_draw_merge(left, width_left, after, width_after, frs);

		format_draw_none(octx, available, ocx, ocy, left, centre,
		    right, abs_centre, frs);
		return;
	}

	/* Write left at 0. */
	format_draw_put(octx, ocx, ocy, left, frs, 0, 0, width_left);

	/* Write right at available - width_right. */
	format_draw_put(octx, ocx, ocy, right, frs,
	    available - width_right,
	    right->cx - width_right,
	    width_right);

	/* Write after at width_left + width_list. */
	format_draw_put(octx, ocx, ocy, after, frs,
	    width_left + width_list,
	    0,
	    width_after);

	/*
	 * Write centre halfway between
	 *     width_left + width_list + width_after
	 * and
	 *     available - width_right.
	 */
	format_draw_put(octx, ocx, ocy, centre, frs,
	    (width_left + width_list + width_after)
	    + ((available - width_right)
		- (width_left + width_list + width_after)) / 2
	    - width_centre / 2,
	    centre->cx / 2 - width_centre / 2,
	    width_centre);

	/*
	 * The list now goes from
	 *     width_left
	 * to
	 *     width_left + width_list.
	 * If there is no focus given, keep the left in focus.
	 */
	if (focus_start == -1 || focus_end == -1)
		focus_start = focus_end = 0;
	format_draw_put_list(octx, ocx, ocy, width_left, width_list, list,
	    list_left, list_right, focus_start, focus_end, frs);

	/*
	 * Write abs_centre in the perfect centre of all horizontal space.
	 */
	if (width_abs_centre > available)
		width_abs_centre = available;
	format_draw_put(octx, ocx, ocy, abs_centre, frs,
	    (available - width_abs_centre) / 2,
	    0,
	    width_abs_centre);
}

/* Draw format with list in the centre. */
static void
format_draw_centre(struct screen_write_ctx *octx, u_int available, u_int ocx,
    u_int ocy, struct screen *left, struct screen *centre, struct screen *right,
    struct screen *abs_centre, struct screen *list, struct screen *list_left,
    struct screen *list_right, struct screen *after, int focus_start,
    int focus_end, struct format_ranges *frs)
{
	u_int	width_left, width_centre, width_right, middle;
	u_int	width_list, width_after, width_abs_centre;

	width_left = left->cx;
	width_centre = centre->cx;
	width_right = right->cx;
	width_abs_centre = abs_centre->cx;
	width_list = list->cx;
	width_after = after->cx;

	/*
	 * Trim first the list, then after the list, then the centre, then the
	 * right, then the left.
	 */
	while (width_left +
	    width_centre +
	    width_right +
	    width_list +
	    width_after > available) {
		if (width_list > 0)
			width_list--;
		else if (width_after > 0)
			width_after--;
		else if (width_centre > 0)
			width_centre--;
		else if (width_right > 0)
			width_right--;
		else
			width_left--;
	}

	/* If there is no list left, pass off to the no list function. */
	if (width_list == 0) {
		format_update_ranges(frs, list, 0, 0, 0);
		format_draw_merge(centre, width_centre, after, width_after, frs);

		format_draw_none(octx, available, ocx, ocy, left, centre,
		    right, abs_centre, frs);
		return;
	}

	/* Write left at 0. */
	format_draw_put(octx, ocx, ocy, left, frs, 0, 0, width_left);

	/* Write right at available - width_right. */
	format_draw_put(octx, ocx, ocy, right, frs,
	    available - width_right,
	    right->cx - width_right,
	    width_right);

	/*
	 * All three centre sections are offset from the middle of the
	 * available space.
	 */
	middle = (width_left + ((available - width_right) - width_left) / 2);

	/*
	 * Write centre at
	 *     middle - width_list / 2 - width_centre.
	 */
	format_draw_put(octx, ocx, ocy, centre, frs,
	    middle - width_list / 2 - width_centre,
	    0,
	    width_centre);

	/*
	 * Write after at
	 *     middle - width_list / 2 + width_list
	 */
	format_draw_put(octx, ocx, ocy, after, frs,
	    middle - width_list / 2 + width_list,
	    0,
	    width_after);

	/*
	 * The list now goes from
	 *     middle - width_list / 2
	 * to
	 *     middle + width_list / 2
	 * If there is no focus given, keep the centre in focus.
	 */
	if (focus_start == -1 || focus_end == -1)
		focus_start = focus_end = list->cx / 2;
	format_draw_put_list(octx, ocx, ocy, middle - width_list / 2,
	    width_list, list, list_left, list_right, focus_start, focus_end,
	    frs);

	/*
	 * Write abs_centre in the perfect centre of all horizontal space.
	 */
	if (width_abs_centre > available)
		width_abs_centre = available;
	format_draw_put(octx, ocx, ocy, abs_centre, frs,
	    (available - width_abs_centre) / 2,
	    0,
	    width_abs_centre);
}

/* Draw format with list on the right. */
static void
format_draw_right(struct screen_write_ctx *octx, u_int available, u_int ocx,
    u_int ocy, struct screen *left, struct screen *centre, struct screen *right,
    struct screen *abs_centre,     struct screen *list,
    struct screen *list_left, struct screen *list_right, struct screen *after,
    int focus_start, int focus_end, struct format_ranges *frs)
{
	u_int	width_left, width_centre, width_right;
	u_int	width_list, width_after, width_abs_centre;

	width_left = left->cx;
	width_centre = centre->cx;
	width_right = right->cx;
	width_abs_centre = abs_centre->cx;
	width_list = list->cx;
	width_after = after->cx;

	/*
	 * Trim first the centre, then the list, then the right, then
	 * after the list, then the left.
	 */
	while (width_left +
	    width_centre +
	    width_right +
	    width_list +
	    width_after > available) {
		if (width_centre > 0)
			width_centre--;
		else if (width_list > 0)
			width_list--;
		else if (width_right > 0)
			width_right--;
		else if (width_after > 0)
			width_after--;
		else
			width_left--;
	}

	/* If there is no list left, pass off to the no list function. */
	if (width_list == 0) {
		format_update_ranges(frs, list, 0, 0, 0);
		format_draw_merge(right, width_right, after, width_after, frs);

		format_draw_none(octx, available, ocx, ocy, left, centre,
		    right, abs_centre, frs);
		return;
	}

	/* Write left at 0. */
	format_draw_put(octx, ocx, ocy, left, frs, 0, 0, width_left);

	/* Write after at available - width_after. */
	format_draw_put(octx, ocx, ocy, after, frs,
	    available - width_after,
	    after->cx - width_after,
	    width_after);

	/*
	 * Write right at
	 *     available - width_right - width_list - width_after.
	 */
	format_draw_put(octx, ocx, ocy, right, frs,
	    available - width_right - width_list - width_after,
	    0,
	    width_right);

	/*
	 * Write centre halfway between
	 *     width_left
	 * and
	 *     available - width_right - width_list - width_after.
	 */
	format_draw_put(octx, ocx, ocy, centre, frs,
	    width_left
	    + ((available - width_right - width_list - width_after)
		- width_left) / 2
	    - width_centre / 2,
	    centre->cx / 2 - width_centre / 2,
	    width_centre);

	/*
	 * The list now goes from
	 *     available - width_list - width_after
	 * to
	 *     available - width_after
	 * If there is no focus given, keep the right in focus.
	 */
	if (focus_start == -1 || focus_end == -1)
		focus_start = focus_end = 0;
	format_draw_put_list(octx, ocx, ocy, available - width_list -
	    width_after, width_list, list, list_left, list_right, focus_start,
	    focus_end, frs);

	/*
	 * Write abs_centre in the perfect centre of all horizontal space.
	 */
	if (width_abs_centre > available)
		width_abs_centre = available;
	format_draw_put(octx, ocx, ocy, abs_centre, frs,
	    (available - width_abs_centre) / 2,
	    0,
	    width_abs_centre);
}

static void
format_draw_absolute_centre(struct screen_write_ctx *octx, u_int available,
    u_int ocx, u_int ocy, struct screen *left, struct screen *centre,
    struct screen *right, struct screen *abs_centre, struct screen *list,
    struct screen *list_left, struct screen *list_right, struct screen *after,
    int focus_start, int focus_end, struct format_ranges *frs)
{
	u_int	width_left, width_centre, width_right, width_abs_centre;
	u_int	width_list, width_after, middle, abs_centre_offset;

	width_left = left->cx;
	width_centre = centre->cx;
	width_right = right->cx;
	width_abs_centre = abs_centre->cx;
	width_list = list->cx;
	width_after = after->cx;

	/*
	 * Trim first centre, then the right, then the left.
	 */
	while (width_left +
	    width_centre +
	    width_right > available) {
		if (width_centre > 0)
			width_centre--;
		else if (width_right > 0)
			width_right--;
		else
			width_left--;
	}

	/*
	 * We trim list after and abs_centre independently, as we are drawing
	 * them over the rest. Trim first the list, then after the list, then
	 * abs_centre.
	 */
	while (width_list + width_after + width_abs_centre > available) {
		if (width_list > 0)
			width_list--;
		else if (width_after > 0)
			width_after--;
		else
			width_abs_centre--;
	}

	/* Write left at 0. */
	format_draw_put(octx, ocx, ocy, left, frs, 0, 0, width_left);

	/* Write right at available - width_right. */
	format_draw_put(octx, ocx, ocy, right, frs,
	    available - width_right,
	    right->cx - width_right,
	    width_right);

	/*
	 * Keep writing centre at the relative centre. Only the list is written
	 * in the absolute centre of the horizontal space.
	 */
	middle = (width_left + ((available - width_right) - width_left) / 2);

	/*
	 * Write centre at
	 *     middle - width_centre.
	 */
	format_draw_put(octx, ocx, ocy, centre, frs,
		middle - width_centre,
		0,
		width_centre);

	/*
	 * If there is no focus given, keep the centre in focus.
	 */
	if (focus_start == -1 || focus_end == -1)
		focus_start = focus_end = list->cx / 2;

	/*
	 * We centre abs_centre and the list together, so their shared centre is
	 * in the perfect centre of horizontal space.
	 */
	abs_centre_offset = (available - width_list - width_abs_centre) / 2;

	/*
	 * Write abs_centre before the list.
	 */
	format_draw_put(octx, ocx, ocy, abs_centre, frs, abs_centre_offset,
	    0, width_abs_centre);
	abs_centre_offset += width_abs_centre;

	/*
	 * Draw the list in the absolute centre
	 */
	format_draw_put_list(octx, ocx, ocy, abs_centre_offset, width_list,
	    list, list_left, list_right, focus_start, focus_end, frs);
	abs_centre_offset += width_list;

	/*
	 * Write after at the end of the centre
	 */
	format_draw_put(octx, ocx, ocy, after, frs, abs_centre_offset, 0,
	    width_after);
}

/* Get width and count of any leading #s. */
static const char *
format_leading_hashes(const char *cp, u_int *n, u_int *width)
{
	for (*n = 0; cp[*n] == '#'; (*n)++)
		/* nothing */;
	if (*n == 0) {
		*width = 0;
		return (cp);
	}
	if (cp[*n] != '[') {
		if ((*n % 2) == 0)
			*width = (*n / 2);
		else
			*width = (*n / 2) + 1;
		return (cp + *n);
	}
	*width = (*n / 2);
	if ((*n % 2) == 0) {
		/*
		 * An even number of #s means that all #s are escaped, so not a
		 * style. The caller should not skip this. Return pointing to
		 * the [.
		 */
		return (cp + *n);
	}
	/* This is a style, so return pointing to the #. */
	return (cp + *n - 1);
}

/* Draw multiple characters. */
static void
format_draw_many(struct screen_write_ctx *ctx, struct style *sy, char ch,
    u_int n)
{
	u_int	i;

	utf8_set(&sy->gc.data, ch);
	for (i = 0; i < n; i++)
		screen_write_cell(ctx, &sy->gc);
}

/* Set up the style at the start of a format. */
static void
format_init_style(struct format_style *fs, const struct grid_cell *base)
{
	memcpy(&fs->base_def, base, sizeof fs->base_def);
	memcpy(&fs->cur_def, base, sizeof fs->cur_def);
	style_set(&fs->sy, base);
	fs->fill = -1;
}

/*
 * Update the defaults if a style pushed, popped or set them. The previous cell
 * is the one in use before the style.
 */
static void
format_update_defaults(struct style *sy, const struct grid_cell *previous,
    struct grid_cell *cur_def, struct grid_cell *base_def)
{
	if (sy->default_type == STYLE_DEFAULT_PUSH) {
		memcpy(cur_def, previous, sizeof *cur_def);
		sy->default_type = STYLE_DEFAULT_BASE;
	} else if (sy->default_type == STYLE_DEFAULT_POP) {
		memcpy(cur_def, base_def, sizeof *cur_def);
		sy->default_type = STYLE_DEFAULT_BASE;
	} else if (sy->default_type == STYLE_DEFAULT_SET) {
		memcpy(base_def, previous, sizeof *base_def);
		memcpy(cur_def, previous, sizeof *cur_def);
		sy->default_type = STYLE_DEFAULT_BASE;
	}
}

/* Draw a format to a screen, starting with a style. */
static void
format_draw1(struct screen_write_ctx *octx, const struct format_style *fs,
    u_int available, const char *expanded, struct style_ranges *srs,
    int flags)
{
	enum { LEFT,
	       CENTRE,
	       RIGHT,
	       ABSOLUTE_CENTRE,
	       LIST,
	       LIST_LEFT,
	       LIST_RIGHT,
	       AFTER,
	       TOTAL } current = LEFT, last = LEFT;
	const char	        *names[] = { "LEFT",
					     "CENTRE",
					     "RIGHT",
					     "ABSOLUTE_CENTRE",
					     "LIST",
					     "LIST_LEFT",
					     "LIST_RIGHT",
					     "AFTER" };
	size_t			 size = strlen(expanded);
	struct screen		*os = octx->s, s[TOTAL];
	struct hyperlinks	*hl = os->hyperlinks;
	struct screen_write_ctx	 ctx[TOTAL];
	u_int			 ocx = os->cx, ocy = os->cy, n, i, width[TOTAL];
	u_int			 map[] = { LEFT,
					   LEFT,
					   CENTRE,
					   RIGHT,
					   ABSOLUTE_CENTRE };
	int			 focus_start = -1, focus_end = -1;
	int			 list_state = -1, fill, even, error = 0;
	enum style_align	 list_align = STYLE_ALIGN_DEFAULT;
	struct grid_cell	 gc, cur_def, base_def;
	struct style		 sy, saved_sy;
	struct utf8_data	*ud = &sy.gc.data;
	const char		*cp, *end, *link_uri;
	enum utf8_state		 more;
	char			*tmp;
	struct format_range	*fr = NULL, *fr1;
	struct format_ranges	 frs;
	struct style_range	*sr;

	memcpy(&base_def, &fs->base_def, sizeof base_def);
	memcpy(&cur_def, &fs->cur_def, sizeof cur_def);
	memcpy(&sy, &fs->sy, sizeof sy);
	fill = fs->fill;
	TAILQ_INIT(&frs);
	log_debug("%s: %s", __func__, expanded);

	/*
	 * We build three screens for left, right, centre alignment, one for
	 * the list, one for anything after the list and two for the list left
	 * and right markers.
	 */
	for (i = 0; i < TOTAL; i++) {
		screen_init(&s[i], size, 1, 0);
		screen_write_start(&ctx[i], &s[i]);
		screen_write_clearendofline(&ctx[i], cur_def.bg);
		width[i] = 0;
	}

	/*
	 * Treat the starting style like a parsed style: apply the flags and
	 * begin with its alignment, hyperlink and range. It is only different
	 * from the base for a line during a multiline format, which is drawn
	 * without its list.
	 */
	if (flags & FORMAT_DRAW_DEFAULT_COLOURS) {
		sy.gc.bg = base_def.bg;
		sy.gc.fg = base_def.fg;
	}
	if (flags & FORMAT_DRAW_NO_LIST)
		sy.list = STYLE_LIST_OFF;
	current = last = map[sy.align];
	link_uri = style_link(&sy);
	if (link_uri != NULL && hl != NULL)
		sy.gc.link = hyperlinks_put(hl, link_uri, link_uri);
	else
		sy.gc.link = 0;
	if (srs != NULL && sy.range_type != STYLE_RANGE_NONE) {
		fr = xcalloc(1, sizeof *fr);
		fr->index = current;

		fr->s = &s[current];
		fr->start = s[current].cx;

		fr->type = sy.range_type;
		fr->argument = sy.range_argument;
		strlcpy(fr->string, sy.range_string, sizeof fr->string);
	}

	/*
	 * Walk the string and add to the corresponding screens, parsing styles
	 * as we go.
	 */
	cp = expanded;
	while (*cp != '\0') {
		/* Handle sequences of #. */
		if (cp[0] == '#' && cp[1] != '[' && cp[1] != '\0') {
			for (n = 1; cp[n] == '#'; n++)
				 /* nothing */;
			even = ((n % 2) == 0);
			if (cp[n] != '[') {
				cp += n;
				if (even)
					n = (n / 2);
				else
					n = (n / 2) + 1;
				width[current] += n;
				format_draw_many(&ctx[current], &sy, '#', n);
				continue;
			}
			if (even)
				cp += (n + 1);
			else
				cp += (n - 1);
			if (sy.ignore)
				continue;
			format_draw_many(&ctx[current], &sy, '#', n / 2);
			width[current] += (n / 2);
			if (even) {
				utf8_set(ud, '[');
				screen_write_cell(&ctx[current], &sy.gc);
				width[current]++;
			}
			continue;
		}

		/* Is this not a style? */
		if (cp[0] != '#' || cp[1] != '[' || sy.ignore) {
			/* See if this is a UTF-8 character. */
			if ((more = utf8_open(ud, *cp)) == UTF8_MORE) {
				while (*++cp != '\0' && more == UTF8_MORE)
					more = utf8_append(ud, *cp);
				if (more != UTF8_DONE)
					cp -= ud->have;
				else
					cp = utf8_join_cluster(ud, cp);
			}

			/* Not a UTF-8 character - ASCII or not valid. */
			if (more != UTF8_DONE) {
				if (*cp < 0x20 || *cp > 0x7e) {
					/* Ignore nonprintable characters. */
					cp++;
					continue;
				}
				utf8_set(ud, *cp);
				cp++;
			}

			/* Draw the cell to the current screen. */
			screen_write_cell(&ctx[current], &sy.gc);
			width[current] += ud->width;
			continue;
		}

		/* This is a style. Work out where the end is and parse it. */
		end = format_skip(cp + 2, "]");
		if (end == NULL) {
			log_debug("%s: no terminating ] at '%s'", __func__,
			    cp + 2);
			error = 1;
			break;
		}
		tmp = xstrndup(cp + 2, end - (cp + 2));
		style_copy(&saved_sy, &sy);
		if (style_parse(&sy, &cur_def, tmp) != 0) {
			log_debug("%s: invalid style '%s'", __func__, tmp);
			free(tmp);
			cp = end + 1;
			continue;
		}
		log_debug("%s: style '%s' -> '%s'", __func__, tmp,
		    style_tostring(&sy));
		free(tmp);
		if (flags & FORMAT_DRAW_DEFAULT_COLOURS) {
			sy.gc.bg = base_def.bg;
			sy.gc.fg = base_def.fg;
		}
		if (flags & FORMAT_DRAW_NO_LIST)
			sy.list = STYLE_LIST_OFF;

		/*
		 * Resolve any hyperlink and store it in the cell. The URI
		 * doubles as the internal ID so repeated links share one entry
		 * and the ID stays stable across redraws.
		 */
		link_uri = style_link(&sy);
		if (link_uri != NULL && hl != NULL)
			sy.gc.link = hyperlinks_put(hl, link_uri, link_uri);
		else
			sy.gc.link = 0;

		/* If this style has a fill colour, store it for later. */
		if (sy.fill != 8)
			fill = sy.fill;

		/* If this style pushed or popped the default, update it. */
		format_update_defaults(&sy, &saved_sy.gc, &cur_def, &base_def);

		/* Check the list state. */
		switch (sy.list) {
		case STYLE_LIST_ON:
			/*
			 * Entering the list, exiting a marker, or exiting the
			 * focus.
			 */
			if (list_state != 0) {
				if (fr != NULL) { /* abort any region */
					free(fr);
					fr = NULL;
				}
				list_state = 0;
				list_align = sy.align;
			}

			/* End the focus if started. */
			if (focus_start != -1 && focus_end == -1)
				focus_end = s[LIST].cx;

			current = LIST;
			break;
		case STYLE_LIST_FOCUS:
			/* Entering the focus. */
			if (list_state != 0) /* not inside the list */
				break;
			if (focus_start == -1) /* focus already started */
				focus_start = s[LIST].cx;
			break;
		case STYLE_LIST_OFF:
			/* Exiting or outside the list. */
			if (list_state == 0) {
				if (fr != NULL) { /* abort any region */
					free(fr);
					fr = NULL;
				}
				if (focus_start != -1 && focus_end == -1)
					focus_end = s[LIST].cx;

				map[list_align] = AFTER;
				if (list_align == STYLE_ALIGN_LEFT)
					map[STYLE_ALIGN_DEFAULT] = AFTER;
				list_state = 1;
			}
			current = map[sy.align];
			break;
		case STYLE_LIST_LEFT_MARKER:
			/* Entering left marker. */
			if (list_state != 0) /* not inside the list */
				break;
			if (s[LIST_LEFT].cx != 0) /* already have marker */
				break;
			if (fr != NULL) { /* abort any region */
				free(fr);
				fr = NULL;
			}
			if (focus_start != -1 && focus_end == -1)
				focus_start = focus_end = -1;
			current = LIST_LEFT;
			break;
		case STYLE_LIST_RIGHT_MARKER:
			/* Entering right marker. */
			if (list_state != 0) /* not inside the list */
				break;
			if (s[LIST_RIGHT].cx != 0) /* already have marker */
				break;
			if (fr != NULL) { /* abort any region */
				free(fr);
				fr = NULL;
			}
			if (focus_start != -1 && focus_end == -1)
				focus_start = focus_end = -1;
			current = LIST_RIGHT;
			break;
		}
		if (current != last) {
			log_debug("%s: change %s -> %s", __func__,
			    names[last], names[current]);
			last = current;
		}

		/*
		 * Check if the range style has changed and if so end the
		 * current range and start a new one if needed.
		 */
		if (srs != NULL) {
			if (fr != NULL && !format_is_type(fr, &sy)) {
				if (s[current].cx != fr->start) {
					fr->end = s[current].cx;
					TAILQ_INSERT_TAIL(&frs, fr, entry);
				} else
					free(fr);
				fr = NULL;
			}
			if (fr == NULL && sy.range_type != STYLE_RANGE_NONE) {
				fr = xcalloc(1, sizeof *fr);
				fr->index = current;

				fr->s = &s[current];
				fr->start = s[current].cx;

				fr->type = sy.range_type;
				fr->argument = sy.range_argument;
				strlcpy(fr->string, sy.range_string,
				    sizeof fr->string);
			}
		}

		cp = end + 1;
	}
	free(fr);

	for (i = 0; i < TOTAL; i++) {
		screen_write_stop(&ctx[i]);
		log_debug("%s: width %s is %u", __func__, names[i], width[i]);
	}
	if (error) {
		TAILQ_FOREACH_SAFE(fr, &frs, entry, fr1)
		    format_free_range(&frs, fr);
		goto out;
	}
	if (focus_start != -1 && focus_end != -1)
		log_debug("%s: focus %d-%d", __func__, focus_start, focus_end);
	TAILQ_FOREACH(fr, &frs, entry) {
		log_debug("%s: range %d|%u is %s %u-%u", __func__, fr->type,
		    fr->argument, names[fr->index], fr->start, fr->end);
	}

	/* Clear the available area. */
	if (fill != -1) {
		memcpy(&gc, &grid_default_cell, sizeof gc);
		gc.bg = fill;
		for (i = 0; i < available; i++)
			screen_write_putc(octx, &gc, ' ');
	}

	/*
	 * Draw the screens. How they are arranged depends on where the list
	 * appears.
	 */
	switch (list_align) {
	case STYLE_ALIGN_DEFAULT:
		if (s[LIST].cx != 0 || s[AFTER].cx != 0) {
			/* A list with default alignment is part of the left. */
			format_draw_left(octx, available, ocx, ocy, &s[LEFT],
			    &s[CENTRE], &s[RIGHT], &s[ABSOLUTE_CENTRE],
			    &s[LIST], &s[LIST_LEFT], &s[LIST_RIGHT], &s[AFTER],
			    focus_start, focus_end, &frs);
			break;
		}
		/* No list. */
		format_draw_none(octx, available, ocx, ocy, &s[LEFT],
		    &s[CENTRE], &s[RIGHT], &s[ABSOLUTE_CENTRE], &frs);
		break;
	case STYLE_ALIGN_LEFT:
		/* List is part of the left. */
		format_draw_left(octx, available, ocx, ocy, &s[LEFT],
		    &s[CENTRE], &s[RIGHT], &s[ABSOLUTE_CENTRE], &s[LIST],
		    &s[LIST_LEFT], &s[LIST_RIGHT], &s[AFTER],
		    focus_start, focus_end, &frs);
		break;
	case STYLE_ALIGN_CENTRE:
		/* List is part of the centre. */
		format_draw_centre(octx, available, ocx, ocy, &s[LEFT],
		    &s[CENTRE], &s[RIGHT], &s[ABSOLUTE_CENTRE], &s[LIST],
		    &s[LIST_LEFT], &s[LIST_RIGHT], &s[AFTER],
		    focus_start, focus_end, &frs);
		break;
	case STYLE_ALIGN_RIGHT:
		/* List is part of the right. */
		format_draw_right(octx, available, ocx, ocy, &s[LEFT],
		    &s[CENTRE], &s[RIGHT], &s[ABSOLUTE_CENTRE], &s[LIST],
		    &s[LIST_LEFT], &s[LIST_RIGHT], &s[AFTER],
		    focus_start, focus_end, &frs);
		break;
	case STYLE_ALIGN_ABSOLUTE_CENTRE:
		/* List is in the centre of the entire horizontal space. */
		format_draw_absolute_centre(octx, available, ocx, ocy, &s[LEFT],
		    &s[CENTRE], &s[RIGHT], &s[ABSOLUTE_CENTRE], &s[LIST],
		    &s[LIST_LEFT], &s[LIST_RIGHT], &s[AFTER],
		    focus_start, focus_end, &frs);
		break;
	}

	/* Create ranges to return. */
	TAILQ_FOREACH_SAFE(fr, &frs, entry, fr1) {
		sr = xcalloc(1, sizeof *sr);
		sr->type = fr->type;
		sr->argument = fr->argument;
		strlcpy(sr->string, fr->string, sizeof sr->string);
		sr->start = fr->start;
		sr->end = fr->end;
		TAILQ_INSERT_TAIL(srs, sr, entry);

		switch (sr->type) {
		case STYLE_RANGE_NONE:
			break;
		case STYLE_RANGE_LEFT:
			log_debug("%s: range left at %u-%u", __func__,
			    sr->start, sr->end);
			break;
		case STYLE_RANGE_RIGHT:
			log_debug("%s: range right at %u-%u", __func__,
			    sr->start, sr->end);
			break;
		case STYLE_RANGE_PANE:
			log_debug("%s: range pane|%%%u at %u-%u", __func__,
			    sr->argument, sr->start, sr->end);
			break;
		case STYLE_RANGE_WINDOW:
			log_debug("%s: range window|%u at %u-%u", __func__,
			    sr->argument, sr->start, sr->end);
			break;
		case STYLE_RANGE_SESSION:
			log_debug("%s: range session|$%u at %u-%u", __func__,
			    sr->argument, sr->start, sr->end);
			break;
		case STYLE_RANGE_USER:
			log_debug("%s: range user|%u at %u-%u", __func__,
			    sr->argument, sr->start, sr->end);
			break;
		case STYLE_RANGE_CONTROL:
			log_debug("%s: range control|%u at %u-%u", __func__,
			    sr->argument, sr->start, sr->end);
			break;
		}
		format_free_range(&frs, fr);
	}

out:
	/* Free the screens. */
	for (i = 0; i < TOTAL; i++)
		screen_free(&s[i]);

	/* Restore the original cursor position. */
	screen_write_cursormove(octx, ocx, ocy, 0);
}

/* Draw a format to a screen. */
void
format_draw(struct screen_write_ctx *octx, const struct grid_cell *base,
    u_int available, const char *expanded, struct style_ranges *srs,
    int flags)
{
	struct format_style	fs;

	format_init_style(&fs, base);
	format_draw1(octx, &fs, available, expanded, srs, flags);
}

/* Add a line between start and end to the line array. */
static void
format_draw_lines_add(struct format_lines *fls, const char *start,
    const char *end, const char *suffix)
{
	struct format_line	*fl;

	fls->lines = xreallocarray(fls->lines, fls->nlines + 1,
	    sizeof *fls->lines);
	fl = &fls->lines[fls->nlines++];
	memcpy(fl, &fls->current, sizeof *fl);
	xasprintf(&fl->chunk, "%.*s%s", (int)(end - start), start, suffix);
}

/*
 * End the current line and carry the current style state over to the start of
 * the next line. A marker is a single line so marker state does not carry.
 */
static void
format_draw_lines_break(struct format_lines *fls, struct format_style *fs,
    enum style_list nomarker, const char *start, const char *end)
{
	/* Close any open range at the break; the carried style reopens it. */
	if (fs->sy.range_type != STYLE_RANGE_NONE)
		format_draw_lines_add(fls, start, end, "#[norange]");
	else
		format_draw_lines_add(fls, start, end, "");

	if (fs->sy.list == STYLE_LIST_LEFT_MARKER ||
	    fs->sy.list == STYLE_LIST_RIGHT_MARKER)
		fs->sy.list = nomarker;

	/* The next line starts with the style at the break. */
	memset(&fls->current, 0, sizeof fls->current);
	memcpy(&fls->current.fs, fs, sizeof fls->current.fs);
}

/* A line is classified by the list state its text was drawn under. */
static void
format_draw_lines_text(struct format_lines *fls, const struct style *sy)
{
	struct format_line	*fl = &fls->current;

	switch (sy->list) {
	case STYLE_LIST_ON:
		fl->in_list = 1;
		break;
	case STYLE_LIST_FOCUS:
		fl->in_list = 1;
		fl->has_focus = 1;
		break;
	case STYLE_LIST_LEFT_MARKER:
		if (fl->marker == 0)
			fl->marker = 1;
		break;
	case STYLE_LIST_RIGHT_MARKER:
		if (fl->marker == 0)
			fl->marker = 2;
		break;
	case STYLE_LIST_OFF:
		break;
	}
}

/*
 * Split an expanded format into lines at nl styles and literal newlines,
 * walking the string and parsing styles the same way as format_draw.
 */
static void
format_draw_lines_split(struct format_lines *fls, const char *expanded,
    const struct grid_cell *base)
{
	struct format_style	 fs;
	struct style		 saved_sy;
	enum style_list		 nomarker = STYLE_LIST_OFF;
	const char		*cp, *start, *end;
	char			*tmp;
	u_int			 n;

	format_init_style(&fs, base);
	memcpy(&fls->current.fs, &fs, sizeof fls->current.fs);

	cp = start = expanded;
	while (*cp != '\0') {
		/* Handle sequences of # in the same way as format_draw. */
		if (cp[0] == '#' && cp[1] != '[' && cp[1] != '\0') {
			format_draw_lines_text(fls, &fs.sy);
			for (n = 1; cp[n] == '#'; n++)
				/* nothing */;
			if (cp[n] != '[') {
				cp += n;
				continue;
			}
			if ((n % 2) == 0)
				cp += (n + 1);
			else
				cp += (n - 1);
			continue;
		}

		/* Is this not a style? */
		if (cp[0] != '#' || cp[1] != '[' || fs.sy.ignore) {
			if (*cp == '\n') {
				format_draw_lines_break(fls, &fs, nomarker,
				    start, cp);
				cp++;
				start = cp;
			} else {
				format_draw_lines_text(fls, &fs.sy);
				cp++;
			}
			continue;
		}

		/* This is a style. Work out where the end is and parse it. */
		end = format_skip(cp + 2, "]");
		if (end == NULL)
			break;
		tmp = xstrndup(cp + 2, end - (cp + 2));
		style_copy(&saved_sy, &fs.sy);
		if (style_parse(&fs.sy, &fs.cur_def, tmp) != 0) {
			free(tmp);
			cp = end + 1;
			continue;
		}
		free(tmp);

		/* If this style has a fill colour, store it for later. */
		if (fs.sy.fill != 8)
			fs.fill = fs.sy.fill;

		/* If this style pushed or popped the default, update it. */
		format_update_defaults(&fs.sy, &saved_sy.gc, &fs.cur_def,
		    &fs.base_def);

		/* Track the last list state that was not a marker. */
		if (fs.sy.list != STYLE_LIST_LEFT_MARKER &&
		    fs.sy.list != STYLE_LIST_RIGHT_MARKER)
			nomarker = fs.sy.list;

		/*
		 * End the line after the style if it has a line break, so the
		 * rest of the style (such as norange) applies to the line.
		 */
		if (fs.sy.nl) {
			fs.sy.nl = 0;
			format_draw_lines_break(fls, &fs, nomarker, start,
			    end + 1);
			cp = end + 1;
			start = cp;
			continue;
		}

		cp = end + 1;
	}
	if (cp != start || fls->nlines == 0)
		format_draw_lines_add(fls, start, cp, "");
}

/* Draw one line and give any ranges it produces the line's y position. */
static void
format_draw_line(struct screen_write_ctx *octx,
    const struct format_line *fl, u_int ox, u_int width, u_int py,
    struct style_ranges *srs, int flags)
{
	struct style_ranges	 line_srs;
	struct style_range	*sr, *sr1;

	/* The list styles have already been used to choose the lines. */
	flags |= FORMAT_DRAW_NO_LIST;

	screen_write_cursormove(octx, ox, py, 0);
	if (srs == NULL) {
		format_draw1(octx, &fl->fs, width, fl->chunk, NULL, flags);
		return;
	}
	style_ranges_init(&line_srs);
	format_draw1(octx, &fl->fs, width, fl->chunk, &line_srs, flags);
	TAILQ_FOREACH_SAFE(sr, &line_srs, entry, sr1) {
		TAILQ_REMOVE(&line_srs, sr, entry);
		sr->y = py;
		TAILQ_INSERT_TAIL(srs, sr, entry);
	}
}

/* Draw a format across multiple lines. */
u_int
format_draw_lines(struct screen_write_ctx *octx, const struct grid_cell *base,
    u_int ox, u_int width, u_int height, const char *expanded,
    struct style_ranges *srs, int flags)
{
	struct format_lines	 fls;
	struct format_line	*fl;
	u_int			*top, *list, *bottom;
	u_int			 n_top = 0, n_list = 0, n_bottom = 0;
	u_int			 vis_top, vis_list, vis_bottom, lstart, f;
	u_int			 i, y, ocy = octx->s->cy;
	int			 first_list = -1, last_list = -1;
	int			 up = -1, down = -1;

	if (height == 0)
		return (0);

	memset(&fls, 0, sizeof fls);
	format_draw_lines_split(&fls, expanded, base);

	/* Find the list section and the marker lines. */
	for (i = 0; i < fls.nlines; i++) {
		if (fls.lines[i].marker == 1) {
			if (up == -1)
				up = i;
			continue;
		}
		if (fls.lines[i].marker == 2) {
			if (down == -1)
				down = i;
			continue;
		}
		if (fls.lines[i].in_list) {
			if (first_list == -1)
				first_list = i;
			last_list = i;
		}
	}

	/* Partition the lines into above, inside and below the list. */
	top = xreallocarray(NULL, fls.nlines, sizeof *top);
	list = xreallocarray(NULL, fls.nlines, sizeof *list);
	bottom = xreallocarray(NULL, fls.nlines, sizeof *bottom);
	for (i = 0; i < fls.nlines; i++) {
		if (fls.lines[i].marker != 0)
			continue;
		if (first_list == -1 || (int)i < first_list)
			top[n_top++] = i;
		else if ((int)i <= last_list)
			list[n_list++] = i;
		else
			bottom[n_bottom++] = i;
	}

	/* Trim the list first, then the bottom, then the top. */
	vis_top = n_top;
	vis_list = n_list;
	vis_bottom = n_bottom;
	while (vis_top + vis_list + vis_bottom > height) {
		if (vis_list > 0)
			vis_list--;
		else if (vis_bottom > 0)
			vis_bottom--;
		else
			vis_top--;
	}

	/* Scroll the list to keep the focus line visible. */
	f = 0;
	for (i = 0; i < n_list; i++) {
		if (fls.lines[list[i]].has_focus) {
			f = i;
			break;
		}
	}
	if (vis_list == 0 || f < vis_list / 2)
		lstart = 0;
	else
		lstart = f - vis_list / 2;
	if (lstart + vis_list > n_list)
		lstart = n_list - vis_list;

	/* Draw the lines. */
	y = 0;
	for (i = 0; i < vis_top; i++) {
		fl = &fls.lines[top[i]];
		format_draw_line(octx, fl, ox, width, ocy + y, srs, flags);
		y++;
	}
	/* Markers replace the first and last list lines but never the focus. */
	for (i = 0; i < vis_list; i++) {
		fl = &fls.lines[list[lstart + i]];
		if (lstart + i != f) {
			if (i == 0 && lstart > 0 && up != -1)
				fl = &fls.lines[up];
			else if (i == vis_list - 1 &&
			    lstart + vis_list < n_list && down != -1)
				fl = &fls.lines[down];
		}
		format_draw_line(octx, fl, ox, width, ocy + y, srs, flags);
		y++;
	}
	for (i = 0; i < vis_bottom; i++) {
		fl = &fls.lines[bottom[i]];
		format_draw_line(octx, fl, ox, width, ocy + y, srs, flags);
		y++;
	}

	for (i = 0; i < fls.nlines; i++)
		free(fls.lines[i].chunk);
	free(fls.lines);
	free(top);
	free(list);
	free(bottom);
	return (y);
}

/*
 * Apply a #[] to a style. Return 1 if format_draw would move drawing to
 * another part of the line: into or out of the list or one of its markers,
 * to another alignment outside the list, or onto a new line.
 */
static int
format_apply_style(struct style *sy, const char *cp, const char *end)
{
	struct style		 saved;
	enum style_list		 before, after;
	char			*copy;
	int			 error;

	style_copy(&saved, sy);
	sy->nl = 0;
	copy = xstrndup(cp, end - cp);
	error = style_parse(sy, &grid_default_cell, copy);
	free(copy);
	if (error != 0) {
		/* format_draw ignores a #[] it cannot parse. */
		style_copy(sy, &saved);
		return (0);
	}
	if (sy->nl)
		return (1);

	/* Outside the list, format_draw ignores focus and markers. */
	if (saved.list == STYLE_LIST_OFF && sy->list != STYLE_LIST_ON)
		sy->list = STYLE_LIST_OFF;

	/* The focus is part of the list. */
	before = (saved.list == STYLE_LIST_FOCUS) ? STYLE_LIST_ON : saved.list;
	after = (sy->list == STYLE_LIST_FOCUS) ? STYLE_LIST_ON : sy->list;
	if (before != after)
		return (1);
	if (after != STYLE_LIST_OFF)
		return (0);

	/* No alignment is the same as left. */
	if (saved.align == STYLE_ALIGN_DEFAULT)
		saved.align = STYLE_ALIGN_LEFT;
	return ((sy->align == STYLE_ALIGN_DEFAULT ?
	    STYLE_ALIGN_LEFT : sy->align) != saved.align);
}

/*
 * Join a cluster in the same way as utf8_join_cluster, but carry on across any
 * #[] inside it which leave drawing in the same part of the line, because the
 * cluster is then drawn joined. The style is updated for any #[] joined.
 */
static const char *
format_join_cluster(struct utf8_data *ud, const char *cp, struct style *sy)
{
	struct style	 tmp;
	const char	*end, *next;

	if (!utf8_starts_cluster(ud))
		return (cp);
	for (;;) {
		cp = utf8_join_cluster(ud, cp);
		style_copy(&tmp, sy);
		next = cp;
		while (next[0] == '#' && next[1] == '[') {
			end = format_skip(next + 2, "]");
			if (end == NULL)
				return (cp);
			if (format_apply_style(&tmp, next + 2, end))
				return (cp);
			next = end + 1;
		}
		if (next == cp || (end = utf8_join_cluster(ud, next)) == next)
			return (cp);
		style_copy(sy, &tmp);
		cp = end;
	}
}

/* Copy a cluster, or only the #[] inside it if it is not wanted. */
static char *
format_copy_cluster(char *out, const char *cp, const char *end, int wanted)
{
	const char	*style;

	if (wanted) {
		memcpy(out, cp, end - cp);
		return (out + (end - cp));
	}
	for (; cp < end; cp++) {
		if (cp[0] != '#' || cp[1] != '[')
			continue;
		style = format_skip(cp + 2, "]");
		memcpy(out, cp, style + 1 - cp);
		out += style + 1 - cp;
		cp = style;
	}
	return (out);
}

/* Get width, taking #[] into account. */
u_int
format_width(const char *expanded)
{
	const char		*cp, *end;
	u_int			 n, leading_width, width = 0;
	struct utf8_data	 ud;
	enum utf8_state		 more;
	struct style		 sy;
	int			 clusters;

	style_set(&sy, &grid_default_cell);
	clusters = (utf8_cluster_mode() != UNICODE_CLUSTER_SEPARATE);
	cp = expanded;
	while (*cp != '\0') {
		if (*cp == '#') {
			end = format_leading_hashes(cp, &n, &leading_width);
			width += leading_width;
			cp = end;
			if (*cp == '#') {
				end = format_skip(cp + 2, "]");
				if (end == NULL)
					return (0);
				if (clusters)
					format_apply_style(&sy, cp + 2, end);
				cp = end + 1;
			}
		} else if ((more = utf8_open(&ud, *cp)) == UTF8_MORE) {
			while (*++cp != '\0' && more == UTF8_MORE)
				more = utf8_append(&ud, *cp);
			if (more == UTF8_DONE) {
				cp = format_join_cluster(&ud, cp, &sy);
				width += ud.width;
			}
		} else if (*cp > 0x1f && *cp < 0x7f) {
			width++;
			cp++;
		} else
			cp++;
	}
	return (width);
}

/*
 * Trim on the left, taking #[] into account. Copies the whole set of unescaped
 * #s, but only adds their escaped size to width. This is because the
 * format_draw function will actually do the escaping.
 */
char *
format_trim_left(const char *expanded, u_int limit)
{
	char			*copy, *out;
	const char		*cp = expanded, *end, *start;
	u_int			 n, width = 0, leading_width;
	struct utf8_data	 ud;
	enum utf8_state		 more;
	struct style		 sy;
	int			 clusters;

	style_set(&sy, &grid_default_cell);
	clusters = (utf8_cluster_mode() != UNICODE_CLUSTER_SEPARATE);
	out = copy = xcalloc(2, strlen(expanded) + 1);
	while (*cp != '\0') {
		if (width >= limit)
			break;
		if (*cp == '#') {
			end = format_leading_hashes(cp, &n, &leading_width);
			if (leading_width > limit - width)
				leading_width = limit - width;
			if (leading_width != 0) {
				if (n == 1)
					*out++ = '#';
				else {
					memset(out, '#', 2 * leading_width);
					out += 2 * leading_width;
				}
				width += leading_width;
			}
			cp = end;
			if (*cp == '#') {
				end = format_skip(cp + 2, "]");
				if (end == NULL)
					break;
				if (clusters)
					format_apply_style(&sy, cp + 2, end);
				memcpy(out, cp, end + 1 - cp);
				out += (end + 1 - cp);
				cp = end + 1;
			}
		} else if ((more = utf8_open(&ud, *cp)) == UTF8_MORE) {
			while (*++cp != '\0' && more == UTF8_MORE)
				more = utf8_append(&ud, *cp);
			if (more == UTF8_DONE) {
				start = cp - ud.size;
				cp = format_join_cluster(&ud, cp, &sy);
				out = format_copy_cluster(out, start, cp,
				    width + ud.width <= limit);
				width += ud.width;
			} else {
				cp -= ud.have;
				cp++;
			}
		} else if (*cp > 0x1f && *cp < 0x7f) {
			if (width + 1 <= limit)
				*out++ = *cp;
			width++;
			cp++;
		} else
			cp++;
	}
	*out = '\0';
	return (copy);
}

/* Trim on the right, taking #[] into account. */
char *
format_trim_right(const char *expanded, u_int limit)
{
	char			*copy, *out;
	const char		*cp = expanded, *end, *start;
	u_int			 width = 0, total_width, skip, n;
	u_int			 leading_width, copy_width;
	struct utf8_data	 ud;
	enum utf8_state		 more;
	struct style		 sy;
	int			 clusters;

	style_set(&sy, &grid_default_cell);
	clusters = (utf8_cluster_mode() != UNICODE_CLUSTER_SEPARATE);
	total_width = format_width(expanded);
	if (total_width <= limit)
		return (xstrdup(expanded));
	skip = total_width - limit;

	out = copy = xcalloc(2, strlen(expanded) + 1);
	while (*cp != '\0') {
		if (*cp == '#') {
			end = format_leading_hashes(cp, &n, &leading_width);
			copy_width = leading_width;
			if (width <= skip) {
				if (skip - width >= copy_width)
					copy_width = 0;
				else
					copy_width -= (skip - width);
			}
			if (copy_width != 0) {
				if (n == 1)
					*out++ = '#';
				else {
					memset(out, '#', 2 * copy_width);
					out += 2 * copy_width;
				}
			}
			width += leading_width;
			cp = end;
			if (*cp == '#') {
				end = format_skip(cp + 2, "]");
				if (end == NULL)
					break;
				if (clusters)
					format_apply_style(&sy, cp + 2, end);
				memcpy(out, cp, end + 1 - cp);
				out += (end + 1 - cp);
				cp = end + 1;
			}
		} else if ((more = utf8_open(&ud, *cp)) == UTF8_MORE) {
			while (*++cp != '\0' && more == UTF8_MORE)
				more = utf8_append(&ud, *cp);
			if (more == UTF8_DONE) {
				start = cp - ud.size;
				cp = format_join_cluster(&ud, cp, &sy);
				out = format_copy_cluster(out, start, cp,
				    width >= skip);
				width += ud.width;
			} else {
				cp -= ud.have;
				cp++;
			}
		} else if (*cp > 0x1f && *cp < 0x7f) {
			if (width >= skip)
				*out++ = *cp;
			width++;
			cp++;
		} else
			cp++;
	}
	*out = '\0';
	return (copy);
}
