/* $OpenBSD: layout.c,v 1.120 2026/12/29 09:24:45 nicm Exp $ */

/*
 * Copyright (c) 2009 Nicholas Marriott <nicholas.marriott@gmail.com>
 * Copyright (c) 2016 Stephen Kent <smkent@smkent.net>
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

/*
 * The window layout is a tree of cells each of which can be one of: a
 * left-right container for a list of cells, a top-bottom container for a list
 * of cells, or a container for a window pane. 'Node' will be used to refer to
 * a cell which contains a list of cells, and 'leaf' to refer to a cell that
 * contains a window pane. A leaf is considered to be 'tiled' if it is to be
 * drawn as a part of the tiled layout. A 'neighbour' is a sibling that is also
 * tiled or a node that contains a tiled leaf in a subtree. A cell's 'split'
 * size refers to the side that is shortened when splitting it, determined by
 * the parent's type.
 *
 * Each window has a pointer to the root of its layout tree (containing its
 * panes), every pane has a pointer back to the cell containing it, and each
 * cell a pointer to its parent cell. Every cell has a position in the root
 * layout tree. This position is retained through cell state changes such as
 * floating or hiding.
 */

static u_int	layout_resize_check(struct window *, struct layout_cell *,
		    enum layout_type);
static int	layout_resize_pane_grow(struct window *, struct layout_cell *,
		    enum layout_type, int, int);
static int	layout_resize_pane_shrink(struct window *, struct layout_cell *,
		    enum layout_type, int);
static u_int	layout_new_pane_size(struct window *, u_int,
		    struct layout_cell *, enum layout_type, u_int, u_int,
		    u_int);
static int	layout_set_size_check(struct window *, struct layout_cell *,
		    enum layout_type, int);
static void	layout_resize_child_cells(struct window *,
		    struct layout_cell *);

/* Initializes cell geometry to sentinel values. */
static void
layout_geometry_init(struct layout_geometry *lg)
{
	lg->sx = UINT_MAX;
	lg->sy = UINT_MAX;
	lg->xoff = INT_MAX;
	lg->yoff = INT_MAX;
}

/* Create a new layout cell. */
struct layout_cell *
layout_create_cell(struct layout_cell *lcparent)
{
	struct layout_cell	*lc;

	lc = xcalloc(1, sizeof *lc);
	lc->type = LAYOUT_WINDOWPANE;
	lc->parent = lcparent;
	TAILQ_INIT(&lc->cells);

	layout_geometry_init(&lc->g);
	layout_geometry_init(&lc->fg);
	layout_geometry_init(&lc->saved.g);

	return (lc);
}

/* Keep a zoomed tiled pane's saved geometry so it can be unzoomed. */
static void
layout_forget_tiled_size(struct layout_cell *lc)
{
	if (lc->flags & LAYOUT_CELL_ZOOMEDTILED)
		lc->saved.generation = UINT_MAX;
	else
		lc->saved.g.sx = UINT_MAX;
}

/* Free a layout cell. */
void
layout_free_cell(struct layout_cell *lc, int only_nodes)
{
	struct layout_cell	*lcchild, *lcnext;

	if (lc == NULL || (only_nodes && lc->type == LAYOUT_WINDOWPANE))
		return;

	switch (lc->type) {
	case LAYOUT_LEFTRIGHT:
	case LAYOUT_TOPBOTTOM:
		lcchild = TAILQ_FIRST(&lc->cells);
		while (lcchild != NULL) {
			lcnext = TAILQ_NEXT(lcchild, entry);
			if (!only_nodes || lcchild->type != LAYOUT_WINDOWPANE) {
				TAILQ_REMOVE(&lc->cells, lcchild, entry);
				layout_free_cell(lcchild, only_nodes);
			} else
				layout_forget_tiled_size(lcchild);
			lcchild = lcnext;
		}
		break;
	case LAYOUT_WINDOWPANE:
		if (lc->wp != NULL && lc->wp->layout_cell == lc)
			lc->wp->layout_cell = NULL;
		break;
	}

	free(lc);
}

/* Log a cell. */
void
layout_print_cell(struct layout_cell *lc, const char *hdr, u_int n)
{
	struct layout_cell	*lcchild;
	const char		*type;

	if (lc == NULL)
		return;

	switch (lc->type) {
	case LAYOUT_LEFTRIGHT:
		type = "LEFTRIGHT";
		break;
	case LAYOUT_TOPBOTTOM:
		type = "TOPBOTTOM";
		break;
	case LAYOUT_WINDOWPANE:
		type = "WINDOWPANE";
		break;
	default:
		type = "UNKNOWN";
		break;
	}
	log_debug("%s:%*s%p type %s [parent %p] wp=%p [%d,%d %ux%u]", hdr, n,
	    " ", lc, type, lc->parent, lc->wp, lc->g.xoff, lc->g.yoff, lc->g.sx,
	    lc->g.sy);
	switch (lc->type) {
	case LAYOUT_LEFTRIGHT:
	case LAYOUT_TOPBOTTOM:
		TAILQ_FOREACH(lcchild, &lc->cells, entry)
			layout_print_cell(lcchild, hdr, n + 1);
		break;
	case LAYOUT_WINDOWPANE:
		break;
	}
}

/* Search for a cell by the border position. */
struct layout_cell *
layout_search_by_border(struct layout_cell *lc, u_int x, u_int y)
{
	struct layout_cell	*lcchild, *last = NULL;

	TAILQ_FOREACH(lcchild, &lc->cells, entry) {
		if (lcchild->flags & LAYOUT_CELL_FLOATING)
			continue;
		if ((int)x >= lcchild->g.xoff &&
		    (int)x < lcchild->g.xoff + (int)lcchild->g.sx &&
		    (int)y >= lcchild->g.yoff &&
		    (int)y < lcchild->g.yoff + (int)lcchild->g.sy) {
			/* Inside the cell - recurse. */
			return (layout_search_by_border(lcchild, x, y));
		}

		if (last == NULL) {
			last = lcchild;
			continue;
		}

		switch (lc->type) {
		case LAYOUT_LEFTRIGHT:
			if ((int)x < lcchild->g.xoff &&
			    (int)x >= last->g.xoff + (int)last->g.sx)
				return (last);
			break;
		case LAYOUT_TOPBOTTOM:
			if ((int)y < lcchild->g.yoff &&
			    (int)y >= last->g.yoff + (int)last->g.sy)
				return (last);
			break;
		case LAYOUT_WINDOWPANE:
			break;
		}

		last = lcchild;
	}

	return (NULL);
}

/* Set cell size. */
void
layout_set_size(struct layout_cell *lc, u_int sx, u_int sy, int xoff, int yoff)
{
	struct layout_cell	*parent = lc->parent;
	int			 sx_changed, sy_changed;

	sx_changed = lc->g.sx != sx;
	sy_changed = lc->g.sy != sy;
	if ((lc->type == LAYOUT_LEFTRIGHT && sx_changed) ||
	    (lc->type == LAYOUT_TOPBOTTOM && sy_changed))
		lc->generation++;
	if (parent != NULL &&
	    ((parent->type == LAYOUT_LEFTRIGHT && sx_changed) ||
	    (parent->type == LAYOUT_TOPBOTTOM && sy_changed)) &&
	    (layout_cell_is_tiled(lc) || layout_cell_has_tiled_child(lc)))
		parent->generation++;
	lc->g.sx = sx;
	lc->g.sy = sy;

	lc->g.xoff = xoff;
	lc->g.yoff = yoff;
}

/* Make a cell a leaf cell. */
void
layout_make_leaf(struct layout_cell *lc, struct window_pane *wp)
{
	lc->type = LAYOUT_WINDOWPANE;

	TAILQ_INIT(&lc->cells);

	wp->layout_cell = lc;
	lc->wp = wp;
}

/* Make a cell a node cell. */
void
layout_make_node(struct layout_cell *lc, enum layout_type type)
{
	if (type == LAYOUT_WINDOWPANE)
		fatalx("bad layout type");
	lc->type = type;

	TAILQ_INIT(&lc->cells);

	if (lc->wp != NULL)
		lc->wp->layout_cell = NULL;
	lc->wp = NULL;
}

int
layout_cell_is_tiled(struct layout_cell *lc)
{
	return (lc->type == LAYOUT_WINDOWPANE &&
	    (~lc->flags & LAYOUT_CELL_FLOATING));
}

int
layout_cell_has_tiled_child(struct layout_cell *lc)
{
	struct layout_cell      *lcchild;

	if (lc->type == LAYOUT_WINDOWPANE)
		return (0);

	TAILQ_FOREACH(lcchild, &lc->cells, entry) {
		if (layout_cell_is_tiled(lcchild) ||
		    layout_cell_has_tiled_child(lcchild))
			return (1);
	}
	return (0);
}

static int
layout_cell_is_first_tiled(struct layout_cell *lc)
{
	struct layout_cell      *lcchild, *lcparent = lc->parent;

	if (lcparent == NULL)
		return (layout_cell_is_tiled(lc));

	TAILQ_FOREACH(lcchild, &lcparent->cells, entry) {
		if (layout_cell_is_tiled(lcchild) ||
		    layout_cell_has_tiled_child(lcchild))
			break;
	}

	return (lcchild == lc);
}

static struct layout_cell *
layout_cell_get_first_tiled(struct layout_cell *lc)
{
	struct layout_cell	*lcchild, *lcchild2;

	if (layout_cell_is_tiled(lc))
		return (lc);
	if (lc->type == LAYOUT_WINDOWPANE)
		return (NULL);

	TAILQ_FOREACH(lcchild, &lc->cells, entry) {
		if (layout_cell_is_tiled(lcchild))
			return (lcchild);
		if (lcchild->type != LAYOUT_WINDOWPANE) {
			lcchild2 = layout_cell_get_first_tiled(lcchild);
			if (lcchild2 != NULL)
				return (lcchild2);
		}
	}
	return (NULL);
}

/* Fix cell offsets for a child cell. */
static void
layout_fix_offsets1(struct layout_cell *lc)
{
	struct layout_cell	*lcchild;
	int			 xoff, yoff;

	if (lc->type == LAYOUT_LEFTRIGHT) {
		xoff = lc->g.xoff;
		TAILQ_FOREACH(lcchild, &lc->cells, entry) {
			if (!layout_cell_is_tiled(lcchild) &&
			    !layout_cell_has_tiled_child(lcchild))
				continue;
			lcchild->g.xoff = xoff;
			lcchild->g.yoff = lc->g.yoff;
			if (lcchild->type != LAYOUT_WINDOWPANE)
				layout_fix_offsets1(lcchild);
			xoff += lcchild->g.sx + 1;
		}
	} else {
		yoff = lc->g.yoff;
		TAILQ_FOREACH(lcchild, &lc->cells, entry) {
			if (!layout_cell_is_tiled(lcchild) &&
			    !layout_cell_has_tiled_child(lcchild))
				continue;
			lcchild->g.xoff = lc->g.xoff;
			lcchild->g.yoff = yoff;
			if (lcchild->type != LAYOUT_WINDOWPANE)
				layout_fix_offsets1(lcchild);
			yoff += lcchild->g.sy + 1;
		}
	}
}

/* Update cell offsets based on their sizes. */
static void
layout_fix_offsets_cell(struct layout_cell *lc)
{
	/* Root consists of a single floating cell */
	if (lc->flags & LAYOUT_CELL_FLOATING)
		return;

	lc->g.xoff = 0;
	lc->g.yoff = 0;

	layout_fix_offsets1(lc);
}

/* Update cell offsets for the window layout. */
void
layout_fix_offsets(struct window *w)
{
	layout_fix_offsets_cell(w->layout_root);
}

static int
layout_cell_is_last_tiled(struct layout_cell *lc)
{
	struct layout_cell      *lcchild, *lcparent = lc->parent;

	if (lcparent == NULL)
		return (layout_cell_is_tiled(lc));

	TAILQ_FOREACH_REVERSE(lcchild, &lcparent->cells, layout_cells, entry) {
		if (layout_cell_is_tiled(lcchild) ||
		    layout_cell_has_tiled_child(lcchild))
			break;
	}

	return (lcchild == lc);
}

/* Is this a top cell? */
static int
layout_cell_is_top(struct layout_cell *root, struct layout_cell *lc)
{
	struct layout_cell	*next;

	while (lc != root) {
		next = lc->parent;
		if (next == NULL)
			return (0);
		if (next->type == LAYOUT_TOPBOTTOM &&
		    !layout_cell_is_first_tiled(lc))
			return (0);
		lc = next;
	}
	return (1);
}

/* Is this a bottom cell? */
static int
layout_cell_is_bottom(struct layout_cell *root, struct layout_cell *lc)
{
	struct layout_cell	*next;

	while (lc != root) {
		next = lc->parent;
		if (next == NULL)
			return (0);
		if (next->type == LAYOUT_TOPBOTTOM &&
		    !layout_cell_is_last_tiled(lc))
			return (0);
		lc = next;
	}
	return (1);
}

/* Is this a right cell? */
static int
layout_cell_is_right(struct layout_cell *root, struct layout_cell *lc)
{
	struct layout_cell	*next;

	while (lc != root) {
		next = lc->parent;
		if (next == NULL)
			return (0);
		if (next->type == LAYOUT_LEFTRIGHT &&
		    !layout_cell_is_last_tiled(lc))
			return (0);
		lc = next;
	}
	return (1);
}

/*
 * Cells taken by separate borders: the left or top border, and also the right
 * or bottom border on the window edge.
 */
static u_int
layout_separate_borders(struct window *w, struct layout_cell *root,
    struct layout_cell *lc, enum layout_type type)
{
	if (!window_border_type_is_separate(w) ||
	    (lc->flags & LAYOUT_CELL_FLOATING))
		return (0);
	if (type == LAYOUT_LEFTRIGHT)
		return (1 + layout_cell_is_right(root, lc));
	return (1 + layout_cell_is_bottom(root, lc));
}

/* Return the space reserved by the scrollbar for a layout cell. */
static u_int
layout_cell_scrollbar_size(struct window *w, struct layout_cell *lc)
{
	struct window_pane	*wp = lc->wp;

	if (wp == NULL)
		wp = w->active;
	return (wp->scrollbar_style.width + wp->scrollbar_style.pad);
}

/* Smallest size of a pane cell including scrollbar, status and borders. */
static u_int
layout_pane_minimum_size(struct window *w, struct layout_cell *lc,
    struct layout_cell *root, enum layout_type type)
{
	u_int			 minimum = PANE_MINIMUM;

	if (type == LAYOUT_LEFTRIGHT) {
		if (w->sb == PANE_SCROLLBARS_ALWAYS)
			minimum += layout_cell_scrollbar_size(w, lc);
	} else if (!window_border_type_is_separate(w) &&
	    layout_add_horizontal_border(root, lc, window_get_pane_status(w)))
		minimum++;
	return (minimum + layout_separate_borders(w, root, lc, type));
}

/* Minimum cell size when laying out; joined borders only need PANE_MINIMUM. */
static u_int
layout_cell_minimum(struct window *w, struct layout_cell *lc,
    struct layout_cell *root, enum layout_type type)
{
	if (!window_border_type_is_separate(w))
		return (PANE_MINIMUM);
	return (layout_pane_minimum_size(w, lc, root, type));
}

/* Minimum size of a cell including all its tiled children and separators. */
static u_int
layout_cell_tree_minimum(struct window *w, struct layout_cell *lc,
    struct layout_cell *root, enum layout_type type)
{
	struct layout_cell	*lcchild;
	u_int			 n = 0, size, total = 0;

	if (lc->type == LAYOUT_WINDOWPANE)
		return (layout_cell_minimum(w, lc, root, type));
	TAILQ_FOREACH(lcchild, &lc->cells, entry) {
		if (!layout_cell_is_tiled(lcchild) &&
		    !layout_cell_has_tiled_child(lcchild))
			continue;
		size = layout_cell_tree_minimum(w, lcchild, root, type);
		if (lc->type == type)
			total += size;
		else if (size > total)
			total = size;
		n++;
	}
	if (lc->type == type && n > 1)
		total += n - 1;
	return (total);
}

/* Get the size of a cell in one direction. */
static u_int
layout_get_cell_size(struct layout_cell *lc, enum layout_type type)
{
	if (type == LAYOUT_LEFTRIGHT)
		return (lc->g.sx);
	return (lc->g.sy);
}

/* Set the size of a cell in one direction. */
static void
layout_set_cell_size(struct layout_cell *lc, enum layout_type type, u_int size)
{
	if (type == LAYOUT_LEFTRIGHT)
		layout_set_size(lc, size, lc->g.sy, lc->g.xoff, lc->g.yoff);
	else
		layout_set_size(lc, lc->g.sx, size, lc->g.xoff, lc->g.yoff);
}

/* Find the child with the most space above its minimum. */
static struct layout_cell *
layout_fit_spare(struct window *w, struct layout_cell *root,
    struct layout_cell *lc, struct layout_cell *except, u_int *most)
{
	struct layout_cell	*lcchild, *found = NULL;
	u_int			 size, min;

	*most = 0;
	TAILQ_FOREACH(lcchild, &lc->cells, entry) {
		if (lcchild == except ||
		    (!layout_cell_is_tiled(lcchild) &&
		    !layout_cell_has_tiled_child(lcchild)))
			continue;
		size = layout_get_cell_size(lcchild, lc->type);
		min = layout_cell_tree_minimum(w, lcchild, root, lc->type);
		if (size > min && size - min > *most) {
			*most = size - min;
			found = lcchild;
		}
	}
	return (found);
}

/* Make the children of a cell fill it, keeping each above its minimum. */
static int
layout_fit_cell(struct window *w, struct layout_cell *root,
    struct layout_cell *lc)
{
	struct layout_cell	*lcchild, *lcspare, *last = NULL;
	enum layout_type	 type = lc->type, cross;
	u_int			 size, cross_size, min, need, most, total = 0;
	u_int			 child_size, spare_size;
	int			 changed = 0;

	if (type == LAYOUT_WINDOWPANE)
		return (0);
	if (type == LAYOUT_LEFTRIGHT)
		cross = LAYOUT_TOPBOTTOM;
	else
		cross = LAYOUT_LEFTRIGHT;
	size = layout_get_cell_size(lc, type);
	cross_size = layout_get_cell_size(lc, cross);

	TAILQ_FOREACH(lcchild, &lc->cells, entry) {
		if (!layout_cell_is_tiled(lcchild) &&
		    !layout_cell_has_tiled_child(lcchild))
			continue;
		child_size = layout_get_cell_size(lcchild, cross);
		if (child_size != cross_size) {
			layout_set_cell_size(lcchild, cross, cross_size);
			changed = 1;
		}
		if (last != NULL)
			total++;
		total += layout_get_cell_size(lcchild, type);
		last = lcchild;
	}
	if (last == NULL)
		return (changed);
	if (total < size) {
		child_size = layout_get_cell_size(last, type);
		layout_set_cell_size(last, type, child_size + size - total);
		changed = 1;
	}
	while (total > size) {
		lcspare = layout_fit_spare(w, root, lc, NULL, &most);
		if (lcspare == NULL)
			break;
		need = total - size;
		if (need > most)
			need = most;
		spare_size = layout_get_cell_size(lcspare, type);
		layout_set_cell_size(lcspare, type, spare_size - need);
		total -= need;
		changed = 1;
	}

	TAILQ_FOREACH(lcchild, &lc->cells, entry) {
		if (!layout_cell_is_tiled(lcchild) &&
		    !layout_cell_has_tiled_child(lcchild))
			continue;
		min = layout_cell_tree_minimum(w, lcchild, root, type);
		child_size = layout_get_cell_size(lcchild, type);
		while (child_size < min) {
			lcspare = layout_fit_spare(w, root, lc, lcchild, &most);
			if (lcspare == NULL)
				break;
			need = min - child_size;
			if (need > most)
				need = most;
			spare_size = layout_get_cell_size(lcspare, type);
			layout_set_cell_size(lcspare, type, spare_size - need);
			child_size += need;
			layout_set_cell_size(lcchild, type, child_size);
			changed = 1;
		}
	}
	TAILQ_FOREACH(lcchild, &lc->cells, entry) {
		if (layout_cell_has_tiled_child(lcchild))
			changed |= layout_fit_cell(w, root, lcchild);
	}
	return (changed);
}

/*
 * Make sure every cell is big enough for separate borders, growing the layout
 * if there is not enough space. Report whether any cell sizes changed.
 */
struct layout_cell *
layout_fit(struct window *w, int *changed)
{
	struct layout_cell	*root = w->layout_root;
	u_int			 min;
	int			 fitted = 0;

	if (changed != NULL)
		*changed = 0;
	if (root == NULL || !window_border_type_is_separate(w) ||
	    (!layout_cell_is_tiled(root) &&
	    !layout_cell_has_tiled_child(root)))
		return (root);
	min = layout_cell_tree_minimum(w, root, root, LAYOUT_LEFTRIGHT);
	if (root->g.sx < min) {
		root->g.sx = min;
		fitted = 1;
	}
	min = layout_cell_tree_minimum(w, root, root, LAYOUT_TOPBOTTOM);
	if (root->g.sy < min) {
		root->g.sy = min;
		fitted = 1;
	}
	fitted |= layout_fit_cell(w, root, root);
	layout_fix_offsets_cell(root);
	if (changed != NULL)
		*changed = fitted;
	return (root);
}

/*
 * Returns 1 if we need to add an extra line for the pane status line. This is
 * the case for the most upper or lower panes only.
 */
int
layout_add_horizontal_border(struct layout_cell *root, struct layout_cell *lc,
    int status)
{
	if (status == PANE_STATUS_TOP)
		return (layout_cell_is_top(root, lc));
	if (status == PANE_STATUS_BOTTOM)
		return (layout_cell_is_bottom(root, lc));
	return (0);
}

/* Leave room for the borders around pane content. */
static void
layout_reserve_border_space(u_int bx, u_int by, int *xoff, int *yoff,
    u_int *sx, u_int *sy)
{
	if (bx != 0 && *sx >= bx + PANE_MINIMUM) {
		(*xoff)++;
		*sx -= bx;
	}
	if (by != 0 && *sy >= by + PANE_MINIMUM) {
		(*yoff)++;
		*sy -= by;
	}
}

/* Leave room for separate borders: L/T always, R/B on the window edge. */
void
layout_apply_borders(struct window *w, struct layout_cell *root,
    struct layout_cell *lc, int *xoff, int *yoff, u_int *sx, u_int *sy)
{
	u_int	bx, by;

	if (lc == NULL || root == NULL)
		return;
	bx = layout_separate_borders(w, root, lc, LAYOUT_LEFTRIGHT);
	by = layout_separate_borders(w, root, lc, LAYOUT_TOPBOTTOM);
	layout_reserve_border_space(bx, by, xoff, yoff, sx, sy);
}

/* Calculate the size and position available for the pane contents. */
static void
layout_pane_geometry(struct window *w, struct window_pane *wp,
    struct layout_cell *lc, int zoomed, int unzoomed, struct layout_geometry *g)
{
	struct window_mode_entry	*wme;
	struct layout_geometry	*source = &lc->g;
	int			 status, width, pad, reserve, tiled;
	int			 border = 0;
	u_int			 bx = 1, by = 1;

	tiled = !(lc->flags & LAYOUT_CELL_FLOATING);
	if (unzoomed && zoomed) {
		if (lc->flags & LAYOUT_CELL_ZOOMEDTILED) {
			source = &lc->saved.g;
			tiled = 1;
		} else
			source = &lc->fg;
	}
	memcpy(g, source, sizeof *g);
	status = window_get_pane_status(w);
	if (zoomed && !unzoomed) {
		status = window_pane_get_pane_status(wp);
		if (window_border_type_is_separate(w)) {
			wme = TAILQ_FIRST(&wp->modes);
			if (wme == NULL ||
			    (~wme->mode->flags & WINDOW_MODE_FILL_WINDOW)) {
				layout_reserve_border_space(2, 2, &g->xoff,
				    &g->yoff, &g->sx, &g->sy);
			}
		} else
			border = (status != PANE_STATUS_OFF);
	} else if (tiled && window_border_type_is_separate(w)) {
		if (unzoomed && (lc->flags & LAYOUT_CELL_ZOOMEDTILED)) {
			/* Use the saved pane edges to count the borders. */
			if (g->xoff + g->sx == w->sx)
				bx++;
			if (g->yoff + g->sy == w->sy)
				by++;
			layout_reserve_border_space(bx, by, &g->xoff, &g->yoff,
			    &g->sx, &g->sy);
		} else {
			layout_apply_borders(w, w->layout_root, lc, &g->xoff,
			    &g->yoff, &g->sx, &g->sy);
		}
	} else if (unzoomed && (lc->flags & LAYOUT_CELL_ZOOMEDTILED)) {
		if (status == PANE_STATUS_TOP)
			border = (g->yoff == 0);
		else if (status == PANE_STATUS_BOTTOM)
			border = (g->yoff + g->sy == w->sy);
	} else if (tiled) {
		border = layout_add_horizontal_border(w->layout_root, lc,
		    status);
	}
	if (border) {
		if (status == PANE_STATUS_TOP)
			g->yoff++;
		if (g->sy > 1)
			g->sy--;
	}

	/*
	 * The layout ignores anything a mode does to the scrollbars while the
	 * window is zoomed.
	 */
	if ((unzoomed && zoomed) || w != wp->window) {
		if (w->sb == PANE_SCROLLBARS_ALWAYS)
			reserve = !SCREEN_IS_ALTERNATE(&wp->base);
		else
			reserve = 0;
	} else
		reserve = window_pane_scrollbar_reserve(wp);
	if (reserve) {
		width = wp->scrollbar_style.width;
		pad = wp->scrollbar_style.pad;
		if (width < 1)
			width = 1;
		if (pad > 0)
			width += pad;
		if ((int)g->sx - width < PANE_MINIMUM)
			width = (int)g->sx - PANE_MINIMUM;
		g->sx -= width;
		if (w->sb_pos == PANE_SCROLLBARS_LEFT)
			g->xoff += width;
	}
}

/* Get the size allowed by pane-max-width or pane-max-height. */
static u_int
layout_get_pane_limit(struct window_pane *wp, const char *name, u_int size)
{
	const char	*s = options_get_string(wp->options, name);
	char		*cause;
	u_int		 limit;

	limit = args_string_percentage(s, 0, PANE_MAXIMUM, size, &cause);
	if (cause != NULL) {
		free(cause);
		return (size);
	}
	if (limit == 0 || limit >= size)
		return (size);
	if (limit < PANE_MINIMUM)
		return (PANE_MINIMUM);
	return (limit);
}

/*
 * Make a pane smaller than its cell if it has a maximum size. It is put at the
 * top centre of the cell. Floating panes are not limited and zoomed panes only
 * in width.
 */
static void
layout_limit_pane(struct window_pane *wp, int unzoomed,
    struct layout_geometry *g, struct layout_margins *m)
{
	struct layout_cell		*lc = wp->layout_cell;
	struct window_mode_entry	*wme = TAILQ_FIRST(&wp->modes);
	int				 zoomed;
	u_int				 limit;

	memset(m, 0, sizeof *m);
	if ((lc->flags & LAYOUT_CELL_FLOATING) &&
	    (~lc->flags & LAYOUT_CELL_ZOOMEDTILED))
		return;
	zoomed = (wp->flags & PANE_ZOOMED) && !unzoomed;
	if (zoomed &&
	    wme != NULL &&
	    (wme->mode->flags & WINDOW_MODE_FILL_WINDOW))
		return;

	limit = layout_get_pane_limit(wp, "pane-max-width", g->sx);
	m->left = (g->sx - limit) / 2;
	m->right = g->sx - limit - m->left;
	g->xoff += m->left;
	g->sx = limit;

	if (!zoomed) {
		limit = layout_get_pane_limit(wp, "pane-max-height", g->sy);
		m->bottom = g->sy - limit;
		g->sy = limit;
	}
}

/*
 * Get the pane content geometry in the current or unzoomed layout and the
 * margins around it.
 */
int
layout_get_pane_geometry(struct window_pane *wp, int unzoomed,
    struct layout_geometry *g, struct layout_margins *m)
{
	if (wp->layout_cell == NULL)
		return (0);
	layout_pane_geometry(wp->window, wp, wp->layout_cell,
	    wp->flags & PANE_ZOOMED, unzoomed, g);
	layout_limit_pane(wp, unzoomed, g, m);
	return (1);
}

/* Update pane offsets and sizes based on their cells. */
int
layout_fix_panes(struct window *w, struct window_pane *skip)
{
	struct window_pane	*wp;
	struct layout_geometry	 g;
	struct layout_margins	 m;
	int			 old_xoff, old_yoff, changed = 0;
	u_int			 old_sx, old_sy;

	TAILQ_FOREACH(wp, &w->panes, entry) {
		if (wp->layout_cell == NULL || wp == skip)
			continue;

		if (wp->flags & PANE_ZOOMED)
			layout_set_size(wp->layout_cell, w->sx, w->sy, 0, 0);

		old_xoff = wp->xoff;
		old_yoff = wp->yoff;
		old_sx = wp->sx;
		old_sy = wp->sy;

		layout_get_pane_geometry(wp, 0, &g, &m);
		if (memcmp(&wp->margins, &m, sizeof m) != 0) {
			memcpy(&wp->margins, &m, sizeof wp->margins);
			changed = 1;
		}
		wp->xoff = g.xoff;
		wp->yoff = g.yoff;
		window_pane_resize(wp, g.sx, g.sy);

		if (wp->xoff != old_xoff ||
		    wp->yoff != old_yoff ||
		    wp->sx != old_sx ||
		    wp->sy != old_sy) {
			if (window_pane_scrollbar_reserve(wp))
				wp->flags |= PANE_REDRAWSCROLLBAR;
			changed = 1;
		}
	}
	if (changed)
		redraw_invalidate_scene(w);
	return (changed);
}

/* Count the number of available cells in a layout. */
u_int
layout_count_cells(struct layout_cell *lc, int with_floating)
{
	struct layout_cell	*lcchild;
	u_int			 count = 0;

	switch (lc->type) {
	case LAYOUT_WINDOWPANE:
		if (lc->flags & LAYOUT_CELL_FLOATING && !with_floating)
			return 0;
		return (1);
	case LAYOUT_LEFTRIGHT:
	case LAYOUT_TOPBOTTOM:
		TAILQ_FOREACH(lcchild, &lc->cells, entry)
			count += layout_count_cells(lcchild, with_floating);
		return (count);
	default:
		fatalx("bad layout type");
	}
}

/* Calculate how much size is available to be removed from a cell. */
static u_int
layout_resize_check(struct window *w, struct layout_cell *lc,
    enum layout_type type)
{
	struct layout_cell	*lcchild;
	u_int			 available, minimum;

	/* Floating cells do not take space from the tiled layout. */
	if (!layout_cell_is_tiled(lc) && !layout_cell_has_tiled_child(lc))
		return (0);

	if (lc->type == LAYOUT_WINDOWPANE) {
		/* Space available in this cell only. */
		if (type == LAYOUT_LEFTRIGHT)
			available = lc->g.sx;
		else
			available = lc->g.sy;
		minimum = layout_pane_minimum_size(w, lc, w->layout_root, type);
		if (available > minimum)
			available -= minimum;
		else
			available = 0;
	} else if (lc->type == type) {
		/* Same type: total of available space in all child cells. */
		available = 0;
		TAILQ_FOREACH(lcchild, &lc->cells, entry)
			available += layout_resize_check(w, lcchild, type);
	} else {
		/* Different type: minimum of available space in child cells. */
		minimum = UINT_MAX;
		TAILQ_FOREACH(lcchild, &lc->cells, entry) {
			if (!layout_cell_is_tiled(lcchild) &&
			    !layout_cell_has_tiled_child(lcchild))
				continue;
			available = layout_resize_check(w, lcchild, type);
			if (available < minimum)
				minimum = available;
		}
		available = minimum;
	}

	return (available);
}

/*
 * Adjust cell size evenly, including altering its children. This function
 * expects the change to have already been bounded to the space available.
 */
void
layout_resize_adjust(struct window *w, struct layout_cell *lc,
    enum layout_type type, int change)
{
	struct layout_cell	*lcchild;
	int			 changed;

	/* Track size changes along the split. */
	if (change != 0) {
		if (lc->type == type)
			lc->generation++;
		if (lc->parent != NULL && lc->parent->type == type)
			lc->parent->generation++;
	}

	/* Adjust the cell size. */
	if (type == LAYOUT_LEFTRIGHT)
		lc->g.sx += change;
	else
		lc->g.sy += change;

	/* If this is a leaf cell, that is all that is necessary. */
	if (type == LAYOUT_WINDOWPANE)
		return;

	/* Child cell runs in a different direction. */
	if (lc->type != type) {
		TAILQ_FOREACH(lcchild, &lc->cells, entry) {
			if (!layout_cell_is_tiled(lcchild) &&
			    !layout_cell_has_tiled_child(lcchild))
				continue;
			layout_resize_adjust(w, lcchild, type, change);
		}
		return;
	}

	/*
	 * If a node doesn't contain any tiled cells, there is nothing to do.
	 */
	if (!layout_cell_has_tiled_child(lc))
		return;

	/*
	 * Child cell runs in the same direction. Adjust each child equally
	 * until no further change is possible.
	 */
	while (change != 0) {
		changed = 0;
		TAILQ_FOREACH(lcchild, &lc->cells, entry) {
			if (change == 0)
				break;
			if (!layout_cell_is_tiled(lcchild) &&
			    !layout_cell_has_tiled_child(lcchild))
				continue;
			if (change > 0) {
				layout_resize_adjust(w, lcchild, type, 1);
				change--;
				changed = 1;
				continue;
			}
			if (layout_resize_check(w, lcchild, type) > 0) {
				layout_resize_adjust(w, lcchild, type, -1);
				change++;
				changed = 1;
			}
		}
		if (!changed)
			break;
	}
}

/* Resizes a cell to a specified size */
void
layout_resize_set_size(struct window *w, struct layout_cell *lc,
    enum layout_type type, u_int size)
{
	int	change;

	if (type == LAYOUT_LEFTRIGHT)
		change = size - lc->g.sx;
	else
		change = size - lc->g.sy;
	layout_resize_adjust(w, lc, type, change);
}

/* Find and return the nearest neighbour to a cell in a specific direction. */
static struct layout_cell *
layout_cell_get_neighbour_dir(struct layout_cell *lc, int direction)
{
	struct layout_cell	*lcn = lc;

	while (1) {
		if (direction)
			lcn = TAILQ_NEXT(lcn, entry);
		else
			lcn = TAILQ_PREV(lcn, layout_cells, entry);

		if (lcn == NULL ||
		    layout_cell_is_tiled(lcn) ||
		    layout_cell_has_tiled_child(lcn))
			return (lcn);
	}
}

/* Find a tiled sibling, preferring the preceding cell. */
struct layout_cell *
layout_cell_get_neighbour(struct layout_cell *lc)
{
	struct layout_cell	*lcother;

	if (lc->parent == NULL)
		return (NULL);

	lcother = layout_cell_get_neighbour_dir(lc, 0);
	if (lcother == NULL)
		lcother = layout_cell_get_neighbour_dir(lc, 1);

	return (lcother);
}

/* Destroy a cell and redistribute the space. */
void
layout_destroy_cell(struct window *w, struct layout_cell *lc,
    struct layout_cell **lcroot)
{
	struct layout_cell	*lcother = NULL, *lcparent;
	int			 change;

	/* If no parent, this is the last pane in a window. */
	lcparent = lc->parent;
	if (lcparent == NULL) {
		if (*lcroot == lc)
			*lcroot = NULL;
		layout_free_cell(lc, 0);
		return;
	}

	if (layout_cell_is_tiled(lc) || layout_cell_has_tiled_child(lc))
		lcparent->generation++;
	if (!layout_cell_is_tiled(lc)) {
		TAILQ_REMOVE(&lcparent->cells, lc, entry);
		layout_free_cell(lc, 0);
		goto out;
	}

	lcother = layout_cell_get_neighbour(lc);
	if (lcother != NULL) {
		if (lcparent->type == LAYOUT_LEFTRIGHT)
			change = lc->g.sx + 1;
		else
			change = lc->g.sy + 1;
		layout_resize_adjust(w, lcother, lcparent->type, change);
	} else
		layout_remove_tiled_cell(w, lcparent);

	/* Remove this from the parent's list. */
	TAILQ_REMOVE(&lcparent->cells, lc, entry);
	layout_free_cell(lc, 0);

out:
	/*
	 * If the parent now has one cell, remove the parent from the tree and
	 * replace it by that cell.
	 */
	lc = TAILQ_FIRST(&lcparent->cells);
	if (lc != NULL && TAILQ_NEXT(lc, entry) == NULL) {
		TAILQ_REMOVE(&lcparent->cells, lc, entry);

		layout_forget_tiled_size(lc);
		lc->parent = lcparent->parent;
		if (lc->parent == NULL) {
			if (layout_cell_is_tiled(lc)) {
				lc->g.xoff = 0;
				lc->g.yoff = 0;
			}
			*lcroot = lc;
		} else
			TAILQ_REPLACE(&lc->parent->cells, lcparent, lc, entry);

		layout_free_cell(lcparent, 0);
	}
}

/* Initialize layout for pane. */
void
layout_init(struct window *w, struct window_pane *wp)
{
	struct layout_cell	*lc;

	lc = w->layout_root = layout_create_cell(NULL);
	layout_set_size(lc, w->sx, w->sy, 0, 0);
	layout_make_leaf(lc, wp);
	layout_fix_panes(w, NULL);
}

/* Free layout for pane. */
void
layout_free(struct window *w, int only_nodes)
{
	layout_free_cell(w->layout_root, only_nodes);
}

/* Move and resize floating panes so they stay inside the window. */
static void
layout_clamp_floating_panes(struct window *w, u_int sx, u_int sy)
{
	struct window_pane	*wp;
	struct layout_cell	*lc;
	u_int			 pad, avail, csx, csy;

	TAILQ_FOREACH(wp, &w->z_index, zentry) {
		lc = wp->layout_cell;
		if (lc == NULL ||
		    (~lc->flags & LAYOUT_CELL_FLOATING) ||
		    (wp->flags & PANE_ZOOMED)) {
			continue;
		}
		if (window_pane_get_pane_lines(wp) == PANE_LINES_NONE)
			pad = 0;
		else
			pad = 1;

		csx = lc->g.sx;
		avail = (sx > 2 * pad) ? sx - 2 * pad : 0;
		if (csx > avail)
			csx = (avail > PANE_MINIMUM) ? avail : PANE_MINIMUM;
		csy = lc->g.sy;
		avail = (sy > 2 * pad) ? sy - 2 * pad : 0;
		if (csy > avail)
			csy = (avail > PANE_MINIMUM) ? avail : PANE_MINIMUM;
		if (csx != lc->g.sx || csy != lc->g.sy)
			layout_set_size(lc, csx, csy, lc->g.xoff, lc->g.yoff);

		if (lc->g.xoff + lc->g.sx + pad > sx) {
			if (lc->g.sx + 2 * pad >= sx)
				lc->g.xoff = pad;
			else
				lc->g.xoff = sx - lc->g.sx - pad;
		}
		if (lc->g.yoff + lc->g.sy + pad > sy) {
			if (lc->g.sy + 2 * pad >= sy)
				lc->g.yoff = pad;
			else
				lc->g.yoff = sy - lc->g.sy - pad;
		}
	}
}

/* Resize the entire layout after window resize. */
void
layout_resize(struct window *w, u_int sx, u_int sy)
{
	struct layout_cell	*lc = w->layout_root;
	int			 xlimit, ylimit, xchange, ychange;

	/*
	 * Adjust horizontally. Do not attempt to reduce the layout lower than
	 * the minimum (more than the amount returned by layout_resize_check).
	 *
	 * This can mean that the window size is smaller than the total layout
	 * size: redrawing this is handled at a higher level, but it does leave
	 * a problem with growing the window size here: if the current size is
	 * < the minimum, growing proportionately by adding to each pane is
	 * wrong as it would keep the layout size larger than the window size.
	 * Instead, spread the difference between the minimum and the new size
	 * out proportionately - this should leave the layout fitting the new
	 * window size.
	 */
	if (!layout_cell_is_tiled(lc) && !layout_cell_has_tiled_child(lc)) {
		if (lc->type != LAYOUT_WINDOWPANE)
			layout_set_size(lc, sx, sy, 0, 0);
		layout_clamp_floating_panes(w, sx, sy);
		layout_fix_panes(w, NULL);
		return;
	}
	xchange = sx - lc->g.sx;
	xlimit = layout_resize_check(w, lc, LAYOUT_LEFTRIGHT);
	if (xchange < 0 && xchange < -xlimit)
		xchange = -xlimit;
	if (xlimit == 0) {
		if (sx <= lc->g.sx)	/* lc->g.sx is minimum possible */
			xchange = 0;
		else
			xchange = sx - lc->g.sx;
	}
	if (xchange != 0)
		layout_resize_adjust(w, lc, LAYOUT_LEFTRIGHT, xchange);

	/* Adjust vertically in a similar fashion. */
	ychange = sy - lc->g.sy;
	ylimit = layout_resize_check(w, lc, LAYOUT_TOPBOTTOM);
	if (ychange < 0 && ychange < -ylimit)
		ychange = -ylimit;
	if (ylimit == 0) {
		if (sy <= lc->g.sy)	/* lc->g.sy is minimum possible */
			ychange = 0;
		else
			ychange = sy - lc->g.sy;
	}
	if (ychange != 0)
		layout_resize_adjust(w, lc, LAYOUT_TOPBOTTOM, ychange);

	/* Fix cell offsets. */
	layout_fix_offsets(w);
	layout_clamp_floating_panes(w, sx, sy);
	layout_fix_panes(w, NULL);
}

/* Resize a pane to an absolute size. */
void
layout_resize_pane_to(struct window_pane *wp, enum layout_type type,
    u_int new_size)
{
	struct window	       *w = wp->window;
	struct layout_cell     *lc, *lcparent;
	int			change, size;

	lc = wp->layout_cell;

	/* Find next parent of the same type. */
	lcparent = lc->parent;
	while (lcparent != NULL && lcparent->type != type) {
		lc = lcparent;
		lcparent = lc->parent;
	}
	if (lcparent == NULL)
		return;

	/* -x/-y are content size; grow to include separate borders. */
	new_size += layout_separate_borders(w, w->layout_root, lc, type);

	/* Work out the size adjustment. */
	if (type == LAYOUT_LEFTRIGHT)
		size = lc->g.sx;
	else
		size = lc->g.sy;
	if (layout_cell_is_last_tiled(lc))
		change = size - new_size;
	else
		change = new_size - size;

	/* Resize the pane. */
	layout_resize_pane(wp, type, change, 1);
}

/* Resize a floating pane to an absolute size. */
int
layout_resize_floating_pane_to(struct window_pane *wp, enum layout_type type,
    u_int size, char **cause)
{
	struct layout_cell	*lc = wp->layout_cell;

	if (~lc->flags & LAYOUT_CELL_FLOATING) {
		*cause = xstrdup("pane is not floating");
		return (-1);
	}

	if (window_pane_get_pane_lines(wp) != PANE_LINES_NONE &&
	    size >= PANE_MINIMUM + 2)
		size -= 2;
	if (size < PANE_MINIMUM || size > PANE_MAXIMUM) {
		*cause = xstrdup("size is too big or too small");
		return (-1);
	}

	if (type == LAYOUT_TOPBOTTOM) {
		if (lc->g.sy == size)
			return (0);
		lc->g.sy = size;
	} else {
		if (lc->g.sx == size)
			return (0);
		lc->g.sx = size;
	}
	redraw_invalidate_scene(wp->window);
	return (0);
}

/* Resize a floating pane relative to its current size. */
int
layout_resize_floating_pane(struct window_pane *wp, enum layout_type type,
    int change, int opposite, char **cause)
{
	struct layout_cell	*lc = wp->layout_cell;
	u_int			 size;

	if (~lc->flags & LAYOUT_CELL_FLOATING) {
		*cause = xstrdup("pane is not floating");
		return (-1);
	}
	if (change == 0)
		return (0);

	if (type == LAYOUT_TOPBOTTOM) {
		size = lc->g.sy + change;
		if (size < PANE_MINIMUM || size > PANE_MAXIMUM) {
			*cause = xstrdup("change is too big or too small");
			return (-1);
		}
		lc->g.sy = size;
		if (opposite)
			lc->g.yoff -= change;
	} else {
		size = lc->g.sx + change;
		if (size < PANE_MINIMUM || size > PANE_MAXIMUM) {
			*cause = xstrdup("change is too big or too small");
			return (-1);
		}
		lc->g.sx = size;
		if (opposite)
			lc->g.xoff -= change;
	}
	redraw_invalidate_scene(wp->window);
	return (0);
}

/* Resize a layout cell. */
void
layout_resize_layout(struct window *w, struct layout_cell *lc,
    enum layout_type type, int change, int opposite)
{
	int	needed, size;

	/* Grow or shrink the cell. */
	needed = change;
	while (needed != 0) {
		if (change > 0) {
			size = layout_resize_pane_grow(w, lc, type, needed,
			    opposite);
			needed -= size;
		} else {
			size = layout_resize_pane_shrink(w, lc, type, needed);
			needed += size;
		}

		if (size == 0)	/* no more change possible */
			break;
	}

	/* Fix cell offsets. */
	layout_fix_offsets(w);
	layout_fix_panes(w, NULL);
	events_fire_window("window-layout-changed", w);
}

/* Resize a single pane within the layout. */
void
layout_resize_pane(struct window_pane *wp, enum layout_type type, int change,
    int opposite)
{
	struct layout_cell	*lc = wp->layout_cell, *lcparent;

	/* Find next parent of the same type. */
	lcparent = lc->parent;
	while (lcparent != NULL && lcparent->type != type) {
		lc = lcparent;
		lcparent = lc->parent;
	}
	if (lcparent == NULL)
		return;

	/* If this is the last tiled cell, move back one. */
	if (layout_cell_is_last_tiled(lc)) {
		lc = layout_cell_get_neighbour_dir(lc, 0);
		if (lc == NULL)
			return;
	}

	layout_resize_layout(wp->window, lc, type, change, opposite);
}

/* Helper function to grow pane. */
static int
layout_resize_pane_grow(struct window *w, struct layout_cell *lc,
    enum layout_type type, int needed, int opposite)
{
	struct layout_cell	*lcadd, *lcremove;
	u_int			 size = 0;

	/* Growing. Always add to the current cell. */
	lcadd = lc;

	/* Look towards the tail for a suitable cell for reduction. */
	lcremove = layout_cell_get_neighbour_dir(lc, 1);
	while (lcremove != NULL) {
		size = layout_resize_check(w, lcremove, type);
		if (size > 0)
			break;
		lcremove = layout_cell_get_neighbour_dir(lcremove, 1);
	}

	/* If none found, look towards the head. */
	if (opposite && lcremove == NULL) {
		lcremove = layout_cell_get_neighbour_dir(lc, 0);
		while (lcremove != NULL) {
			size = layout_resize_check(w, lcremove, type);
			if (size > 0)
				break;
			lcremove = layout_cell_get_neighbour_dir(lcremove, 0);
		}
	}
	if (lcremove == NULL)
		return (0);

	/* Change the cells. */
	if (size > (u_int) needed)
		size = needed;
	layout_resize_adjust(w, lcadd, type, size);
	layout_resize_adjust(w, lcremove, type, -size);
	return (size);
}

/* Helper function to shrink pane. */
static int
layout_resize_pane_shrink(struct window *w, struct layout_cell *lc,
    enum layout_type type, int needed)
{
	struct layout_cell	*lcadd, *lcremove;
	u_int			 size;

	/* Shrinking. Find cell to remove from by walking towards head. */
	lcremove = lc;
	do {
		size = layout_resize_check(w, lcremove, type);
		if (size != 0)
			break;
		lcremove = layout_cell_get_neighbour_dir(lcremove, 0);
	} while (lcremove != NULL);
	if (lcremove == NULL)
		return (0);

	/* And add onto the next cell (from the original cell). */
	lcadd = layout_cell_get_neighbour_dir(lc, 1);
	if (lcadd == NULL)
		return (0);

	/* Change the cells. */
	if (size > (u_int) -needed)
		size = -needed;
	layout_resize_adjust(w, lcadd, type, size);
	layout_resize_adjust(w, lcremove, type, -size);
	return (size);
}

/* Assign window pane to new cell. */
void
layout_assign_pane(struct layout_cell *lc, struct window_pane *wp,
    int do_not_resize)
{
	layout_make_leaf(lc, wp);
	if (do_not_resize)
		layout_fix_panes(wp->window, wp);
	else
		layout_fix_panes(wp->window, NULL);
}

/* Calculate the new pane size for resized parent. */
static u_int
layout_new_pane_size(struct window *w, u_int previous, struct layout_cell *lc,
    enum layout_type type, u_int size, u_int count_left, u_int size_left)
{
	u_int	new_size, min, max, available, minimum;

	/* If this is the last cell, it can take all of the remaining size. */
	if (count_left == 1)
		return (size_left);

	/* How much is available in this parent? */
	available = layout_resize_check(w, lc, type);

	/*
	 * Work out the minimum size of this cell and the new size
	 * proportionate to the previous size.
	 */
	min = (PANE_MINIMUM + 1) * (count_left - 1);
	if (type == LAYOUT_LEFTRIGHT) {
		if (lc->g.sx - available > min)
			min = lc->g.sx - available;
		new_size = (lc->g.sx * size) / previous;
	} else {
		if (lc->g.sy - available > min)
			min = lc->g.sy - available;
		new_size = (lc->g.sy * size) / previous;
	}

	/* Check against the maximum and minimum size. */
	max = size_left - min;
	if (new_size > max)
		new_size = max;
	minimum = layout_cell_minimum(w, lc, w->layout_root, type);
	if (new_size < minimum)
		new_size = minimum;
	return (new_size);
}

/* Check if the cell and all its children can be resized to a specific size. */
static int
layout_set_size_check(struct window *w, struct layout_cell *lc,
    enum layout_type type, int size)
{
	struct layout_cell	*lcchild;
	u_int			 new_size, available, previous, count, idx;
	int			 minimum;

	/* Cells with no children must just be bigger than minimum. */
	if (lc->type == LAYOUT_WINDOWPANE) {
		minimum = layout_cell_minimum(w, lc, w->layout_root, type);
		return (size >= minimum);
	}
	available = size;

	/* Count number of children. */
	count = 0;
	TAILQ_FOREACH(lcchild, &lc->cells, entry)
		count++;

	/* Check new size will work for each child. */
	if (lc->type == type) {
		if (available < (count * 2) - 1)
			return (0);

		if (type == LAYOUT_LEFTRIGHT)
			previous = lc->g.sx;
		else
			previous = lc->g.sy;

		idx = 0;
		TAILQ_FOREACH(lcchild, &lc->cells, entry) {
			new_size = layout_new_pane_size(w, previous, lcchild,
			    type, size, count - idx, available);
			if (idx == count - 1) {
				if (new_size > available)
					return (0);
				available -= new_size;
			} else {
				if (new_size + 1 > available)
					return (0);
				available -= new_size + 1;
			}
			if (!layout_set_size_check(w, lcchild, type, new_size))
				return (0);
			idx++;
		}
	} else {
		TAILQ_FOREACH(lcchild, &lc->cells, entry) {
			if (lcchild->type == LAYOUT_WINDOWPANE)
				continue;
			if (!layout_set_size_check(w, lcchild, type, size))
				return (0);
		}
	}

	return (1);
}

/* Resize all child cells to fit within the current cell. */
static void
layout_resize_child_cells(struct window *w, struct layout_cell *lc)
{
	struct layout_cell	*lcchild;
	u_int			 prev, available, count, idx;

	if (lc->type == LAYOUT_WINDOWPANE)
		return;

	lc->generation++;

	/* What is the current size used? */
	count = 0;
	prev = 0;
	TAILQ_FOREACH(lcchild, &lc->cells, entry) {
		if (!layout_cell_is_tiled(lcchild) &&
		    !layout_cell_has_tiled_child(lcchild))
			continue;
		count++;
		if (lc->type == LAYOUT_LEFTRIGHT)
			prev += lcchild->g.sx;
		else if (lc->type == LAYOUT_TOPBOTTOM)
			prev += lcchild->g.sy;
	}
	if (count == 0)
		return;
	prev += (count - 1);

	/* And how much is available? */
	available = 0;
	if (lc->type == LAYOUT_LEFTRIGHT)
		available = lc->g.sx;
	else if (lc->type == LAYOUT_TOPBOTTOM)
		available = lc->g.sy;

	/* Resize children into the new size. */
	idx = 0;
	TAILQ_FOREACH(lcchild, &lc->cells, entry) {
		if (!layout_cell_is_tiled(lcchild) &&
		    !layout_cell_has_tiled_child(lcchild))
			continue;
		if (lc->type == LAYOUT_TOPBOTTOM) {
			lcchild->g.sx = lc->g.sx;
			lcchild->g.xoff = lc->g.xoff;
		} else {
			lcchild->g.sx = layout_new_pane_size(w, prev, lcchild,
			    lc->type, lc->g.sx, count - idx, available);
			available -= (lcchild->g.sx + 1);
		}
		if (lc->type == LAYOUT_LEFTRIGHT) {
			lcchild->g.sy = lc->g.sy;
			lcchild->g.yoff = lc->g.yoff;
		} else {
			lcchild->g.sy = layout_new_pane_size(w, prev, lcchild,
			    lc->type, lc->g.sy, count - idx, available);
			available -= (lcchild->g.sy + 1);
		}
		layout_resize_child_cells(w, lcchild);
		idx++;
	}
}

/*
 * Replaces the provided layout cell with a new node of the specified type and
 * inserts the cell into it. Used when creating new cells requires a different
 * layout type, or when the root layout is a window pane.
 */
struct layout_cell *
layout_replace_with_node(struct window *w, struct layout_cell *lc,
    enum layout_type type)
{
	struct layout_cell	*lcparent;

	lcparent = layout_create_cell(lc->parent);
	layout_make_node(lcparent, type);
	layout_set_size(lcparent, lc->g.sx, lc->g.sy, lc->g.xoff, lc->g.yoff);
	if (lc->parent == NULL)
		w->layout_root = lcparent;
	else
		TAILQ_REPLACE(&lc->parent->cells, lc, lcparent, entry);

	/* Insert the old cell. */
	if (lc->parent != NULL)
		lc->parent->generation++;
	layout_forget_tiled_size(lc);
	lc->parent = lcparent;
	TAILQ_INSERT_HEAD(&lcparent->cells, lc, entry);

	return (lcparent);
}

/* Checks if there is enough space for two new panes. */
static int
layout_split_check_space(struct window *w, struct window_pane *wp,
    struct layout_cell *lc, enum layout_type type)
{
	struct layout_cell	*root = w->layout_root;
	struct style		*sb_style = &wp->scrollbar_style;
	u_int			 minimum, sx = lc->g.sx, sy = lc->g.sy;
	u_int			 borders;
	int			 status;

	if (lc->flags & LAYOUT_CELL_FLOATING)
		fatalx("floating cells cannot be split");

	status = window_get_pane_status(w);
	borders = layout_separate_borders(w, root, lc, type);

	switch (type) {
	case LAYOUT_LEFTRIGHT:
		if (borders != 0) {
			minimum = PANE_MINIMUM * 2 + 2 + borders;
			if (w->sb == PANE_SCROLLBARS_ALWAYS)
				minimum += 2 * (sb_style->width + sb_style->pad);
		} else if (w->sb == PANE_SCROLLBARS_ALWAYS) {
			minimum = PANE_MINIMUM * 2 + sb_style->width +
			    sb_style->pad;
		} else
			minimum = PANE_MINIMUM * 2 + 1;
		if (sx < minimum)
			return (0);
		break;
	case LAYOUT_TOPBOTTOM:
		if (borders != 0)
			minimum = PANE_MINIMUM * 2 + 2 + borders;
		else if (layout_add_horizontal_border(root, lc, status))
			minimum = PANE_MINIMUM * 2 + 2;
		else
			minimum = PANE_MINIMUM * 2 + 1;
		if (sy < minimum)
			return (0);
		break;
	default:
		fatalx("bad layout type");
	}

	return (1);
}

/* Calculates the new cell sizes when splitting a pane. */
void
layout_split_sizes(struct window *w, struct layout_cell *lc, int size,
    int before, enum layout_type type, u_int *size1, u_int *size2,
    u_int *saved_size)
{
	u_int		 s1, s2, ss, borders;
	u_int		 min1 = PANE_MINIMUM, min2 = PANE_MINIMUM;
	u_int		 sx = lc->g.sx, sy = lc->g.sy;

	if (type == LAYOUT_LEFTRIGHT)
		ss = sx;
	else
		ss = sy;
	if (size < 0)
		s2 = ((ss + 1) / 2) - 1;
	else if (before)
		s2 = ss - size - 1;
	else
		s2 = size;

	borders = layout_separate_borders(w, w->layout_root, lc, type);
	if (borders != 0) {
		if (type == LAYOUT_LEFTRIGHT &&
		    w->sb == PANE_SCROLLBARS_ALWAYS) {
			min1 += layout_cell_scrollbar_size(w, lc);
			min2 += layout_cell_scrollbar_size(w, lc);
		}
		/* -l is the size inside the borders. */
		min1 += 1;
		min2 += borders;
		if (size >= 0 && before)
			s2 = ss - size - 2;
		else if (size >= 0)
			s2 = size + borders;
	}
	if (s2 < min2)
		s2 = min2;
	else if (s2 > ss - min1 - 1)
		s2 = ss - min1 - 1;
	s1 = ss - 1 - s2;

	*size1 = s1;
	*size2 = s2;
	*saved_size = ss;
}

/*
 * Split a pane into two. size is a hint, or -1 for default half/half
 * split. This must be followed by layout_assign_pane before much else happens!
 */
static struct layout_cell *
layout_split_pane(struct window *w, struct layout_cell *lc,
    struct window_pane *wp, enum layout_type type, int size, int flags)
{
	struct layout_cell	*lcparent, *lcnew, *lc1, *lc2;
	u_int			 sx, sy, xoff, yoff, size1, size2;
	u_int			 new_size, saved_size, resize_first = 0;
	int			 full_size = (flags & SPAWN_FULLSIZE);
	int			 before = (flags & SPAWN_BEFORE);

	/* Copy the old cell size. */
	sx = lc->g.sx;
	sy = lc->g.sy;
	xoff = lc->g.xoff;
	yoff = lc->g.yoff;

	/* Check there is enough space for the two new panes. */
	if (!layout_split_check_space(w, wp, lc, type))
		return (NULL);

	/*
	 * Calculate new cell sizes. size is the target size or -1 for middle
	 * split, size1 is the size of the top/left and size2 the bottom/right.
	 */
	layout_split_sizes(w, lc, size, before, type, &size1, &size2,
	    &saved_size);

	/* Which size are we using? */
	if (flags & SPAWN_BEFORE)
		new_size = size2;
	else
		new_size = size1;

	/* Confirm there is enough space for full size pane. */
	if (full_size && !layout_set_size_check(w, lc, type, new_size))
		return (NULL);

	if (lc->parent != NULL && lc->parent->type == type) {
		/*
		 * If the parent exists and is of the same type as the split,
		 * create a new cell and insert it after this one.
		 */
		lcparent = lc->parent;
		lcnew = layout_create_cell(lcparent);
		if (flags & SPAWN_BEFORE)
			TAILQ_INSERT_BEFORE(lc, lcnew, entry);
		else
			TAILQ_INSERT_AFTER(&lcparent->cells, lc, lcnew, entry);
	} else if (full_size && lc->parent == NULL && lc->type == type) {
		/*
		 * If the new full size pane is the same type as the root
		 * split, insert the new pane under the existing root cell
		 * instead of creating a new root cell. The existing layout
		 * must be resized before inserting the new cell.
		 */
		if (lc->type == LAYOUT_LEFTRIGHT) {
			lc->g.sx = new_size;
			layout_resize_child_cells(w, lc);
			lc->g.sx = saved_size;
		} else if (lc->type == LAYOUT_TOPBOTTOM) {
			lc->g.sy = new_size;
			layout_resize_child_cells(w, lc);
			lc->g.sy = saved_size;
		}
		resize_first = 1;

		/* Create the new cell. */
		lcnew = layout_create_cell(lc);
		size = saved_size - 1 - new_size;
		if (lc->type == LAYOUT_LEFTRIGHT)
			layout_set_size(lcnew, size, sy, 0, 0);
		else if (lc->type == LAYOUT_TOPBOTTOM)
			layout_set_size(lcnew, sx, size, 0, 0);
		if (flags & SPAWN_BEFORE)
			TAILQ_INSERT_HEAD(&lc->cells, lcnew, entry);
		else
			TAILQ_INSERT_TAIL(&lc->cells, lcnew, entry);
	} else {
		/*
		 * Otherwise create a new parent and insert it.
		 */

		/* Create and insert the replacement parent. */
		lcparent = layout_replace_with_node(w, lc, type);

		/* Create the new child cell. */
		lcnew = layout_create_cell(lcparent);
		if (flags & SPAWN_BEFORE)
			TAILQ_INSERT_HEAD(&lcparent->cells, lcnew, entry);
		else
			TAILQ_INSERT_TAIL(&lcparent->cells, lcnew, entry);
	}
	if (flags & SPAWN_BEFORE) {
		lc1 = lcnew;
		lc2 = lc;
	} else {
		lc1 = lc;
		lc2 = lcnew;
	}

	/*
	 * Set new cell sizes. size1 is the size of the top/left and size2 the
	 * bottom/right.
	 */
	if (!resize_first && type == LAYOUT_LEFTRIGHT) {
		layout_set_size(lc1, size1, sy, xoff, yoff);
		layout_set_size(lc2, size2, sy, xoff + lc1->g.sx + 1, yoff);
	} else if (!resize_first && type == LAYOUT_TOPBOTTOM) {
		layout_set_size(lc1, sx, size1, xoff, yoff);
		layout_set_size(lc2, sx, size2, xoff, yoff + lc1->g.sy + 1);
	}
	if (full_size) {
		if (!resize_first)
			layout_resize_child_cells(w, lc);
		layout_fix_offsets(w);
	}

	return (lcnew);
}

/*
 * Creates a cell for a new floating pane. This must be followed by
 * layout_assign_pane before much else happens!
 */
struct layout_cell *
layout_floating_pane(struct window *w, struct window_pane *wp,
    struct layout_geometry *lg)
{
	struct layout_cell	*lc, *lcnew, *lcparent;

	if (wp == NULL)
		lc = w->layout_root;
	else
		lc = layout_find_pane_cell(w->layout_root, wp);
	lcparent = lc->parent;

	if (lcparent == NULL) {
		/*
		 * Adding a pane to a root that isn't a node. Must create and
		 * insert a new root.
		 */
		lcparent = layout_replace_with_node(w, lc, LAYOUT_TOPBOTTOM);
	}

	lcnew = layout_create_cell(lcparent);
	TAILQ_INSERT_AFTER(&lcparent->cells, lc, lcnew, entry);
	lcnew->flags |= LAYOUT_CELL_FLOATING;
	layout_set_size(lcnew, lg->sx, lg->sy, lg->xoff, lg->yoff);

	return (lcnew);
}

/* Remove a pane from the tree without reconciling pane sizes. */
void
layout_remove_pane_cell(struct window_pane *wp)
{
	struct window	*w = wp->window;

	if (wp->layout_cell == NULL)
		return;

	/* Remove the cell. */
	layout_destroy_cell(w, wp->layout_cell, &w->layout_root);
	wp->layout_cell = NULL;
}

/* Remove a pane's cell and publish the resulting layout. */
void
layout_close_pane(struct window_pane *wp)
{
	struct window	*w = wp->window;

	if (wp->layout_cell == NULL)
		return;
	layout_remove_pane_cell(wp);

	/* Fix pane offsets and sizes. */
	if (w->layout_root != NULL) {
		layout_fix_offsets(w);
		layout_fix_panes(w, NULL);
	}
	events_fire_window("window-layout-changed", w);
}

/* Minimum cell size when spreading; top to bottom counts status lines. */
static u_int
layout_spread_minimum(struct window *w, struct layout_cell *lc,
    enum layout_type type)
{
	if (window_border_type_is_separate(w))
		return (layout_cell_tree_minimum(w, lc, w->layout_root, type));
	if (type == LAYOUT_LEFTRIGHT)
		return (PANE_MINIMUM);
	return (layout_pane_minimum_size(w, lc, w->layout_root, type));
}

/* Spread out cells inside a parent cell. */
int
layout_spread_cell(struct window *w, struct layout_cell *parent)
{
	struct layout_cell	*lc;
	u_int			 number, size, this, remainder, total_min, min;
	u_int			 available, extra;
	int			 change, changed;
	enum layout_type	 type = parent->type;

	number = 0;
	TAILQ_FOREACH (lc, &parent->cells, entry) {
		if (layout_cell_is_tiled(lc) || layout_cell_has_tiled_child(lc))
			number++;
	}
	if (number <= 1)
		return (0);

	if (type == LAYOUT_LEFTRIGHT)
		size = parent->g.sx;
	else if (type == LAYOUT_TOPBOTTOM)
		size = parent->g.sy;
	else
		return (0);
	if (size < number - 1)
		return (0);

	/*
	 * Keep every cell at its minimum size, then share leftover space
	 * evenly.
	 */
	available = size - (number - 1);
	total_min = 0;
	TAILQ_FOREACH (lc, &parent->cells, entry) {
		if (!layout_cell_is_tiled(lc) &&
		    !layout_cell_has_tiled_child(lc))
			continue;
		total_min += layout_spread_minimum(w, lc, type);
	}
	if (available < total_min)
		return (0);
	extra = available - total_min;
	remainder = extra % number;
	extra = extra / number;

	changed = 0;
	TAILQ_FOREACH (lc, &parent->cells, entry) {
		if (!layout_cell_is_tiled(lc) &&
		    !layout_cell_has_tiled_child(lc))
			continue;
		min = layout_spread_minimum(w, lc, type);
		this = min + extra;
		if (remainder > 0) {
			this++;
			remainder--;
		}
		if (type == LAYOUT_LEFTRIGHT)
			change = this - (int)lc->g.sx;
		else
			change = this - (int)lc->g.sy;
		if (change != 0) {
			layout_resize_adjust(w, lc, type, change);
			changed = 1;
		}
	}
	return (changed);
}

/* Spread out cells evenly. */
void
layout_spread_out(struct window_pane *wp)
{
	struct layout_cell	*parent;
	struct window		*w = wp->window;

	parent = wp->layout_cell->parent;
	if (parent == NULL)
		return;

	do {
		if (layout_spread_cell(w, parent)) {
			layout_fix_offsets(w);
			layout_fix_panes(w, NULL);
			break;
		}
	} while ((parent = parent->parent) != NULL);
}

/* Get a new tiled cell. */
struct layout_cell *
layout_get_tiled_cell(struct cmdq_item *item, struct args *args,
    struct window *w, struct window_pane *wp, int flags, char **cause)
{
	struct layout_cell	*lc, *target;
	struct layout_geometry	 g;
	enum layout_type	 type = LAYOUT_TOPBOTTOM;
	u_int			 curval;
	int			 size = -1;
	char			*error = NULL;

	target = layout_find_pane_cell(w->layout_root, wp);
	if (!layout_cell_is_tiled(target)) {
		*cause = xstrdup("can't split a floating pane");
		return (NULL);
	}

	if (flags & SPAWN_HORIZONTAL)
		type = LAYOUT_LEFTRIGHT;

	if (args_has(args, 'l') || args_has(args, 'p')) {
		if (flags & SPAWN_FULLSIZE) {
			if (type == LAYOUT_TOPBOTTOM)
				curval = w->sy;
			else
				curval = w->sx;
		} else if (w == wp->window && window_pane_is_visible(wp)) {
			if (type == LAYOUT_TOPBOTTOM)
				curval = wp->sy;
			else
				curval = wp->sx;
		} else {
			layout_pane_geometry(w, wp, target, 0, 0, &g);
			if (type == LAYOUT_TOPBOTTOM)
				curval = g.sy;
			else
				curval = g.sx;
		}
	}

	if (args_has(args, 'l')) {
		size = args_percentage_and_expand(args, 'l', 0, INT_MAX, curval,
		    item, &error);
	} else if (args_has(args, 'p')) {
		size = args_strtonum_and_expand(args, 'p', 0, 100, item,
		    &error);
		if (error == NULL)
			size = curval * size / 100;
	}
	if (error != NULL) {
		xasprintf(cause, "invalid tiled geometry %s", error);
		free(error);
		return (NULL);
	}

	if (flags & SPAWN_FULLSIZE)
		target = w->layout_root;
	lc = layout_split_pane(w, target, wp, type, size, flags);
	if (lc == NULL)
		*cause = xstrdup("no space for a new pane");

	return (lc);
}

struct layout_cell *
layout_get_floating_cell(struct cmdq_item *item, struct args *args,
    enum pane_lines lines, struct window *w, struct window_pane *wp, int flags,
    char **cause)
{
	struct layout_cell	*lcnew, *lc;
	struct layout_geometry	 fg;

	layout_geometry_init(&fg);
	if (flags & SPAWN_SPLIT) {
		lc = layout_find_pane_cell(w->layout_root, wp);
		if (layout_split_floating_cell(lc, w, &fg, lines, flags, cause)
		    != 0)
			return (NULL);
	} else {
		if (layout_floating_args_parse(item, args, lines, w, &fg, cause)
		    != 0)
			return (NULL);
	}

	lcnew = layout_floating_pane(w, wp, &fg);
	return (lcnew);
}

int
layout_floating_args_parse(struct cmdq_item *item, struct args *args,
    enum pane_lines lines, struct window *w, struct layout_geometry *lg,
    char **cause)
{
	int	 sx, sy, ox, oy, pad;
	char	*error = NULL;

	sx = lg->sx == UINT_MAX ? w->sx / 2 : lg->sx;
	sy = lg->sy == UINT_MAX ? w->sy / 4 : lg->sy;
	ox = lg->xoff;
	oy = lg->yoff;

	if (args_has(args, 'x')) {
		sx = args_percentage_and_expand(args, 'x', 0, PANE_MAXIMUM,
		    w->sx, item, &error);
		if (error != NULL) {
			xasprintf(cause, "position %s", error);
			free(error);
			return (-1);
		}
		if (lines != PANE_LINES_NONE)
			sx -= 2;
	}
	if (args_has(args, 'y')) {
		sy = args_percentage_and_expand(args, 'y', 0, PANE_MAXIMUM,
		    w->sy, item, &error);
		if (error != NULL) {
			xasprintf(cause, "position %s", error);
			free(error);
			return (-1);
		}
		if (lines != PANE_LINES_NONE)
			sy -= 2;
	}
	if (args_has(args, 'X')) {
		ox = args_percentage_and_expand(args, 'X', -sx, w->sx,
		    w->sx, item, &error);
		if (error != NULL) {
			xasprintf(cause, "position %s", error);
			free(error);
			return (-1);
		}
	}
	if (args_has(args, 'Y')) {
		oy = args_percentage_and_expand(args, 'Y', -sy, w->sy,
		    w->sy, item, &error);
		if (error != NULL) {
			xasprintf(cause, "position %s", error);
			free(error);
			return (-1);
		}
	}

	if (!window_has_floating_panes(w)) {
		w->last_new_pane_x = 0;
		w->last_new_pane_y = 0;
	}
	if (ox == INT_MAX) {
		if (w->last_new_pane_x == 0)
			ox = 4;
		else {
			if (lines != PANE_LINES_NONE)
				pad = 1;
			else
				pad = 0;
			ox = w->last_new_pane_x + 4;
			if (ox + sx + pad > (int)w->sx)
				ox = 4;
		}
		w->last_new_pane_x = ox;
	} else if (args_has(args, 'X'))
		if (lines != PANE_LINES_NONE)
			ox += 1;
	if (oy == INT_MAX) {
		if (w->last_new_pane_y == 0)
			oy = 2;
		else {
			if (lines != PANE_LINES_NONE)
				pad = 1;
			else
				pad = 0;
			oy = w->last_new_pane_y + 2;
			if (oy + sy + pad > (int)w->sy)
				oy = 2;
		}
		w->last_new_pane_y = oy;
	} else if (args_has(args, 'Y'))
		if (lines != PANE_LINES_NONE)
			oy += 1;

	if (sx < PANE_MINIMUM || sx > PANE_MAXIMUM) {
		*cause = xstrdup("invalid width");
		return (-1);
	}
	if (sy < PANE_MINIMUM || sy > PANE_MAXIMUM) {
		*cause = xstrdup("invalid height");
		return (-1);
	}

	lg->sx = sx;
	lg->sy = sy;
	lg->xoff = ox;
	lg->yoff = oy;
	return (0);
}

/* Split a floating cell within the window margins. */
int
layout_split_floating_cell(struct layout_cell *lc, struct window *w,
    struct layout_geometry *out, enum pane_lines lines, int flags,
    char **cause)
{
	int	osx, osy, oxoff, oyoff, size, newsize, space;
	int	border = lines != PANE_LINES_NONE, gap = 2 * border;
	int	left = 3 + border, right = (int)w->sx - 3 - border;
	int	top = 1 + border, bottom = (int)w->sy - 1 - border;
	int	horizontal = flags & SPAWN_HORIZONTAL;
	int	before = flags & SPAWN_BEFORE;

	/* Fit the target inside the window margins. */
	osx = lc->g.sx;
	osy = lc->g.sy;
	if (osx > right - left)
		osx = right - left;
	if (osy > bottom - top)
		osy = bottom - top;
	if (osx < PANE_MINIMUM || osy < PANE_MINIMUM)
		goto no_space;
	oxoff = lc->g.xoff;
	oyoff = lc->g.yoff;
	if (oxoff < left)
		oxoff = left;
	if (oxoff > right - osx)
		oxoff = right - osx;
	if (oyoff < top)
		oyoff = top;
	if (oyoff > bottom - osy)
		oyoff = bottom - osy;

	/* Measure from the far edge of the target to the window margin. */
	if (horizontal) {
		size = osx;
		if (before)
			space = oxoff + size - left - gap;
		else
			space = right - oxoff - gap;
	} else {
		size = osy;
		if (before)
			space = oyoff + size - top - gap;
		else
			space = bottom - oyoff - gap;
	}
	if (space < 2 * PANE_MINIMUM)
		goto no_space;

	/* Share limited space, giving any odd remainder to the first pane. */
	if (space < 2 * size) {
		size = space / 2;
		if (!before)
			size += space % 2;
		newsize = space - size;
	} else if (flags & SPAWN_FULLSIZE)
		newsize = space - size;
	else
		newsize = size;

	/* Place the new pane alongside the target. */
	if (horizontal) {
		if (before)
			oxoff += osx - size;
		osx = size;
		out->sx = newsize;
		if (before)
			out->xoff = oxoff - gap - newsize;
		else
			out->xoff = oxoff + osx + gap;
		if (flags & SPAWN_FULLSIZE) {
			out->yoff = top;
			out->sy = bottom - top;
		} else {
			out->yoff = oyoff;
			out->sy = osy;
		}
	} else {
		if (before)
			oyoff += osy - size;
		osy = size;
		out->sy = newsize;
		if (before)
			out->yoff = oyoff - gap - newsize;
		else
			out->yoff = oyoff + osy + gap;
		if (flags & SPAWN_FULLSIZE) {
			out->xoff = left;
			out->sx = right - left;
		} else {
			out->xoff = oxoff;
			out->sx = osx;
		}
	}

	layout_set_size(lc, osx, osy, oxoff, oyoff);
	return (0);

no_space:
	*cause = xstrdup("no space for a new pane");
	return (-1);
}

/* Save the cell's tiled size and give its space to the nearest neighbour. */
void
layout_remove_tiled_cell(struct window *w, struct layout_cell *lc)
{
	struct layout_cell	*neighbour, *parent = lc->parent;
	enum layout_type	 type;
	u_int			 generation = lc->generation;
	int			 change;

	if (lc->flags & LAYOUT_CELL_FLOATING)
		return;
	memcpy(&lc->saved.g, &lc->g, sizeof lc->saved.g);
	if (parent != NULL)
		lc->saved.previous = parent->generation;
	neighbour = layout_cell_get_neighbour(lc);
	if (neighbour == NULL) {
		if (parent != NULL)
			layout_remove_tiled_cell(w, parent);
	} else {
		type = parent->type;
		if (type == LAYOUT_TOPBOTTOM)
			change = lc->g.sy + 1;
		else
			change = lc->g.sx + 1;
		layout_resize_adjust(w, neighbour, type, change);
	}
	if (parent != NULL) {
		layout_set_size(lc, 0, 0, 0, 0);
		lc->generation = generation;
		lc->saved.generation = parent->generation;
	}
}

/* Grow a tiled cell, borrowing from siblings before enlarging the window. */
static void
layout_grow_cell(struct window *w, struct layout_cell *lc,
    enum layout_type type, u_int needed)
{
	struct layout_cell	*parent = lc->parent;
	u_int			 before, after;
	int			 change;

	while (needed != 0) {
		if (parent == NULL) {
			layout_resize_adjust(w, lc, type, needed);
			window_resize(w, lc->g.sx, lc->g.sy, -1, -1);
			break;
		}
		if (parent->type == type) {
			change = layout_resize_pane_grow(w, lc, type,
			    needed, 1);
			if (change != 0) {
				needed -= change;
				continue;
			}
		}
		before = layout_get_cell_size(lc, type);
		layout_grow_cell(w, parent, type, needed);
		after = layout_get_cell_size(lc, type);
		needed -= after - before;
	}
}

/* Restore a tiled cell, or split its neighbour if the layout changed. */
static void
layout_restore_tiled_cell(struct window *w, struct layout_cell *lc)
{
	struct layout_cell	*neighbour, *parent = lc->parent, *tiled;
	struct layout_geometry	*saved = &lc->saved.g;
	enum layout_type	 type;
	u_int			 size, available, other, old, minimum;
	u_int			 generation = lc->generation;
	int			 changed = 0;

	if (parent == NULL) {
		lc->flags &= ~LAYOUT_CELL_FLOATING;
		layout_set_size(lc, w->sx, w->sy, 0, 0);
		saved->sx = UINT_MAX;
		return;
	}
	type = parent->type;
	if (saved->sx == UINT_MAX || lc->saved.generation != parent->generation)
		changed = 1;
	neighbour = layout_cell_get_neighbour(lc);
	if (neighbour == NULL) {
		layout_restore_tiled_cell(w, parent);
		layout_set_size(lc, parent->g.sx, parent->g.sy, 0, 0);
	} else {
		tiled = layout_cell_get_first_tiled(neighbour);
		while (!window_border_type_is_separate(w) &&
		    !layout_split_check_space(w, tiled->wp, neighbour, type))
			layout_grow_cell(w, neighbour, type, 1);
		if (type == LAYOUT_LEFTRIGHT)
			size = saved->sx;
		else
			size = saved->sy;
		minimum = layout_pane_minimum_size(w, lc, w->layout_root, type);
		available = layout_resize_check(w, neighbour, type);
		if (window_border_type_is_separate(w)) {
			/* Fit both panes with their borders and scrollbars. */
			old = layout_get_cell_size(neighbour, type);
			if (changed)
				size = old / 2;
			if (size < available)
				available = size + 1;
			layout_resize_adjust(w, neighbour, type,
			    -(int)available);
		} else if (changed || size < minimum || size >= available) {
			layout_split_sizes(w, neighbour, -1, 0, type, &size,
			    &other, &old);
			layout_resize_set_size(w, neighbour, type, other);
			changed = 1;
		} else {
			layout_resize_adjust(w, neighbour, type,
			    -(int)(size + 1));
		}
		if (type == LAYOUT_LEFTRIGHT)
			layout_set_size(lc, size, parent->g.sy, 0, 0);
		else
			layout_set_size(lc, parent->g.sx, size, 0, 0);
	}
	lc->flags &= ~LAYOUT_CELL_FLOATING;

	if (changed)
		parent->generation++;
	else {
		if ((lc->type == LAYOUT_LEFTRIGHT && lc->g.sx == saved->sx) ||
		    (lc->type == LAYOUT_TOPBOTTOM && lc->g.sy == saved->sy))
			lc->generation = generation;
		parent->generation = lc->saved.previous;
	}
	saved->sx = UINT_MAX;
}

/* Restore the tiled cell and grow the window if separate borders need room. */
void
layout_insert_tiled_cell(struct window *w, struct layout_cell *lc)
{
	struct layout_cell	*root;

	layout_restore_tiled_cell(w, lc);
	if (window_border_type_is_separate(w)) {
		root = layout_fit(w, NULL);
		if (root->g.sx > w->sx || root->g.sy > w->sy)
			window_resize(w, root->g.sx, root->g.sy, -1, -1);
	}
}

/* Copy layout cells for a preview without changing their panes. */
static struct layout_cell *
layout_copy_cells(struct layout_cell *lc, struct layout_cell *parent)
{
	struct layout_cell	*copy, *child, *new;

	copy = layout_create_cell(parent);
	copy->type = lc->type;
	copy->flags = lc->flags;
	copy->wp = lc->wp;
	copy->generation = lc->generation;
	copy->zoom_order = lc->zoom_order;
	memcpy(&copy->g, &lc->g, sizeof copy->g);
	memcpy(&copy->fg, &lc->fg, sizeof copy->fg);
	memcpy(&copy->saved, &lc->saved, sizeof copy->saved);
	TAILQ_FOREACH(child, &lc->cells, entry) {
		new = layout_copy_cells(child, copy);
		TAILQ_INSERT_TAIL(&copy->cells, new, entry);
	}
	return (copy);
}

/* Use a pane's own cell for the live tree or find it in a layout copy. */
struct layout_cell *
layout_find_pane_cell(struct layout_cell *lc, struct window_pane *wp)
{
	struct layout_cell	*child, *found;

	if (lc == wp->window->layout_root)
		return (wp->layout_cell);
	if (lc->wp == wp)
		return (lc);
	TAILQ_FOREACH(child, &lc->cells, entry) {
		found = layout_find_pane_cell(child, wp);
		if (found != NULL)
			return (found);
	}
	return (NULL);
}

/* Sort tiled panes by the order they were zoomed, most recent first. */
static int
layout_zoom_order_cmp(const void *a, const void *b)
{
	struct layout_cell *const *la = a, *const *lb = b;

	if ((*la)->zoom_order > (*lb)->zoom_order)
		return (-1);
	if ((*la)->zoom_order < (*lb)->zoom_order)
		return (1);
	return (0);
}

/* Collect the zoomed cells that must return to the tiled layout. */
struct layout_cell **
layout_zoomed_tiled_cells(struct window *w, u_int *n)
{
	struct window_pane	*wp;
	struct layout_cell	*lc, **cells = NULL;

	*n = 0;
	TAILQ_FOREACH(wp, &w->panes, entry) {
		lc = wp->layout_cell;
		if (lc == NULL || (~lc->flags & LAYOUT_CELL_ZOOMEDTILED))
			continue;
		if (cells == NULL) {
			cells = xcalloc(window_count_panes(w, 1),
			    sizeof *cells);
		}
		cells[(*n)++] = lc;
	}
	if (*n > 1)
		qsort(cells, *n, sizeof *cells, layout_zoom_order_cmp);
	return (cells);
}

/*
 * Restore panes zoomed after the target, then restore the target itself.
 * Remove the later panes again in their original zoom order.
 */
void
layout_unzoom_tiled_pane(struct window *w, struct layout_cell *target)
{
	struct layout_cell	**cells, *lc;
	u_int			  order = target->zoom_order, i, n;

	cells = layout_zoomed_tiled_cells(target->wp->window, &n);
	for (i = 0; i < n && cells[i]->zoom_order > order; i++) {
		lc = layout_find_pane_cell(w->layout_root, cells[i]->wp);
		if (lc->flags & LAYOUT_CELL_ZOOMEDTILED)
			layout_insert_tiled_cell(w, lc);
	}
	target->flags &= ~LAYOUT_CELL_ZOOMEDTILED;
	target->zoom_order = 0;
	layout_insert_tiled_cell(w, target);
	while (i != 0) {
		lc = layout_find_pane_cell(w->layout_root, cells[--i]->wp);
		if (~lc->flags & LAYOUT_CELL_ZOOMEDTILED)
			continue;
		layout_fix_offsets(w);
		layout_remove_tiled_cell(w, lc);
		lc->flags |= LAYOUT_CELL_FLOATING;
		layout_set_size(lc, w->sx, w->sy, 0, 0);
	}
	free(cells);
}

/* Build a copy of the unzoomed layout without resizing any panes. */
struct layout_cell *
layout_unzoomed_copy(struct window *w)
{
	struct window		 preview;
	struct window_pane	*wp;
	struct layout_cell	*lc, **cells;
	u_int			 i, n;

	memcpy(&preview, w, sizeof preview);
	preview.menu = NULL;
	preview.layout_root = layout_copy_cells(w->layout_root, NULL);
	cells = layout_zoomed_tiled_cells(w, &n);
	for (i = 0; i < n; i++) {
		lc = layout_find_pane_cell(preview.layout_root, cells[i]->wp);
		layout_insert_tiled_cell(&preview, lc);
		lc->flags &= ~LAYOUT_CELL_ZOOMEDTILED;
	}
	free(cells);
	TAILQ_FOREACH(wp, &w->panes, entry) {
		if ((~wp->flags & PANE_ZOOMED) ||
		    (wp->layout_cell->flags & LAYOUT_CELL_ZOOMEDTILED)) {
			continue;
		}
		lc = layout_find_pane_cell(preview.layout_root, wp);
		memcpy(&lc->g, &lc->fg, sizeof lc->g);
	}
	layout_fix_offsets(&preview);
	return (preview.layout_root);
}

/* Unzoom the panes to be split or joined in a copy of the layout. */
void
layout_edit_begin(struct layout_edit *edit, struct window *preview,
    struct window *w, struct window_pane *first, struct window_pane *second)
{
	struct window_pane	*wp;
	struct layout_cell	*lc;
	u_int			 i;

	memcpy(preview, w, sizeof *preview);
	preview->menu = NULL;
	preview->layout_root = layout_copy_cells(w->layout_root, NULL);
	if (first != NULL && first->window == w && (first->flags & PANE_ZOOMED))
		edit->unzoom[0] = first;
	if (second != NULL &&
	    second->window == w &&
	    (second->flags & PANE_ZOOMED)) {
		edit->unzoom[1] = second;
	}
	if (edit->unzoom[0] != NULL &&
	    edit->unzoom[1] != NULL &&
	    first->layout_cell->zoom_order < second->layout_cell->zoom_order) {
		edit->unzoom[0] = second;
		edit->unzoom[1] = first;
	}

	for (i = 0; i < nitems(edit->unzoom); i++) {
		wp = edit->unzoom[i];
		if (wp == NULL)
			continue;
		lc = layout_find_pane_cell(preview->layout_root, wp);
		if (lc->flags & LAYOUT_CELL_ZOOMEDTILED)
			layout_unzoom_tiled_pane(preview, lc);
		else
			memcpy(&lc->g, &lc->fg, sizeof lc->g);
	}
	layout_fix_offsets(preview);
}

/* Link an installed layout to its existing panes. */
static void
layout_edit_link(struct layout_cell *lc)
{
	struct layout_cell	*child;

	if (lc->wp != NULL)
		lc->wp->layout_cell = lc;
	TAILQ_FOREACH(child, &lc->cells, entry)
		layout_edit_link(child);
}

/* Install the proposed cells, keeping the old tree for rollback. */
void
layout_edit_apply(struct layout_edit *edit, struct window *w)
{
	edit->previous = w->layout_root;
	edit->old_sx = w->sx;
	edit->old_sy = w->sy;
	w->layout_root = edit->root;
	w->sx = edit->sx;
	w->sy = edit->sy;
	layout_edit_link(w->layout_root);
}

/* Release the previous tree, or restore it after a failed spawn. */
void
layout_edit_finish(struct layout_edit *edit, struct window *w, int success)
{
	struct window_pane	*wp;
	u_int			 i;

	if (edit->previous == NULL) {
		layout_free_cell(edit->root, 0);
		edit->root = NULL;
		return;
	}
	if (!success) {
		w->layout_root = edit->previous;
		w->sx = edit->old_sx;
		w->sy = edit->old_sy;
		layout_edit_link(w->layout_root);
		layout_free_cell(edit->root, 0);
		edit->root = edit->previous = NULL;
		return;
	}

	layout_free_cell(edit->previous, 0);
	if (w->sx != edit->old_sx || w->sy != edit->old_sy)
		window_resize(w, w->sx, w->sy, -1, -1);
	for (i = 0; i < nitems(edit->unzoom); i++) {
		wp = edit->unzoom[i];
		if (wp != NULL)
			window_unzoom_placement(wp);
	}
}
