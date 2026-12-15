/* $OpenBSD: cmd-resize-pane.c,v 1.77 2026/12/15 11:13:33 nicm Exp $ */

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
static void		cmd_resize_pane_mouse_resize_move_floating(
			    struct client *, struct mouse_event *);
static void		cmd_resize_pane_mouse_resize_tiled(struct client *,
			    struct mouse_event *);

const struct cmd_entry cmd_resize_pane_entry = {
	.name = "resize-pane",
	.description = "Resize or zoom a pane.",
	.alias = "resizep",

	.args = { "aCdD::hHL::MR::Tt:U::x:y:Z", 0, 1, NULL },
	.usage = "[-aCdhHMTZ] [-D lines] [-L columns] [-R columns] [-U lines] "
		 "[-x width] [-y height] " CMD_TARGET_PANE_USAGE,

	.target = { 't', CMD_FIND_PANE, 0 },

	.flags = CMD_AFTERHOOK,
	.exec = cmd_resize_pane_exec
};

/*
 * Cycle tiled "desktop" visibility: hide floating and zoomed panes,
 * then restore ordinary floating panes, then zoomed panes. Skip empty
 * steps and leave independently hidden panes hidden.
 *
 * There is no cycle counter: PANE_DESKTOP_UNHIDE marks panes to restore.
 * Restore marked ordinary floating panes first, then marked zoomed panes
 * on the next call. Unhiding clears the marker. With no marked panes,
 * hide and mark the visible floating and zoomed panes, leaving the modal
 * pane visible.
 */
static void
cmd_resize_pane_show_desktop(struct window *w)
{
	struct window_pane	*wp;
	int			 changed = 0, zoomed;

	for (zoomed = 0; zoomed <= 1 && !changed; zoomed++) {
		TAILQ_FOREACH(wp, &w->panes, entry) {
			if (~wp->flags & PANE_DESKTOP_UNHIDE)
				continue;
			if (zoomed != ((wp->flags & PANE_ZOOMED) != 0))
				continue;
			window_restore_pane(wp);
			changed = 1;
		}
	}
	if (!changed) {
		TAILQ_FOREACH(wp, &w->panes, entry) {
			if (wp == w->modal ||
			    (wp->flags & PANE_HIDDEN) ||
			    !window_pane_is_floating(wp)) {
				continue;
			}
			window_mark_pane_hidden(wp);
			wp->flags |= PANE_DESKTOP_UNHIDE;
			changed = 1;
		}
	}

	/* Update focus and notify listeners once for the whole step. */
	if (changed) {
		window_reconcile_panes(w, NULL);
		events_fire_window("window-layout-changed", w);
		server_redraw_window(w);
	}
}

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

	if (args_has(args, 'C')) {
		cmd_resize_pane_show_desktop(w);
		return (CMD_RETURN_NORMAL);
	}
	if (args_has(args, 'h')) {
		window_hide_pane(wp, 1);
		return (CMD_RETURN_NORMAL);
	}
	if (args_has(args, 'H')) {
		if (args_has(args, 't')) {
			if (args_has(args, 'd'))
				window_show_pane(wp);
			else {
				window_redraw_active_switch(w, wp, 1);
				window_set_active_pane(w, wp, 1);
			}
		} else
			window_show_last_hidden_pane(w, !args_has(args, 'd'));
		if (args_has(args, 'd'))
			window_fix_pane_focus(w);
		return (CMD_RETURN_NORMAL);
	}
	if (args_has(args, 'Z')) {
		if (args_has(args, 'a'))
			window_unzoom(w, 1);
		else if (wp->flags & PANE_ZOOMED)
			window_unzoom_pane(wp, 1);
		else
			window_zoom(wp);
		server_redraw_window(w);
		return (CMD_RETURN_NORMAL);
	}
	if (wp->flags & PANE_ZOOMED) {
		cmdq_error(item, "pane is zoomed");
		return (CMD_RETURN_ERROR);
	}
	if (!window_pane_is_floating(wp) && (wp->flags & PANE_HIDDEN)) {
		window_show_pane(wp);
		window_fix_pane_focus(w);
	}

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

	if (wp->flags & PANE_ZOOMED)
		return (CMD_RETURN_NORMAL);
	if (!window_pane_is_floating(wp)) {
		c->tty.mouse_drag_update = cmd_resize_pane_mouse_resize_tiled;
		cmd_resize_pane_mouse_resize_tiled(c, &event->m);
		return (CMD_RETURN_NORMAL);
	}

	window_redraw_active_switch(w, wp, 1);
	window_set_active_pane(w, wp, 1);

	c->tty.mouse_drag_update = cmd_resize_pane_mouse_resize_move_floating;
	cmd_resize_pane_mouse_resize_move_floating(c, &event->m);
	return (CMD_RETURN_NORMAL);
}

/*
 * Drag the top border to move a floating pane or any other border to resize
 * it. Drag a corner to resize in both directions. On the bottom border, the
 * first two and last two cells act as corners.
 */
static void
cmd_resize_pane_mouse_resize_move_floating(struct client *c,
    struct mouse_event *m)
{
	struct winlink		*wl;
	struct window		*w;
	struct window_pane	*wp;
	struct layout_cell	*lc;
	int			 y, ly, x, lx, sx, sy, new_sx, new_sy;
	u_int			 ox, oy, width, height;
	int			 left, right, top, bottom, resizes = 0;
	int			 new_xoff, new_yoff, old_xoff, old_yoff;

	wp = cmd_mouse_pane(m, NULL, &wl);
	if (wp == NULL) {
		c->tty.mouse_drag_update = NULL;
		return;
	}
	w = wl->window;
	lc = wp->layout_cell;
	sx = wp->sx;
	sy = wp->sy;
	old_xoff = wp->xoff;
	old_yoff = wp->yoff;
	left = old_xoff - 1;
	right = old_xoff + sx;
	top = old_yoff - 1;
	bottom = old_yoff + sy;
	if (window_pane_scrollbar_reserve(wp) &&
	    w->sb_pos == PANE_SCROLLBARS_LEFT) {
		left -= wp->scrollbar_style.width + wp->scrollbar_style.pad;
	} else if (window_pane_scrollbar_reserve(wp) &&
	    w->sb_pos == PANE_SCROLLBARS_RIGHT) {
		right += wp->scrollbar_style.width + wp->scrollbar_style.pad;
	}

	/* Keep the drag inside the part of the window the client can see. */
	tty_window_offset(&c->tty, &ox, &oy, &width, &height);
	if (width == 0 || height == 0)
		return;
	x = m->x;
	y = m->y;
	if (m->sideat == 0)
		x -= (int)m->sidewidth;
	if (m->statusat == 0)
		y -= (int)m->statuslines;
	if (x < 0)
		x = 0;
	else if (x >= (int)width)
		x = width - 1;
	if (y < 0)
		y = 0;
	else if (y >= (int)height)
		y = height - 1;
	x += ox;
	y += oy;

	/* Keep the grabbed cell on its border as the pane changes. */
	lx = c->tty.mouse_drag_x;
	ly = c->tty.mouse_drag_y;

	if (lx == left && ly == top) {
		/* Top left corner. */
		new_sx = lc->g.sx + (lx - x);
		if (new_sx < PANE_MINIMUM)
			new_sx = PANE_MINIMUM;
		new_sy = lc->g.sy + (ly - y);
		if (new_sy < PANE_MINIMUM)
			new_sy = PANE_MINIMUM;
		new_xoff = lc->g.xoff + (x - lx);
		new_yoff = lc->g.yoff + (y - ly);
		layout_set_size(lc, new_sx, new_sy, new_xoff, new_yoff);
		resizes++;
	} else if (lx == right && ly == top) {
		/* Top right corner. */
		new_sx = lc->g.sx + (x - lx);
		if (new_sx < PANE_MINIMUM)
			new_sx = PANE_MINIMUM;
		new_sy = lc->g.sy + (ly - y);
		if (new_sy < PANE_MINIMUM)
			new_sy = PANE_MINIMUM;
		new_yoff = lc->g.yoff + (y - ly);
		layout_set_size(lc, new_sx, new_sy, lc->g.xoff, new_yoff);
		resizes++;
	} else if ((lx == left || lx == left + 1) && ly == bottom) {
		/* Bottom left corner. */
		new_sx = lc->g.sx + (lx - x);
		if (new_sx < PANE_MINIMUM)
			new_sx = PANE_MINIMUM;
		new_sy = lc->g.sy + (y - ly);
		if (new_sy < PANE_MINIMUM)
			return;
		new_xoff = lc->g.xoff + (x - lx);
		layout_set_size(lc, new_sx, new_sy, new_xoff, lc->g.yoff);
		resizes++;
	} else if ((lx == right || lx == right - 1) && ly == bottom) {
		/* Bottom right corner. */
		new_sx = lc->g.sx + (x - lx);
		if (new_sx < PANE_MINIMUM)
			new_sx = PANE_MINIMUM;
		new_sy = lc->g.sy + (y - ly);
		if (new_sy < PANE_MINIMUM)
			new_sy = PANE_MINIMUM;
		layout_set_size(lc, new_sx, new_sy, lc->g.xoff, lc->g.yoff);
		resizes++;
	} else if (lx == right) {
		/* Right border. */
		new_sx = lc->g.sx + (x - lx);
		if (new_sx < PANE_MINIMUM)
			return;
		layout_set_size(lc, new_sx, lc->g.sy, lc->g.xoff, lc->g.yoff);
		resizes++;
	} else if (lx == left) {
		/* Left border. */
		new_sx = lc->g.sx + (lx - x);
		if (new_sx < PANE_MINIMUM)
			return;
		new_xoff = lc->g.xoff + (x - lx);
		layout_set_size(lc, new_sx, lc->g.sy, new_xoff, lc->g.yoff);
		resizes++;
	} else if (ly == bottom) {
		/* Bottom border. */
		new_sy = lc->g.sy + (y - ly);
		if (new_sy < PANE_MINIMUM)
			return;
		layout_set_size(lc, lc->g.sx, new_sy, lc->g.xoff, lc->g.yoff);
		resizes++;
	} else if (ly == top) {
		/* Top border (move instead of resize). */
		new_xoff = lc->g.xoff + (x - lx);
		new_yoff = lc->g.yoff + (y - ly);
		layout_set_size(lc, lc->g.sx, lc->g.sy, new_xoff, new_yoff);
		resizes++;
	}
	if (resizes != 0) {
		layout_fix_panes(w, NULL);

		/* Advance the grab point only along the edges being resized. */
		c->tty.mouse_drag_x += wp->xoff - old_xoff;
		c->tty.mouse_drag_y += wp->yoff - old_yoff;
		if (lx == right || (ly == bottom && lx == right - 1))
			c->tty.mouse_drag_x += wp->sx - sx;
		if (ly == bottom)
			c->tty.mouse_drag_y += wp->sy - sy;

		window_redraw_floating_pane(wp, old_xoff, old_yoff, sx, sy);
		server_redraw_window_borders(w);
	}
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
