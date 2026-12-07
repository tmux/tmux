/* $OpenBSD: cmd-resize-pane.c,v 1.75 2026/12/02 14:34:09 nicm Exp $ */

/*
 * Copyright (c) 2009 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include <stdlib.h>
#include <string.h>

#include "tmux.h"

/*
 * Increase or decrease pane size.
 */

static enum cmd_retval	cmd_resize_pane_exec(struct cmd *, struct cmdq_item *);

static enum cmd_retval	cmd_resize_pane_mouse_update(struct cmd *,
			    struct cmdq_item *);
static void		cmd_resize_pane_mouse_start_floating(struct client *,
				    struct window_pane *);
static void		cmd_resize_pane_mouse_resize_move_floating(
			    struct client *, struct mouse_event *);
static void		cmd_resize_pane_mouse_resize_tiled(struct client *,
			    struct mouse_event *);

const struct cmd_entry cmd_resize_pane_entry = {
	.name = "resize-pane",
	.description = "Resize or zoom a pane.",
	.alias = "resizep",

	.args = { "D::L::MR::Tt:U::x:y:Z", 0, 1, NULL },
	.usage = "[-MTZ] [-D lines] [-L columns] [-R columns] [-U lines] "
		 "[-x width] [-y height] " CMD_TARGET_PANE_USAGE,

	.target = { 't', CMD_FIND_PANE, 0 },

	.flags = CMD_AFTERHOOK,
	.exec = cmd_resize_pane_exec
};

static enum cmd_retval
cmd_resize_pane_exec(struct cmd *self, struct cmdq_item *item)
{
	struct args		*args = cmd_get_args(self);
	struct cmd_find_state	*target = cmdq_get_target(item);
	struct window_pane	*wp = target->wp;
	struct winlink		*wl = target->wl;
	struct window		*w = wl->window;
	struct layout_cell	*lc = wp->layout_cell;
	enum layout_type	 type;
	const char		*errstr, *argval;
	const char		 flags[4] = { 'U', 'D', 'L', 'R' };
	char			*cause = NULL, flag;
	int			 adjust, x, y, status = PANE_STATUS_OFF, opposite = 0;
	long unsigned		 i;
	struct grid		*gd = wp->base.grid;

	if (args_has(args, 'T')) {
		if (!TAILQ_EMPTY(&wp->modes))
			return (CMD_RETURN_NORMAL);
		adjust = screen_size_y(&wp->base) - 1 - wp->base.cy;
		if (adjust > (int)gd->hsize)
			adjust = gd->hsize;
		grid_remove_history(gd, adjust);
		wp->base.cy += adjust;
		wp->flags |= PANE_REDRAW;
		return (CMD_RETURN_NORMAL);
	}

	if (args_has(args, 'M'))
		return (cmd_resize_pane_mouse_update(self, item));

	if (args_has(args, 'Z')) {
		if (w->flags & WINDOW_ZOOMED)
			window_unzoom(w, 1);
		else
			window_zoom(wp);
		server_redraw_window(w);
		return (CMD_RETURN_NORMAL);
	}
	if (!window_pane_is_floating(wp))
		server_unzoom_window(w);
	lc = wp->layout_cell; /* may have been replaced by unzoom */

	if (args_has(args, 'x')) {
		x = args_percentage(args, 'x', 0, PANE_MAXIMUM, w->sx, &cause);
		if (cause != NULL) {
			cmdq_error(item, "width %s", cause);
			free(cause);
			return (CMD_RETURN_ERROR);
		}
		if (window_pane_is_floating(wp)) {
			if (layout_resize_floating_pane_to(wp, LAYOUT_LEFTRIGHT,
			    x, &cause) != 0) {
				cmdq_error(item, "size %s", cause);
				free(cause);
				return (CMD_RETURN_ERROR);
			}
		} else
			layout_resize_pane_to(wp, LAYOUT_LEFTRIGHT, x);
	}
	if (args_has(args, 'y')) {
		y = args_percentage(args, 'y', 0, PANE_MAXIMUM, w->sy, &cause);
		if (cause != NULL) {
			cmdq_error(item, "height %s", cause);
			free(cause);
			return (CMD_RETURN_ERROR);
		}
		if (!window_pane_is_floating(wp) &&
		    !window_border_type_is_separate(w))
			status = window_get_pane_status(w);
		switch (status) {
		case PANE_STATUS_TOP:
			if (y != INT_MAX && wp->yoff == 1)
				y++;
			break;
		case PANE_STATUS_BOTTOM:
			if (y != INT_MAX && wp->yoff + wp->sy == w->sy - 1)
				y++;
			break;
		}
		if (window_pane_is_floating(wp)) {
			if (layout_resize_floating_pane_to(wp, LAYOUT_TOPBOTTOM,
			    y, &cause) != 0) {
				cmdq_error(item, "size %s", cause);
				free(cause);
				return (CMD_RETURN_ERROR);
			}
		} else
			layout_resize_pane_to(wp, LAYOUT_TOPBOTTOM, y);
	}

	for (i = 0; i < nitems(flags); i++) {
		flag = flags[i];
		if (!args_has(args, flag))
			continue;

		argval = args_get(args, flag);
		if (argval == NULL) {
			if (args_count(args) == 0)
				argval = "1";
			else
				argval = args_string(args, 0);
		}

		adjust = strtonum(argval, INT_MIN, INT_MAX, &errstr);
		if (errstr != NULL) {
			cmdq_error(item, "adjustment %s", errstr);
			return (CMD_RETURN_ERROR);
		}

		type = LAYOUT_TOPBOTTOM;
		if (flag == 'L' || flag == 'R')
			type = LAYOUT_LEFTRIGHT;

		if (window_pane_is_floating(wp)) {
			opposite = (flag == 'L' || flag == 'U');

			if (layout_resize_floating_pane(wp, type, adjust,
			    opposite, &cause) != 0) {
				cmdq_error(item, "adjustment %s", cause);
				free(cause);
				return (CMD_RETURN_ERROR);
			}
		} else {
			if (flag == 'L' || flag == 'U')
				adjust = -adjust;
			layout_resize_pane(wp, type, adjust, 1);
		}
	}

	if (lc->parent != NULL)
		layout_fix_offsets(w);
	layout_fix_panes(w, NULL);
	events_fire_window("window-layout-changed", w);
	server_redraw_window(w);

	return (CMD_RETURN_NORMAL);
}

static enum cmd_retval
cmd_resize_pane_mouse_update(__unused struct cmd *self, struct cmdq_item *item)
{
	struct cmd_find_state	*target = cmdq_get_target(item);
	struct key_event	*event = cmdq_get_event(item);
	struct window_pane	*wp = target->wp;
	struct winlink		*wl = target->wl;
	struct window		*w = wl->window;
	struct client		*c = cmdq_get_client(item);
	struct session		*s = target->s;

	if (!event->m.valid)
		return (CMD_RETURN_NORMAL);
	wp = cmd_mouse_pane(&event->m, &s, NULL);
	if (wp == NULL || c == NULL || c->session != s)
		return (CMD_RETURN_NORMAL);

	if (!window_pane_is_floating(wp)) {
		c->tty.mouse_drag_update = cmd_resize_pane_mouse_resize_tiled;
		cmd_resize_pane_mouse_resize_tiled(c, &event->m);
		return (CMD_RETURN_NORMAL);
	}

	window_redraw_active_switch(w, wp);
	window_set_active_pane(w, wp, 1);

	cmd_resize_pane_mouse_start_floating(c, wp);
	c->tty.mouse_drag_update = cmd_resize_pane_mouse_resize_move_floating;
	cmd_resize_pane_mouse_resize_move_floating(c, &event->m);
	return (CMD_RETURN_NORMAL);
}

/* Choose the floating pane action once, using the initial mouse position. */
static void
cmd_resize_pane_mouse_start_floating(struct client *c, struct window_pane *wp)
{
	struct mouse_resize_state *mrs = &c->tty.mouse_resize;
	struct window		  *w = wp->window;
	int			   x, y, left, right, top, bottom;

	x = c->tty.mouse_drag_x;
	y = c->tty.mouse_drag_y;
	left = wp->xoff - 1;
	right = wp->xoff + wp->sx;
	top = wp->yoff - 1;
	bottom = wp->yoff + wp->sy;
	if (window_pane_scrollbar_reserve(wp)) {
		if (w->sb_pos == PANE_SCROLLBARS_LEFT) {
			left -= wp->scrollbar_style.width +
			    wp->scrollbar_style.pad;
		} else {
			right += wp->scrollbar_style.width +
			    wp->scrollbar_style.pad;
		}
	}

	/* Include the horizontal cell immediately inside each corner. */
	mrs->action = MOUSE_RESIZE_NONE;
	if (y == top || y == bottom) {
		if (x == left || x == left + 1) {
			if (y == top)
				mrs->action = MOUSE_RESIZE_TOPLEFT;
			else
				mrs->action = MOUSE_RESIZE_BOTTOMLEFT;
		} else if (x == right || x == right - 1) {
			if (y == top)
				mrs->action = MOUSE_RESIZE_TOPRIGHT;
			else
				mrs->action = MOUSE_RESIZE_BOTTOMRIGHT;
		} else if (y == top)
			mrs->action = MOUSE_RESIZE_MOVE;
		else
			mrs->action = MOUSE_RESIZE_BOTTOM;
	} else if (x == left)
		mrs->action = MOUSE_RESIZE_LEFT;
	else if (x == right)
		mrs->action = MOUSE_RESIZE_RIGHT;
	if (mrs->action != MOUSE_RESIZE_NONE)
		memcpy(&mrs->g, &wp->layout_cell->g, sizeof mrs->g);
}

/* Move or resize a floating pane relative to the start of its mouse drag. */
static void
cmd_resize_pane_mouse_resize_move_floating(struct client *c,
    struct mouse_event *m)
{
	struct mouse_resize_state *mrs = &c->tty.mouse_resize;
	struct winlink		  *wl;
	struct window		  *w;
	struct window_pane	  *wp;
	struct layout_cell	  *lc;
	int			   x, y, dx, dy, sx, sy, new_sx, new_sy;
	int			   new_xoff, new_yoff, old_xoff, old_yoff;

	wp = cmd_mouse_pane(m, NULL, &wl);
	if (wp == NULL || !window_pane_is_floating(wp)) {
		c->tty.mouse_drag_update = NULL;
		return;
	}
	if (mrs->action == MOUSE_RESIZE_NONE)
		return;
	w = wl->window;
	lc = wp->layout_cell;

	x = m->x + m->ox;
	y = m->y + m->oy;
	if (m->statusat == 0 && y >= (int)m->statuslines)
		y -= m->statuslines;
	else if (m->statusat > 0 && y >= m->statusat)
		y = m->statusat - 1;
	if (m->sideat == 0 && x >= (int)m->sidewidth)
		x -= m->sidewidth;
	else if (m->sideat > 0 && x >= m->sideat)
		x = m->sideat - 1;
	dx = x - (int)c->tty.mouse_drag_x;
	dy = y - (int)c->tty.mouse_drag_y;

	/* Keep the opposite edge fixed when the minimum size is reached. */
	new_sx = mrs->g.sx;
	new_sy = mrs->g.sy;
	new_xoff = mrs->g.xoff;
	new_yoff = mrs->g.yoff;
	switch (mrs->action) {
	case MOUSE_RESIZE_MOVE:
		new_xoff += dx;
		break;
	case MOUSE_RESIZE_LEFT:
	case MOUSE_RESIZE_TOPLEFT:
	case MOUSE_RESIZE_BOTTOMLEFT:
		if (dx > new_sx - PANE_MINIMUM)
			dx = new_sx - PANE_MINIMUM;
		new_sx -= dx;
		new_xoff += dx;
		break;
	case MOUSE_RESIZE_RIGHT:
	case MOUSE_RESIZE_TOPRIGHT:
	case MOUSE_RESIZE_BOTTOMRIGHT:
		new_sx += dx;
		if (new_sx < PANE_MINIMUM)
			new_sx = PANE_MINIMUM;
		break;
	default:
		break;
	}
	switch (mrs->action) {
	case MOUSE_RESIZE_MOVE:
		new_yoff += dy;
		break;
	case MOUSE_RESIZE_TOPLEFT:
	case MOUSE_RESIZE_TOPRIGHT:
		if (dy > new_sy - PANE_MINIMUM)
			dy = new_sy - PANE_MINIMUM;
		new_sy -= dy;
		new_yoff += dy;
		break;
	case MOUSE_RESIZE_BOTTOM:
	case MOUSE_RESIZE_BOTTOMLEFT:
	case MOUSE_RESIZE_BOTTOMRIGHT:
		new_sy += dy;
		if (new_sy < PANE_MINIMUM)
			new_sy = PANE_MINIMUM;
		break;
	default:
		break;
	}
	if (new_sx == (int)lc->g.sx &&
	    new_sy == (int)lc->g.sy &&
	    new_xoff == lc->g.xoff &&
	    new_yoff == lc->g.yoff) {
		return;
	}

	/* Redraw the old and new pane positions after applying the geometry. */
	sx = wp->sx;
	sy = wp->sy;
	old_xoff = wp->xoff;
	old_yoff = wp->yoff;
	layout_set_size(lc, new_sx, new_sy, new_xoff, new_yoff);
	layout_fix_panes(w, NULL);
	window_redraw_floating_pane(wp, old_xoff, old_yoff, sx, sy);
	server_redraw_window_borders(w);
}

static void
cmd_resize_pane_mouse_resize_tiled(struct client *c, struct mouse_event *m)
{
	struct winlink		*wl;
	struct window		*w;
	u_int			 y, ly, x, lx;
	static const int	 offsets[][2] = {
	    { 0, 0 }, { 0, 1 }, { 1, 0 }, { 0, -1 }, { -1, 0 },
	};
	struct layout_cell	*cells[nitems(offsets)], *lc;
	u_int			 ncells = 0, i, j, resizes = 0;
	enum layout_type	 type;

	wl = cmd_mouse_window(m, NULL);
	if (wl == NULL) {
		c->tty.mouse_drag_update = NULL;
		return;
	}
	w = wl->window;

	y = m->y + m->oy; x = m->x + m->ox;
	if (m->statusat == 0 && y >= m->statuslines)
		y -= m->statuslines;
	else if (m->statusat > 0 && y >= (u_int)m->statusat)
		y = m->statusat - 1;
	if (m->sideat == 0 && x >= m->sidewidth)
		x -= m->sidewidth;
	else if (m->sideat > 0 && x >= (u_int)m->sideat)
		x = m->sideat - 1;
	ly = m->ly + m->oy; lx = m->lx + m->ox;
	if (m->statusat == 0 && ly >= m->statuslines)
		ly -= m->statuslines;
	else if (m->statusat > 0 && ly >= (u_int)m->statusat)
		ly = m->statusat - 1;
	if (m->sideat == 0 && lx >= m->sidewidth)
		lx -= m->sidewidth;
	else if (m->sideat > 0 && lx >= (u_int)m->sideat)
		lx = m->sideat - 1;

	for (i = 0; i < nitems(cells); i++) {
		lc = layout_search_by_border(w->layout_root, lx + offsets[i][0],
		    ly + offsets[i][1]);
		if (lc == NULL)
			continue;

		for (j = 0; j < ncells; j++) {
			if (cells[j] == lc) {
				lc = NULL;
				break;
			}
		}
		if (lc == NULL)
			continue;

		cells[ncells] = lc;
		ncells++;
	}
	if (ncells == 0)
		return;

	for (i = 0; i < ncells; i++) {
		type = cells[i]->parent->type;
		if (y != ly && type == LAYOUT_TOPBOTTOM) {
			layout_resize_layout(w, cells[i], type, y - ly, 0);
			resizes++;
		} else if (x != lx && type == LAYOUT_LEFTRIGHT) {
			layout_resize_layout(w, cells[i], type, x - lx, 0);
			resizes++;
		}
	}
	if (resizes != 0)
		server_redraw_window(w);
}
