/* $OpenBSD: screen-write.c,v 1.336 2026/12/30 16:49:47 nicm Exp $ */

/*
 * Copyright (c) 2007 Nicholas Marriott <nicholas.marriott@gmail.com>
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

static struct screen_write_citem *screen_write_collect_trim(
		    struct screen_write_ctx *, struct screen_write_citem *,
		    u_int);
static void	screen_write_collect_insert(struct screen_write_ctx *,
		    struct screen_write_citem *, u_int);
static void	screen_write_collect_redraw(struct screen_write_ctx *, u_int,
		    u_int, u_int, u_int);
static void	screen_write_collect_insert_clear(struct screen_write_ctx *,
		    u_int, u_int, u_int, u_int);
static void	screen_write_collect_clear(struct screen_write_ctx *, u_int,
		    u_int);
static void	screen_write_collect_scroll_up(struct screen_write_ctx *, u_int);
static int	screen_write_collect_scroll_lines(struct screen_write_ctx *,
		    enum screen_scroll_type, u_int, u_int);
static void	screen_write_collect_flush(struct screen_write_ctx *, int,
		    const char *);
static void	screen_write_clear_cell(struct screen_write_ctx *, u_int,
		    u_int);
static int	screen_write_combine(struct screen_write_ctx *,
		    const struct grid_cell *);
static void	screen_write_flush_pending(struct window_pane *);
static void	screen_write_start_batch(struct window_pane *);

struct screen_write_citem {
	u_int				x;
	int				wrapped;

	enum { TEXT, CLEAR, REDRAW }	type;
	u_int				used;
	u_int				bg;

	struct grid_cell		gc;

	TAILQ_ENTRY(screen_write_citem) entry;
};
TAILQ_HEAD(screen_write_citems, screen_write_citem);
struct screen_write_cline {
	char				*data;
	struct screen_write_citems	 items;
};
struct screen_write_citems screen_write_citem_freelist =
    TAILQ_HEAD_INITIALIZER(screen_write_citem_freelist);

static struct screen_write_citem *
screen_write_get_citem(void)
{
    struct screen_write_citem	*ci;

    ci = TAILQ_FIRST(&screen_write_citem_freelist);
    if (ci != NULL) {
	    TAILQ_REMOVE(&screen_write_citem_freelist, ci, entry);
	    memset(ci, 0, sizeof *ci);
	    return (ci);
    }
    return (xcalloc(1, sizeof *ci));
}

static void
screen_write_free_citem(struct screen_write_citem *ci)
{
	TAILQ_INSERT_TAIL(&screen_write_citem_freelist, ci, entry);
}

static void
screen_write_offset_timer(__unused int fd, __unused short events, void *data)
{
	struct window	*w = data;

	tty_update_window_offset(w);
}

/* Set cursor position. */
static void
screen_write_set_cursor(struct screen_write_ctx *ctx, int cx, int cy)
{
	struct window_pane	*wp = ctx->wp;
	struct window		*w;
	struct screen		*s = ctx->s;
	struct timeval		 tv = { .tv_usec = 10000 };

	if (cx != -1 && (u_int)cx == s->cx && cy != -1 && (u_int)cy == s->cy)
		return;

	if (cx != -1) {
		if ((u_int)cx > screen_size_x(s)) /* allow last column */
			cx = screen_size_x(s) - 1;
		s->cx = cx;
	}
	if (cy != -1) {
		if ((u_int)cy > screen_size_y(s) - 1)
			cy = screen_size_y(s) - 1;
		s->cy = cy;
	}

	if (wp == NULL || (ctx->flags & SCREEN_WRITE_CHECKED_OFFSET))
		return;
	ctx->flags |= SCREEN_WRITE_CHECKED_OFFSET;
	w = wp->window;

	if (!event_initialized(&w->offset_timer))
		evtimer_set(&w->offset_timer, screen_write_offset_timer, w);
	if (!evtimer_pending(&w->offset_timer, NULL))
		evtimer_add(&w->offset_timer, &tv);
}

/* Redraw lines. */
static void
screen_write_redraw_cb(const struct tty_ctx *ttyctx, u_int py, u_int ny)
{
	struct window_pane	*wp = ttyctx->arg;
	int			 x0, y0, x1, y1;

	if (wp == NULL)
		return;

	x0 = wp->xoff;
	y0 = wp->yoff + (int)py;
	x1 = x0 + (int)wp->sx;
	y1 = y0 + (int)ny;
	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > x0 && y1 > y0)
		redraw_damage_window(wp->window, x0, y0, x1 - x0, y1 - y0);
}

/* Update context for client. */
static int
screen_write_set_client_cb(struct tty_ctx *ttyctx, struct client *c)
{
	struct window_pane	*wp = ttyctx->arg;

	if (ttyctx->flags & TTY_CTX_INVISIBLE_PANES) {
		if (session_has(c->session, wp->window))
			return (1);
		return (0);
	}

	if (c->session->curw->window != wp->window)
		return (0);
	if (!window_pane_is_visible(wp))
		return (0);

	if (wp->flags & (PANE_REDRAW|PANE_DROP))
		return (-1);
	if (c->flags & CLIENT_REDRAWWINDOW) {
		/*
		 * Redraw is already deferred to redraw the window - redraw this
		 * one also when that happens.
		 */
		log_debug("%s: adding %%%u to deferred redraw", __func__,
		    wp->id);
		wp->flags |= (PANE_REDRAW|PANE_REDRAWSCROLLBAR);
		return (-1);
	}

	if (tty_window_offset(&c->tty, &ttyctx->wox, &ttyctx->woy, &ttyctx->wsx,
	    &ttyctx->wsy))
		ttyctx->flags |= TTY_CTX_WINDOW_BIGGER;
	else
		ttyctx->flags &= ~TTY_CTX_WINDOW_BIGGER;

	ttyctx->xoff = ttyctx->rxoff = wp->xoff;
	ttyctx->yoff = ttyctx->ryoff = wp->yoff;

	if (status_at_line(c) == 0)
		ttyctx->yoff += status_line_size(c);
	if (status_side_at_column(c) == 0)
		ttyctx->xoff += status_side_size(c);

	return (1);
}

/* Return 1 if a menu or floating pane overlaps this pane. */
static int
screen_write_pane_is_obscured(struct screen_write_ctx *ctx)
{
	struct window_pane	*wp = ctx->wp;
	struct menu_data	*md;

	if (ctx->wp == NULL)
		return (0);
	if (ctx->flags & SCREEN_WRITE_CHECKED_IF_OBSCURED) {
		if (ctx->flags & SCREEN_WRITE_OBSCURED)
			return (1);
		return (0);
	}
	ctx->flags |= SCREEN_WRITE_CHECKED_IF_OBSCURED;

	md = wp->window->menu;
	if (md != NULL &&
	    (int)menu_x(md) < wp->xoff + (int)wp->sx &&
	    (int)(menu_x(md) + menu_width(md)) > wp->xoff &&
	    (int)menu_y(md) < wp->yoff + (int)wp->sy &&
	    (int)(menu_y(md) + menu_height(md)) > wp->yoff) {
		ctx->flags |= SCREEN_WRITE_OBSCURED;
		return (1);
	}

	if (ctx->wp->xoff < 0 ||
	    ctx->wp->yoff < 0 ||
	    ctx->wp->xoff + ctx->wp->sx > ctx->wp->window->sx ||
	    ctx->wp->yoff + ctx->wp->sy > ctx->wp->window->sy) {
		ctx->flags |= SCREEN_WRITE_OBSCURED;
		return (1);
	}

	while ((wp = TAILQ_PREV(wp, window_panes, zentry)) != NULL) {
		if (window_pane_floating_overlaps(wp, ctx->wp)) {
			ctx->flags |= SCREEN_WRITE_OBSCURED;
			return (1);
		}
	}
	return (0);
}

/* Can batching be used? */
static int
screen_write_can_batch(struct window_pane *wp)
{
#ifdef ENABLE_IMAGES
	struct window	*w = wp->window;
	struct grid	*gd = wp->base.grid;

	if (gd->images && (w->damage_count != 0 || image_grid_has_images(gd)))
		return (0);
#endif
	if (SCREEN_IS_ALTERNATE(&wp->base) && (wp->flags & PANE_SYNCSEEN))
		return (0);
	return (1);
}

/* Keep pending output until end of synchronized update or batch. */
static int
screen_write_keep_pending(struct screen_write_ctx *ctx)
{
	if (ctx->s->mode & MODE_SYNC)
		return (1);
	if (ctx->wp != NULL &&
	    (ctx->flags & SCREEN_WRITE_INPUT) &&
	    screen_write_can_batch(ctx->wp))
		return (1);
	return (0);
}

/* Should we draw these cells? */
static int
screen_write_should_draw_cells(struct screen_write_ctx *ctx, u_int px,
    u_int py, u_int nx, u_int ny)
{
	struct window_pane	*wp = ctx->wp;

	if (wp != NULL && (wp->flags & (PANE_REDRAW|PANE_DROP)))
		return (0);
	if (screen_write_keep_pending(ctx)) {
		if (wp != NULL)
			screen_write_collect_redraw(ctx, px, py, nx, ny);
		return (0);
	}
	return (1);
}

/* Should we draw these lines? */
static int
screen_write_should_draw_lines(struct screen_write_ctx *ctx, u_int y, u_int ny)
{
	u_int	sx = screen_size_x(ctx->s);

	return (screen_write_should_draw_cells(ctx, 0, y, sx, ny));
}

/* Should we draw this line to the TTY? */
static int
screen_write_should_draw_line(struct screen_write_ctx *ctx, u_int y)
{
	return (screen_write_should_draw_lines(ctx, y, 1));
}

/* Set up context for TTY command. */
static void
screen_write_initctx(struct screen_write_ctx *ctx, struct tty_ctx *ttyctx,
    int is_sync, int check_obscured)
{
	struct screen		*s = ctx->s;
	struct colour_palette	*palette = NULL;

	memset(ttyctx, 0, sizeof *ttyctx);

	ttyctx->s = s;
	ttyctx->sx = screen_size_x(s);
	ttyctx->sy = screen_size_y(s);

	ttyctx->ocx = s->cx;
	ttyctx->ocy = s->cy;
	ttyctx->orlower = s->rlower;
	ttyctx->orupper = s->rupper;

	if (check_obscured && screen_write_pane_is_obscured(ctx))
		ttyctx->flags |= TTY_CTX_PANE_OBSCURED;

	memcpy(&ttyctx->defaults, &grid_default_cell, sizeof ttyctx->defaults);
	ttyctx->style_ctx.defaults = &ttyctx->defaults;
	ttyctx->style_ctx.hyperlinks = ctx->s->hyperlinks;

	if (ctx->init_ctx_cb != NULL) {
		ctx->init_ctx_cb(ctx, ttyctx);
		if (ttyctx->style_ctx.palette != NULL) {
			palette = ttyctx->style_ctx.palette;
			if (ttyctx->defaults.fg == 8)
				ttyctx->defaults.fg = palette->fg;
			if (ttyctx->defaults.bg == 8)
				ttyctx->defaults.bg = palette->bg;
		}
	} else {
		ttyctx->redraw_cb = screen_write_redraw_cb;
		if (ctx->wp != NULL) {
			tty_default_colours(&ttyctx->defaults, ctx->wp,
			    &ttyctx->style_ctx.dim);
			window_pane_flash_cell(ctx->wp, PANE_FLASH_INSIDE,
			    &ttyctx->defaults);
			ttyctx->style_ctx.palette = &ctx->wp->palette;
			ttyctx->set_client_cb = screen_write_set_client_cb;
			ttyctx->arg = ctx->wp;
		}
	}

	if (~ctx->flags & SCREEN_WRITE_SYNC) {
		/*
		 * For the active pane showing its base screen, only use
		 * synchronized updates if requested (commands that move the
		 * cursor); for other panes or a pane in a mode, always use it,
		 * since the cursor will have to move.
		 */
		if (ctx->wp != NULL && (ctx->wp != ctx->wp->window->active ||
		    ctx->wp->screen != &ctx->wp->base))
			ttyctx->flags |= TTY_CTX_SYNC;
		else if (is_sync)
			ttyctx->flags |= TTY_CTX_SYNC;
		tty_write(tty_cmd_syncstart, ttyctx);
		ctx->flags |= SCREEN_WRITE_SYNC;
	}
}

/* Mark lines as possibly having collected items. */
static void
screen_write_mark_lines(struct screen *s, u_int start, u_int end)
{
	if (s->write_start == s->write_end) {
		s->write_start = start;
		s->write_end = end;
	} else {
		if (start < s->write_start)
			s->write_start = start;
		if (end > s->write_end)
			s->write_end = end;
	}
}

/* Make write list. */
void
screen_write_make_list(struct screen *s)
{
	u_int	y;

	s->write_start = s->write_end = s->scroll_lines = 0;
	s->write_lines = xcalloc(screen_size_y(s), sizeof *s->write_lines);
	s->write_list = xcalloc(screen_size_y(s), sizeof *s->write_list);
	for (y = 0; y < screen_size_y(s); y++) {
		s->write_list[y] = &s->write_lines[y];
		TAILQ_INIT(&s->write_list[y]->items);
	}
}

/* Free write list. */
void
screen_write_free_list(struct screen *s)
{
	struct screen_write_cline	*cl;
	struct screen_write_citem	*ci, *ci1;
	u_int				 y;

	for (y = 0; y < screen_size_y(s); y++) {
		cl = s->write_list[y];
		TAILQ_FOREACH_SAFE(ci, &cl->items, entry, ci1) {
			TAILQ_REMOVE(&cl->items, ci, entry);
			screen_write_free_citem(ci);
		}
		free(cl->data);
	}
	free(s->write_list);
	free(s->write_lines);
}

/* Set up for writing. */
static void
screen_write_init(struct screen_write_ctx *ctx, struct screen *s)
{
	memset(ctx, 0, sizeof *ctx);

	ctx->s = s;

	if (ctx->s->write_list == NULL)
		screen_write_make_list(ctx->s);
	ctx->item = screen_write_get_citem();

}

/* Initialize writing with a pane. */
void
screen_write_start_pane(struct screen_write_ctx *ctx, struct window_pane *wp,
    struct screen *s)
{
	if (s == NULL)
		s = wp->screen;
	screen_write_init(ctx, s);
	ctx->wp = wp;

	log_debug("%s: size %ux%u, pane %%%u (at %u,%u)", __func__,
	    screen_size_x(ctx->s), screen_size_y(ctx->s), wp->id, wp->xoff,
	    wp->yoff);
}

/* Initialize writing with a callback. */
void
screen_write_start_callback(struct screen_write_ctx *ctx, struct screen *s,
    screen_write_init_ctx_cb cb, void *arg)
{
	screen_write_init(ctx, s);

	ctx->init_ctx_cb = cb;
	ctx->arg = arg;

	log_debug("%s: size %ux%u, with callback", __func__,
	    screen_size_x(ctx->s), screen_size_y(ctx->s));
}

/* Initialize writing. */
void
screen_write_start(struct screen_write_ctx *ctx, struct screen *s)
{
	screen_write_init(ctx, s);

	log_debug("%s: size %ux%u, no pane", __func__, screen_size_x(ctx->s),
	    screen_size_y(ctx->s));
}

/* Finish writing. */
void
screen_write_stop(struct screen_write_ctx *ctx)
{
	struct window_pane	*wp = ctx->wp;

	screen_write_collect_end(ctx);
	screen_write_collect_flush(ctx, 0, __func__);
	screen_write_free_citem(ctx->item);

	if (wp == NULL ||
	    (~ctx->flags & SCREEN_WRITE_INPUT) ||
	    (ctx->s->mode & MODE_SYNC))
		return;
	if (!screen_write_can_batch(wp))
		screen_write_flush_batch(wp);
	else {
		if (!event_initialized(&wp->write_timer) ||
		    !evtimer_pending(&wp->write_timer, NULL))
			screen_write_flush_pending(wp);
		screen_write_start_batch(wp);
	}
}

/* Flush a batch. */
void
screen_write_flush_batch(struct window_pane *wp)
{
	if (event_initialized(&wp->write_timer))
		evtimer_del(&wp->write_timer);

	if (wp->screen != &wp->base)
		screen_write_clear_pending(wp);
	else if (~wp->base.mode & MODE_SYNC)
		screen_write_flush_pending(wp);
}

/* Flush batch on timer. */
static void
screen_write_batch_callback(__unused int fd, __unused short events, void *arg)
{
	struct window_pane	*wp = arg;
	struct screen		*s = &wp->base;
	int			 pending = 0;

	if (s->write_start != s->write_end || s->scroll_lines != 0)
		pending = 1;
	screen_write_flush_batch(wp);
	if (pending && (~s->mode & MODE_SYNC) && screen_write_can_batch(wp))
		screen_write_start_batch(wp);
}

/* Start batch timer. */
static void
screen_write_start_batch(struct window_pane *wp)
{
	struct timeval	 tv = { .tv_usec = 5000 };

	if (!event_initialized(&wp->write_timer))
		evtimer_set(&wp->write_timer, screen_write_batch_callback, wp);
	if (!evtimer_pending(&wp->write_timer, NULL))
		evtimer_add(&wp->write_timer, &tv);
}

/* Flush before operations which cannot be collected. */
void
screen_write_flush(struct screen_write_ctx *ctx)
{
	screen_write_collect_end(ctx);
	screen_write_collect_flush(ctx, 0, __func__);
	if (ctx->wp != NULL)
		screen_write_flush_batch(ctx->wp);
}

/* Reset screen state. */
void
screen_write_reset(struct screen_write_ctx *ctx)
{
	struct screen	*s = ctx->s;

	screen_write_flush(ctx);
	screen_reset_tabs(s);
	screen_write_scrollregion(ctx, 0, screen_size_y(s) - 1);

	s->mode = MODE_CURSOR|MODE_WRAP;

	if (options_get_number(global_options, "extended-keys") == 2)
		s->mode = (s->mode & ~EXTENDED_KEY_MODES)|MODE_KEYS_EXTENDED;

	screen_write_clearscreen(ctx, 8);
	screen_write_set_cursor(ctx, 0, 0);
}

/* Write character. */
void
screen_write_putc(struct screen_write_ctx *ctx, const struct grid_cell *gcp,
    u_char ch)
{
	struct grid_cell	gc;

	memcpy(&gc, gcp, sizeof gc);

	utf8_set(&gc.data, ch);
	screen_write_cell(ctx, &gc);
}

/* Calculate string length. */
size_t
screen_write_strlen(const char *fmt, ...)
{
	va_list			ap;
	char		       *msg;
	struct utf8_data	ud;
	const char	       *ptr, *end;
	u_char			ch;
	size_t			size = 0;
	enum utf8_state		more;

	va_start(ap, fmt);
	xvasprintf(&msg, fmt, ap);
	va_end(ap);

	end = msg + strlen(msg);
	ptr = msg;
	while ((ch = *ptr) != '\0') {
		if (ch > 0x7f && utf8_open(&ud, ch) == UTF8_MORE) {
			if (end - ptr < ud.size)
				break;
			ptr++;
			while ((more = utf8_append(&ud, *ptr)) == UTF8_MORE)
				ptr++;
			ptr++;

			if (more == UTF8_DONE) {
				ptr = utf8_join_cluster(&ud, ptr);
				size += ud.width;
			}
		} else {
			if (ch == '\t' || (ch > 0x1f && ch < 0x7f))
				size++;
			ptr++;
		}
	}

	free(msg);
	return (size);
}

/* Write string wrapped over lines. */
int
screen_write_text(struct screen_write_ctx *ctx, u_int cx, u_int width,
    u_int lines, int more, const struct grid_cell *gcp, const char *fmt, ...)
{
	struct screen		*s = ctx->s;
	va_list			 ap;
	char			*tmp;
	u_int			 cy = s->cy, i, end, next, idx = 0, at, left;
	struct utf8_data	*text;
	struct grid_cell	 gc;

	memcpy(&gc, gcp, sizeof gc);

	va_start(ap, fmt);
	xvasprintf(&tmp, fmt, ap);
	va_end(ap);

	text = utf8_fromcstr(tmp);
	free(tmp);

	left = (cx + width) - s->cx;
	for (;;) {
		/* Find the end of what can fit on the line. */
		at = 0;
		for (end = idx; text[end].size != 0; end++) {
			if (text[end].size == 1 && text[end].data[0] == '\n')
				break;
			if (at + text[end].width > left)
				break;
			at += text[end].width;
		}

		/*
		 * If we're on a space, that's the end. If not, walk back to
		 * try and find one.
		 */
		if (text[end].size == 0)
			next = end;
		else if (text[end].size == 1 && text[end].data[0] == '\n')
			next = end + 1;
		else if (text[end].size == 1 && text[end].data[0] == ' ')
			next = end + 1;
		else {
			for (i = end; i > idx; i--) {
				if (text[i].size == 1 && text[i].data[0] == ' ')
					break;
			}
			if (i != idx) {
				next = i + 1;
				end = i;
			} else
				next = end;
		}

		/* Print the line. */
		for (i = idx; i < end; i++) {
			utf8_copy(&gc.data, &text[i]);
			screen_write_cell(ctx, &gc);
		}

		/* If at the bottom, stop. */
		idx = next;
		if (s->cy == cy + lines - 1 || text[idx].size == 0)
			break;

		screen_write_cursormove(ctx, cx, s->cy + 1, 0);
		left = width;
	}

	/*
	 * Fail if on the last line and there is more to come or at the end, or
	 * if the text was not entirely consumed.
	 */
	if ((s->cy == cy + lines - 1 && (!more || s->cx == cx + width)) ||
	    text[idx].size != 0) {
		free(text);
		return (0);
	}
	free(text);

	/*
	 * If no more to come, move to the next line. Otherwise, leave on
	 * the same line (except if at the end).
	 */
	if (!more || s->cx == cx + width)
		screen_write_cursormove(ctx, cx, s->cy + 1, 0);
	return (1);
}

/* Write simple string (no maximum length). */
void
screen_write_puts(struct screen_write_ctx *ctx, const struct grid_cell *gcp,
    const char *fmt, ...)
{
	va_list	ap;

	va_start(ap, fmt);
	screen_write_vnputs(ctx, -1, gcp, fmt, ap);
	va_end(ap);
}

/* Write string with length limit (-1 for unlimited). */
void
screen_write_nputs(struct screen_write_ctx *ctx, ssize_t maxlen,
    const struct grid_cell *gcp, const char *fmt, ...)
{
	va_list	ap;

	va_start(ap, fmt);
	screen_write_vnputs(ctx, maxlen, gcp, fmt, ap);
	va_end(ap);
}

void
screen_write_vnputs(struct screen_write_ctx *ctx, ssize_t maxlen,
    const struct grid_cell *gcp, const char *fmt, va_list ap)
{
	struct grid_cell	gc;
	struct utf8_data       *ud = &gc.data;
	char		       *msg;
	const char	       *ptr, *end;
	u_char			ch;
	size_t			size = 0;
	enum utf8_state		more;

	memcpy(&gc, gcp, sizeof gc);
	xvasprintf(&msg, fmt, ap);

	end = msg + strlen(msg);
	ptr = msg;
	while ((ch = *ptr) != '\0') {
		if (ch > 0x7f && utf8_open(ud, ch) == UTF8_MORE) {
			if (end - ptr < ud->size)
				break;
			ptr++;
			while ((more = utf8_append(ud, *ptr)) == UTF8_MORE)
				ptr++;
			ptr++;

			if (more != UTF8_DONE)
				continue;
			ptr = utf8_join_cluster(ud, ptr);
			if (maxlen > 0 && size + ud->width > (size_t)maxlen) {
				while (size < (size_t)maxlen) {
					screen_write_putc(ctx, &gc, ' ');
					size++;
				}
				break;
			}
			size += ud->width;
			screen_write_cell(ctx, &gc);
		} else {
			if (maxlen > 0 && size + 1 > (size_t)maxlen)
				break;

			if (ch == '\001')
				gc.attr ^= GRID_ATTR_CHARSET;
			else if (ch == '\n') {
				screen_write_linefeed(ctx, 0, 8);
				screen_write_carriagereturn(ctx);
			} else if (ch == '\t' || (ch > 0x1f && ch < 0x7f)) {
				size++;
				screen_write_putc(ctx, &gc, ch);
			}
			ptr++;
		}
	}

	free(msg);
}

/* Draw a copied cell, clipping wide characters and tabs to visible columns. */
static void
screen_write_fast_copy_cell(struct tty_ctx *ttyctx, struct visible_ranges *r,
    u_int px, struct grid_cell *gc)
{
	u_int	i, width = gc->data.width, visible = 0, ocx = ttyctx->ocx;

	if (gc->flags & GRID_FLAG_PADDING)
		return;
	if (width == 0)
		width = 1;
	for (i = 0; i < width; i++)
		visible += window_position_is_visible(r, px + i);
	if (visible == 0)
		return;

	ttyctx->cell = gc;
	if (visible == width) {
		ttyctx->flags &= TTY_CTX_SYNC;
		tty_write(tty_cmd_cell, ttyctx);
	} else {
		utf8_set(&gc->data, ' ');
		gc->flags &= ~GRID_FLAG_TAB;
		for (i = 0; i < width; i++) {
			if (window_position_is_visible(r, px + i)) {
				ttyctx->ocx = ocx + i;
				ttyctx->flags &= TTY_CTX_SYNC;
				tty_write(tty_cmd_cell, ttyctx);
			}
		}
		ttyctx->ocx = ocx;
	}
}

/*
 * Copy from another screen but without the selection stuff. Assumes the target
 * region is already big enough.
 */
void
screen_write_fast_copy(struct screen_write_ctx *ctx, struct screen *src,
    u_int px, u_int py, u_int nx, u_int ny)
{
	struct screen		*s = ctx->s;
	struct window_pane	*wp = ctx->wp;
	struct tty_ctx		 ttyctx;
	struct grid		*gd = src->grid;
	struct grid_line	*gl, *sgl;
	struct grid_cell	 gc;
	u_int			 xx, yy, cx = s->cx, cy = s->cy;
	int			 xoff = 0, yoff = 0;
	struct visible_ranges	*r;

	if (nx == 0 || ny == 0)
		return;
	if (wp != NULL) {
		xoff = wp->xoff;
		yoff = wp->yoff;
	}

	for (yy = py; yy < py + ny; yy++) {
		if (yy >= gd->hsize + gd->sy)
			break;
		s->cx = cx;
		screen_write_initctx(ctx, &ttyctx, 0, 0);
		r = window_visible_ranges(wp, xoff + s->cx, s->cy + yoff, nx,
		    NULL);
		for (xx = px; xx < px + nx; xx++) {
			gl = grid_get_line(gd, yy);
			sgl = grid_get_line(s->grid, s->cy);
			if (xx >= gl->cellsize && s->cx >= sgl->cellsize)
				break;

			grid_get_cell(gd, xx, yy, &gc);
			if (xx + gc.data.width > px + nx)
				break;
#ifdef ENABLE_IMAGES
			if (ctx->flags & SCREEN_WRITE_INPUT)
				image_damage_screen(ctx, s->cx, s->cy, 1, 1);
#endif
			grid_view_set_cell(s->grid, s->cx, s->cy, &gc);

			screen_write_fast_copy_cell(&ttyctx, r, xoff + s->cx,
			    &gc);
			ttyctx.ocx++;

			s->cx++;
		}
		s->cy++;
	}

	s->cx = cx;
	s->cy = cy;
}

/* Select character set for drawing border lines. */
static void
screen_write_box_border_set(enum box_lines lines, int cell_type,
    struct grid_cell *gc)
{
	if (utf8_ambiguous_is_wide()) {
		switch (lines) {
		case BOX_LINES_DOUBLE:
		case BOX_LINES_HEAVY:
		case BOX_LINES_ROUNDED:
			lines = BOX_LINES_DEFAULT;
			break;
		default:
			break;
		}
	}

	switch (lines) {
	case BOX_LINES_NONE:
		break;
	case BOX_LINES_DOUBLE:
		gc->attr &= ~GRID_ATTR_CHARSET;
		utf8_copy(&gc->data, tty_acs_double_borders(cell_type));
		break;
	case BOX_LINES_HEAVY:
		gc->attr &= ~GRID_ATTR_CHARSET;
		utf8_copy(&gc->data, tty_acs_heavy_borders(cell_type));
		break;
	case BOX_LINES_ROUNDED:
		gc->attr &= ~GRID_ATTR_CHARSET;
		utf8_copy(&gc->data, tty_acs_rounded_borders(cell_type));
		break;
	case BOX_LINES_SIMPLE:
		gc->attr &= ~GRID_ATTR_CHARSET;
		utf8_set(&gc->data, SIMPLE_BORDERS[cell_type]);
		break;
	case BOX_LINES_PADDED:
		gc->attr &= ~GRID_ATTR_CHARSET;
		utf8_set(&gc->data, PADDED_BORDERS[cell_type]);
		break;
	case BOX_LINES_SINGLE:
	case BOX_LINES_DEFAULT:
		gc->attr |= GRID_ATTR_CHARSET;
		utf8_set(&gc->data, CELL_BORDERS[cell_type]);
		break;
	}
}

/* Draw a horizontal line on screen. */
void
screen_write_hline(struct screen_write_ctx *ctx, u_int nx, int left, int right,
   enum box_lines lines, const struct grid_cell *border_gc)
{
	struct screen		*s = ctx->s;
	struct grid_cell	 gc;
	u_int			 cx, cy, i;

	cx = s->cx;
	cy = s->cy;

	if (border_gc != NULL)
		memcpy(&gc, border_gc, sizeof gc);
	else
		memcpy(&gc, &grid_default_cell, sizeof gc);
	gc.attr |= GRID_ATTR_CHARSET;

	if (left)
		screen_write_box_border_set(lines, CELL_URD, &gc);
	else
		screen_write_box_border_set(lines, CELL_LR, &gc);
	screen_write_cell(ctx, &gc);

	screen_write_box_border_set(lines, CELL_LR, &gc);
	for (i = 1; i < nx - 1; i++)
		screen_write_cell(ctx, &gc);

	if (right)
		screen_write_box_border_set(lines, CELL_ULD, &gc);
	else
		screen_write_box_border_set(lines, CELL_LR, &gc);
	screen_write_cell(ctx, &gc);

	screen_write_set_cursor(ctx, cx, cy);
}

/* Draw a vertical line on screen. */
void
screen_write_vline(struct screen_write_ctx *ctx, u_int ny, int top, int bottom,
    const struct grid_cell *gcp)
{
	struct screen		*s = ctx->s;
	struct grid_cell	 gc;
	u_int			 cx, cy, i;

	cx = s->cx;
	cy = s->cy;

	if (gcp != NULL)
		memcpy(&gc, gcp, sizeof gc);
	else
		memcpy(&gc, &grid_default_cell, sizeof gc);
	gc.attr |= GRID_ATTR_CHARSET;

	screen_write_putc(ctx, &gc, top ? 'w' : 'x');
	for (i = 1; i < ny - 1; i++) {
		screen_write_set_cursor(ctx, cx, cy + i);
		screen_write_putc(ctx, &gc, 'x');
	}
	screen_write_set_cursor(ctx, cx, cy + ny - 1);
	screen_write_putc(ctx, &gc, bottom ? 'v' : 'x');

	screen_write_set_cursor(ctx, cx, cy);
}

/* Draw a menu on screen. */
void
screen_write_menu(struct screen_write_ctx *ctx, struct menu *menu, int choice,
    enum box_lines lines, const struct grid_cell *menu_gc,
    const struct grid_cell *border_gc, const struct grid_cell *choice_gc)
{
	struct screen		*s = ctx->s;
	struct grid_cell	 default_gc;
	const struct grid_cell	*gc = &default_gc;
	u_int			 border, cx = s->cx, cy = s->cy, i, j, width;
	const char		*name;

	memcpy(&default_gc, menu_gc, sizeof default_gc);

	if (lines == BOX_LINES_NONE) {
		border = 0;
		width = menu->item_width;
	} else {
		border = 1;
		width = menu->width;
		screen_write_box(ctx, width + 4, menu->count + 2, lines,
		    border_gc, menu->title);
	}

	for (i = 0; i < menu->count; i++) {
		name = menu->items[i].name;
		if (name == NULL) {
			screen_write_cursormove(ctx, cx, cy + border + i, 0);
			screen_write_hline(ctx, width + 2 + (2 * border), 1, 1,
			    lines, border_gc);
			continue;
		}

		if (choice >= 0 && i == (u_int)choice && *name != '-')
			gc = choice_gc;

		screen_write_cursormove(ctx, cx + border, cy + border + i, 0);
		for (j = 0; j < width + 2; j++)
			screen_write_putc(ctx, gc, ' ');

		screen_write_cursormove(ctx, cx + border + 1, cy + border + i,
		    0);
		if (*name == '-') {
			default_gc.attr |= GRID_ATTR_DIM;
			format_draw(ctx, gc, width, name + 1, NULL, 0);
			default_gc.attr &= ~GRID_ATTR_DIM;
			continue;
		}

		format_draw(ctx, gc, width, name, NULL, 0);
		gc = &default_gc;
	}

	screen_write_set_cursor(ctx, cx, cy);
}

/* Draw a box on screen. */
void
screen_write_box(struct screen_write_ctx *ctx, u_int nx, u_int ny,
    enum box_lines lines, const struct grid_cell *gcp, const char *title)
{
	struct screen		*s = ctx->s;
	struct grid_cell	 gc;
	u_int			 cx, cy, i;

	cx = s->cx;
	cy = s->cy;

	if (gcp != NULL)
		memcpy(&gc, gcp, sizeof gc);
	else
		memcpy(&gc, &grid_default_cell, sizeof gc);

	gc.attr |= GRID_ATTR_CHARSET;
	gc.flags |= GRID_FLAG_NOPALETTE;

	/* Draw top border */
	screen_write_box_border_set(lines, CELL_RD, &gc);
	screen_write_cell(ctx, &gc);
	screen_write_box_border_set(lines, CELL_LR, &gc);
	for (i = 1; i < nx - 1; i++)
		screen_write_cell(ctx, &gc);
	screen_write_box_border_set(lines, CELL_LD, &gc);
	screen_write_cell(ctx, &gc);

	/* Draw bottom border */
	screen_write_set_cursor(ctx, cx, cy + ny - 1);
	screen_write_box_border_set(lines, CELL_RU, &gc);
	screen_write_cell(ctx, &gc);
	screen_write_box_border_set(lines, CELL_LR, &gc);
	for (i = 1; i < nx - 1; i++)
		screen_write_cell(ctx, &gc);
	screen_write_box_border_set(lines, CELL_LU, &gc);
	screen_write_cell(ctx, &gc);

	/* Draw sides */
	screen_write_box_border_set(lines, CELL_UD, &gc);
	for (i = 1; i < ny - 1; i++) {
		/* left side */
		screen_write_set_cursor(ctx, cx, cy + i);
		screen_write_cell(ctx, &gc);
		/* right side */
		screen_write_set_cursor(ctx, cx + nx - 1, cy + i);
		screen_write_cell(ctx, &gc);
	}

	if (title != NULL) {
		gc.attr &= ~GRID_ATTR_CHARSET;
		screen_write_cursormove(ctx, cx + 2, cy, 0);
		format_draw(ctx, &gc, nx - 4, title, NULL, 0);
	}

	screen_write_set_cursor(ctx, cx, cy);
}

/*
 * Write a preview version of a window. Assumes target area is big enough and
 * already cleared.
 */
void
screen_write_preview(struct screen_write_ctx *ctx, struct screen *src, u_int nx,
    u_int ny)
{
	struct screen		*s = ctx->s;
	struct grid_cell	 gc;
	u_int			 cx, cy, px, py;

	cx = s->cx;
	cy = s->cy;

	/*
	 * If the cursor is on, pick the area around the cursor, otherwise use
	 * the top left.
	 */
	if (src->mode & MODE_CURSOR) {
		px = src->cx;
		if (px < nx / 3)
			px = 0;
		else
			px = px - nx / 3;
		if (px + nx > screen_size_x(src)) {
			if (nx > screen_size_x(src))
				px = 0;
			else
				px = screen_size_x(src) - nx;
		}
		py = src->cy;
		if (py < ny / 3)
			py = 0;
		else
			py = py - ny / 3;
		if (py + ny > screen_size_y(src)) {
			if (ny > screen_size_y(src))
				py = 0;
			else
				py = screen_size_y(src) - ny;
		}
	} else {
		px = 0;
		py = 0;
	}

	screen_write_fast_copy(ctx, src, px, src->grid->hsize + py, nx, ny);

	if (src->mode & MODE_CURSOR) {
		grid_view_get_cell(src->grid, src->cx, src->cy, &gc);
		gc.attr |= GRID_ATTR_REVERSE;
		screen_write_set_cursor(ctx, cx + (src->cx - px),
		    cy + (src->cy - py));
		screen_write_cell(ctx, &gc);
	}
}

/* Set a mode. */
void
screen_write_mode_set(struct screen_write_ctx *ctx, int mode)
{
	struct screen	*s = ctx->s;

	s->mode |= mode;

	log_debug("%s: %s", __func__, screen_mode_to_string(mode));
}

/* Clear a mode. */
void
screen_write_mode_clear(struct screen_write_ctx *ctx, int mode)
{
	struct screen	*s = ctx->s;

	s->mode &= ~mode;

	log_debug("%s: %s", __func__, screen_mode_to_string(mode));
}

/* Sync timeout callback. */
static void
screen_write_sync_callback(__unused int fd, __unused short events, void *arg)
{
	struct window_pane	*wp = arg;

	log_debug("%s: %%%u sync timer expired", __func__, wp->id);
	evtimer_del(&wp->sync_timer);

	if (wp->base.mode & MODE_SYNC) {
		wp->base.mode &= ~MODE_SYNC;
		screen_write_flush_pending(wp);
	}
}

/* Start sync mode. */
void
screen_write_start_sync(struct window_pane *wp)
{
	struct timeval	tv = { .tv_sec = 1, .tv_usec = 0 };

	if (wp == NULL)
		return;

	screen_write_flush_batch(wp);

	if (SCREEN_IS_ALTERNATE(&wp->base))
		wp->flags |= PANE_SYNCSEEN;
	wp->base.mode |= MODE_SYNC;

	if (!event_initialized(&wp->sync_timer))
		evtimer_set(&wp->sync_timer, screen_write_sync_callback, wp);
	evtimer_add(&wp->sync_timer, &tv);

	log_debug("%s: %%%u started sync mode", __func__, wp->id);
}

/* Stop sync mode. */
void
screen_write_stop_sync(struct window_pane *wp)
{
	if (wp == NULL || (~wp->base.mode & MODE_SYNC))
		return;

	if (event_initialized(&wp->sync_timer))
		evtimer_del(&wp->sync_timer);
	wp->base.mode &= ~MODE_SYNC;

	screen_write_flush_pending(wp);

	log_debug("%s: %%%u stopped sync mode", __func__, wp->id);
}

/* Flush pending output before clearing sync mode. */
void
screen_write_end_sync(struct screen_write_ctx *ctx)
{
	struct window_pane	*wp = ctx->wp;

	if (wp == NULL)
		return;
	if (wp->base.mode & MODE_SYNC)
		screen_write_collect_flush(ctx, 0, __func__);
	screen_write_stop_sync(wp);
}

/* Cursor up by ny. */
void
screen_write_cursorup(struct screen_write_ctx *ctx, u_int ny)
{
	struct screen	*s = ctx->s;
	u_int		 cx = s->cx, cy = s->cy;

	if (ny == 0)
		ny = 1;

	if (cy < s->rupper) {
		/* Above region. */
		if (ny > cy)
			ny = cy;
	} else {
		/* Below region. */
		if (ny > cy - s->rupper)
			ny = cy - s->rupper;
	}
	if (cx == screen_size_x(s))
		cx--;

	cy -= ny;

	screen_write_set_cursor(ctx, cx, cy);
}

/* Cursor down by ny. */
void
screen_write_cursordown(struct screen_write_ctx *ctx, u_int ny)
{
	struct screen	*s = ctx->s;
	u_int		 cx = s->cx, cy = s->cy;

	if (ny == 0)
		ny = 1;

	if (cy > s->rlower) {
		/* Below region. */
		if (ny > screen_size_y(s) - 1 - cy)
			ny = screen_size_y(s) - 1 - cy;
	} else {
		/* Above region. */
		if (ny > s->rlower - cy)
			ny = s->rlower - cy;
	}
	if (cx == screen_size_x(s))
	    cx--;
	else if (ny == 0)
		return;

	cy += ny;

	screen_write_set_cursor(ctx, cx, cy);
}

/* Cursor right by nx. */
void
screen_write_cursorright(struct screen_write_ctx *ctx, u_int nx)
{
	struct screen	*s = ctx->s;
	u_int		 cx = s->cx, cy = s->cy;

	if (nx == 0)
		nx = 1;

	if (nx > screen_size_x(s) - 1 - cx)
		nx = screen_size_x(s) - 1 - cx;
	if (nx == 0)
		return;

	cx += nx;

	screen_write_set_cursor(ctx, cx, cy);
}

/* Cursor left by nx. */
void
screen_write_cursorleft(struct screen_write_ctx *ctx, u_int nx)
{
	struct screen	*s = ctx->s;
	u_int		 cx = s->cx, cy = s->cy;

	if (nx == 0)
		nx = 1;

	if (nx > cx)
		nx = cx;
	if (nx == 0)
		return;

	cx -= nx;

	screen_write_set_cursor(ctx, cx, cy);
}

/* Backspace; cursor left unless at start of wrapped line when can move up. */
void
screen_write_backspace(struct screen_write_ctx *ctx)
{
	struct screen		*s = ctx->s;
	struct grid_line	*gl;
	u_int			 cx = s->cx, cy = s->cy;

	if (cx == 0) {
		if (cy == 0)
			return;
		gl = grid_get_line(s->grid, s->grid->hsize + cy - 1);
		if (gl->flags & GRID_LINE_WRAPPED) {
			cy--;
			cx = screen_size_x(s) - 1;
		}
	} else
		cx--;

	screen_write_set_cursor(ctx, cx, cy);
}

/* Is this cell a single ASCII character? */
static int
screen_write_cell_is_single(const struct grid_cell *gc)
{
	if (gc->data.width != 1)
		return (0);
	if (gc->data.size != 1)
		return (0);
	if (*gc->data.data < 0x20 || *gc->data.data == 0x7f)
		return (0);
	if (gc->flags & GRID_FLAG_CLEARED)
		return (0);
	if (gc->flags & GRID_FLAG_PADDING)
		return (0);
	if (gc->flags & GRID_FLAG_TAB)
		return (0);
	return (1);
}

/* Redraw visible cells on a line. */
static void
screen_write_redraw_cells(struct screen_write_ctx *ctx,
    struct tty_ctx *ttyctx, u_int px, u_int yy, u_int nx, int allow_single)
{
	struct window_pane	*wp = ctx->wp;
	struct screen		*s = ctx->s;
	struct grid_cell	 gc, ngc;
	u_int			 sx = screen_size_x(s), cx, i;
	int			 xoff = wp->xoff, yoff = wp->yoff;
	struct visible_ranges	*r;
	struct visible_range	*ri;

	r = window_visible_ranges(wp, xoff + px, yoff + yy, nx, NULL);
	for (i = 0; i < r->used; i++) {
		ri = &r->ranges[i];
		if (ri->nx == 0)
			continue;

		cx = ri->px - xoff;
		if (cx >= sx)
			continue;
		if (cx + ri->nx > sx)
			ttyctx->n = sx - cx;
		else
			ttyctx->n = ri->nx;
		if (ttyctx->n == 0)
			continue;
		ttyctx->ocx = cx;
		ttyctx->ocy = yy;

		if (ttyctx->n != 1 || !allow_single) {
			tty_write(tty_cmd_redrawline, ttyctx);
			continue;
		}

		grid_view_get_cell(s->grid, cx, yy, &gc);
		if (!screen_write_cell_is_single(&gc)) {
			tty_write(tty_cmd_redrawline, ttyctx);
			continue;
		}
		if (~gc.flags & GRID_FLAG_SELECTED)
			ttyctx->cell = &gc;
		else {
			screen_select_cell(s, &ngc, &gc);
			ttyctx->cell = &ngc;
		}
		tty_write(tty_cmd_cell, ttyctx);
	}
}

/* Redraw all visible cells on a line. */
static void
screen_write_redraw_line(struct screen_write_ctx *ctx, struct tty_ctx *ttyctx,
    u_int yy)
{
	u_int	sx = screen_size_x(ctx->s);

	screen_write_redraw_cells(ctx, ttyctx, 0, yy, sx, 1);
}

/* Redraw dirty cells. */
static void
screen_write_flush_pending(struct window_pane *wp)
{
	struct screen_write_ctx	 ctx;
	struct screen		*s = &wp->base;

	if (wp->screen != &wp->base)
		screen_write_clear_pending(wp);
	else if (s->write_start != s->write_end || s->scroll_lines != 0) {
		screen_write_start_pane(&ctx, wp, s);
		ctx.flags |= SCREEN_WRITE_PENDING;
		screen_write_stop(&ctx);
	}
}

/* Clear pending synchronized output. */
void
screen_write_clear_pending(struct window_pane *wp)
{
	struct screen		*s = &wp->base;
	struct screen_write_ctx	 ctx = { .s = s };

	if (s->write_list != NULL)
		screen_write_collect_clear(&ctx, 0, screen_size_y(s));
	s->write_start = s->write_end = s->scroll_lines = 0;
}

/* Collect redraws for clients which cannot scroll. */
static void
screen_write_collect_redraw_cb(const struct tty_ctx *ttyctx, u_int py, u_int ny)
{
	struct screen_write_ctx	ctx = { .s = ttyctx->s };

	screen_write_collect_redraw(&ctx, 0, py, screen_size_x(ctx.s), ny);
}

/* Redraw all visible cells in a pane. */
static void
screen_write_redraw_pane(struct screen_write_ctx *ctx, struct tty_ctx *ttyctx)
{
	struct screen	*s = ctx->s;
	u_int		 yy;

	for (yy = 0; yy < screen_size_y(s); yy++)
		screen_write_redraw_line(ctx, ttyctx, yy);
}

/* VT100 alignment test. */
void
screen_write_alignmenttest(struct screen_write_ctx *ctx)
{
	struct screen		*s = ctx->s;
	struct tty_ctx		 ttyctx;
	struct grid_cell	 gc;
	u_int			 xx, yy;

	memcpy(&gc, &grid_default_cell, sizeof gc);
	utf8_set(&gc.data, 'E');

#ifdef ENABLE_IMAGES
	image_damage_screen(ctx, 0, 0, screen_size_x(s), screen_size_y(s));
#endif

	for (yy = 0; yy < screen_size_y(s); yy++) {
		for (xx = 0; xx < screen_size_x(s); xx++)
			grid_view_set_cell(s->grid, xx, yy, &gc);
	}

	screen_write_set_cursor(ctx, 0, 0);

	s->rupper = 0;
	s->rlower = screen_size_y(s) - 1;

	screen_write_collect_clear(ctx, 0, screen_size_y(s) - 1);

	screen_write_initctx(ctx, &ttyctx, 1, 1);

	if (!screen_write_should_draw_lines(ctx, 0, screen_size_y(s)))
		return;
	if (~ttyctx.flags & TTY_CTX_PANE_OBSCURED || ctx->wp == NULL) {
		tty_write(tty_cmd_alignmenttest, &ttyctx);
		return;
	}

	screen_write_redraw_pane(ctx, &ttyctx);
}

/* Check for padding without unpacking the cell. */
static int
screen_write_is_padding(struct screen *s, u_int px)
{
	struct grid		*gd = s->grid;
	struct grid_line	*gl;
	struct grid_cell_entry	*gce;

	if (px >= gd->sx || s->cy >= gd->sy)
		return (0);
	gl = grid_get_line(gd, gd->hsize + s->cy);
	if (px >= gl->cellsize)
		return (0);

	gce = &gl->celldata[px];
	if (~gce->flags & GRID_FLAG_EXTENDED)
		return (gce->flags & GRID_FLAG_PADDING);
	if (gce->offset >= gl->extdsize)
		return (0);
	return (gl->extddata[gce->offset].flags & GRID_FLAG_PADDING);
}

/* Break up a tab or wide character and return its leading cell. */
static u_int
screen_write_clear_padding1(struct screen_write_ctx *ctx, u_int px,
    struct grid_cell *gc)
{
	struct screen		*s = ctx->s;
	struct grid		*gd = s->grid;
	struct grid_cell	 blank;
	u_int			 xx;
	int			 tab;

	while (px > 0) {
		px--;
		if (!screen_write_is_padding(s, px))
			break;
	}
	grid_view_get_cell(gd, px, s->cy, gc);

	/* If it is a tab, preserve the attributes. */
	tab = (gc->flags & GRID_FLAG_TAB);
	if (tab) {
		memcpy(&blank, gc, sizeof blank);
		blank.flags &= ~GRID_FLAG_TAB;
		utf8_set(&blank.data, ' ');
	}

	/* Replace it and its padding with spaces. */
	xx = px;
	do {
		if (tab)
			grid_view_set_cell(gd, xx, s->cy, &blank);
		else
			screen_write_clear_cell(ctx, xx, s->cy);
		xx++;
	} while (screen_write_is_padding(s, xx));
	return (px);
}

/* Clear any padding at the given column. */
static int
screen_write_clear_padding(struct screen_write_ctx *ctx, u_int px)
{
	struct grid_cell	gc;

	if (!screen_write_is_padding(ctx->s, px))
		return (0);
	screen_write_clear_padding1(ctx, px, &gc);
	return (1);
}

/* Insert nx characters. */
void
screen_write_insertcharacter(struct screen_write_ctx *ctx, u_int nx, u_int bg)
{
	struct screen	*s = ctx->s;
	struct tty_ctx	 ttyctx;

	if (nx == 0)
		nx = 1;

	if (nx > screen_size_x(s) - s->cx)
		nx = screen_size_x(s) - s->cx;
	if (nx == 0)
		return;

	if (s->cx > screen_size_x(s) - 1)
		return;

	screen_write_initctx(ctx, &ttyctx, 0, 1);
	ttyctx.bg = bg;

#ifdef ENABLE_IMAGES
	image_redraw_area(ctx, 0, s->cy, screen_size_x(s), 1);
#endif

	screen_write_clear_padding(ctx, s->cx);
	screen_write_clear_padding(ctx, screen_size_x(s) - nx);
	grid_view_insert_cells(s->grid, s->cx, s->cy, nx, bg);

	screen_write_collect_flush(ctx, 0, __func__);
	ttyctx.n = nx;

	if (!screen_write_should_draw_line(ctx, s->cy))
		return;
	if (~ttyctx.flags & TTY_CTX_PANE_OBSCURED || ctx->wp == NULL) {
		tty_write(tty_cmd_insertcharacter, &ttyctx);
		return;
	}

	screen_write_redraw_line(ctx, &ttyctx, s->cy);
}

/* Delete nx characters. */
void
screen_write_deletecharacter(struct screen_write_ctx *ctx, u_int nx, u_int bg)
{
	struct screen	*s = ctx->s;
	struct tty_ctx	 ttyctx;

	if (nx == 0)
		nx = 1;

	if (nx > screen_size_x(s) - s->cx)
		nx = screen_size_x(s) - s->cx;
	if (nx == 0)
		return;

	if (s->cx > screen_size_x(s) - 1)
		return;

	screen_write_initctx(ctx, &ttyctx, 0, 1);
	ttyctx.bg = bg;

#ifdef ENABLE_IMAGES
	image_redraw_area(ctx, 0, s->cy, screen_size_x(s), 1);
#endif

	screen_write_clear_padding(ctx, s->cx);
	screen_write_clear_padding(ctx, s->cx + nx);
	grid_view_delete_cells(s->grid, s->cx, s->cy, nx, bg);

	screen_write_collect_flush(ctx, 0, __func__);
	ttyctx.n = nx;

	if (!screen_write_should_draw_line(ctx, s->cy))
		return;
	if (~ttyctx.flags & TTY_CTX_PANE_OBSCURED || ctx->wp == NULL) {
		tty_write(tty_cmd_deletecharacter, &ttyctx);
		return;
	}

	screen_write_redraw_line(ctx, &ttyctx, s->cy);
}

/* Clear nx characters. */
void
screen_write_clearcharacter(struct screen_write_ctx *ctx, u_int nx, u_int bg)
{
	struct screen	*s = ctx->s;
	struct tty_ctx	 ttyctx;

	if (nx == 0)
		nx = 1;

	if (nx > screen_size_x(s) - s->cx)
		nx = screen_size_x(s) - s->cx;
	if (nx == 0)
		return;

	if (s->cx > screen_size_x(s) - 1)
		return;

	screen_write_initctx(ctx, &ttyctx, 0, 1);
	ttyctx.bg = bg;

#ifdef ENABLE_IMAGES
	image_redraw_area(ctx, s->cx, s->cy, nx, 1);
#endif

	screen_write_clear_padding(ctx, s->cx);
	screen_write_clear_padding(ctx, s->cx + nx);
	grid_view_clear(s->grid, s->cx, s->cy, nx, 1, bg);

	screen_write_collect_flush(ctx, 0, __func__);
	ttyctx.n = nx;

	if (!screen_write_should_draw_line(ctx, s->cy))
		return;
	if (~ttyctx.flags & TTY_CTX_PANE_OBSCURED || ctx->wp == NULL) {
		tty_write(tty_cmd_clearcharacter, &ttyctx);
		return;
	}

	screen_write_redraw_line(ctx, &ttyctx, s->cy);
}

/* Insert ny lines. */
void
screen_write_insertline(struct screen_write_ctx *ctx, u_int ny, u_int bg)
{
	struct screen	*s = ctx->s;
	struct grid	*gd = s->grid;
	struct tty_ctx	 ttyctx;

	if (ny == 0)
		ny = 1;

	if (s->cy < s->rupper || s->cy > s->rlower)
		return;

	if (ny > s->rlower + 1 - s->cy)
		ny = s->rlower + 1 - s->cy;
	if (ny == 0)
		return;

	screen_write_initctx(ctx, &ttyctx, 1, 1);
	ttyctx.bg = bg;

#ifdef ENABLE_IMAGES
	image_redraw_area(ctx, 0, s->cy, screen_size_x(s),
	    s->rlower + 1 - s->cy);
#endif

	grid_view_insert_lines_region(gd, s->rlower, s->cy, ny, bg);

	if (screen_write_collect_scroll_lines(ctx, SCREEN_SCROLL_IL, ny, bg))
		return;
	screen_write_collect_flush(ctx, 0, __func__);
	ttyctx.n = ny;

	if (!screen_write_should_draw_lines(ctx, s->cy, s->rlower + 1 - s->cy))
		return;
	if (~ttyctx.flags & TTY_CTX_PANE_OBSCURED || ctx->wp == NULL) {
		tty_write(tty_cmd_insertline, &ttyctx);
		return;
	}

	screen_write_redraw_pane(ctx, &ttyctx);
}

/* Delete ny lines. */
void
screen_write_deleteline(struct screen_write_ctx *ctx, u_int ny, u_int bg)
{
	struct screen	*s = ctx->s;
	struct grid	*gd = s->grid;
	struct tty_ctx	 ttyctx;
	u_int		 ry;

	if (ny == 0)
		ny = 1;

	if (s->cy < s->rupper || s->cy > s->rlower)
		return;

	ry = s->rlower + 1 - s->cy;
	if (ny > ry)
		ny = ry;
	if (ny == 0)
		return;

	screen_write_initctx(ctx, &ttyctx, 1, 1);
	ttyctx.bg = bg;

#ifdef ENABLE_IMAGES
	image_redraw_area(ctx, 0, s->cy, screen_size_x(s), ry);
#endif

	grid_view_delete_lines_region(gd, s->rlower, s->cy, ny, bg);

	if (screen_write_collect_scroll_lines(ctx, SCREEN_SCROLL_DL, ny, bg))
		return;
	screen_write_collect_flush(ctx, 0, __func__);
	ttyctx.n = ny;

	if (!screen_write_should_draw_lines(ctx, s->cy, ry))
		return;
	if (~ttyctx.flags & TTY_CTX_PANE_OBSCURED || ctx->wp == NULL) {
		tty_write(tty_cmd_deleteline, &ttyctx);
		return;
	}

	screen_write_redraw_pane(ctx, &ttyctx);
}

/* Clear line at cursor. */
void
screen_write_clearline(struct screen_write_ctx *ctx, u_int bg)
{
	struct screen			*s = ctx->s;
	struct grid_line		*gl;
	u_int				 sx = screen_size_x(s);
	struct screen_write_citem	*ci = ctx->item;
	struct osc133_data		 od;
	u_int				 flags;

	gl = grid_get_line(s->grid, s->grid->hsize + s->cy);
	if (gl->cellsize == 0 && COLOUR_DEFAULT(bg)) {
#ifdef ENABLE_IMAGES
		if (!image_grid_line_has_images(gl))
			return;
#else
		return;
#endif
	}

#ifdef ENABLE_IMAGES
	image_redraw_area(ctx, 0, s->cy, sx, 1);
#endif

	flags = gl->flags & GRID_LINE_OSC133_FLAGS;
	memcpy(&od, &gl->osc133_data, sizeof od);
	grid_view_clear(s->grid, 0, s->cy, sx, 1, bg);
	gl = grid_get_line(s->grid, s->grid->hsize + s->cy);
	gl->flags |= flags;
	memcpy(&gl->osc133_data, &od, sizeof gl->osc133_data);

	screen_write_collect_clear(ctx, s->cy, 1);
	ci->x = 0;
	ci->used = sx;
	if (screen_write_keep_pending(ctx))
		ci->type = REDRAW;
	else
		ci->type = CLEAR;
	ci->bg = bg;
	TAILQ_INSERT_TAIL(&ctx->s->write_list[s->cy]->items, ci, entry);
	screen_write_mark_lines(s, s->cy, s->cy + 1);
	ctx->item = screen_write_get_citem();
}

/* Clear to end of line from cursor. */
void
screen_write_clearendofline(struct screen_write_ctx *ctx, u_int bg)
{
	struct screen			*s = ctx->s;
	struct grid_line		*gl;
	u_int				 sx = screen_size_x(s);
	struct screen_write_citem	*ci = ctx->item;

	if (s->cx == 0) {
		screen_write_clearline(ctx, bg);
		return;
	}

	gl = grid_get_line(s->grid, s->grid->hsize + s->cy);
	if (s->cx > sx - 1)
		return;
	if (s->cx >= gl->cellsize && COLOUR_DEFAULT(bg)) {
                gl->flags &= ~GRID_LINE_WRAPPED;
#ifdef ENABLE_IMAGES
		if (!image_grid_area_has_images(s->grid, s->cx,
		    s->grid->hsize + s->cy, sx - s->cx, 1))
			return;
#else
		return;
#endif
	}

#ifdef ENABLE_IMAGES
	image_redraw_area(ctx, s->cx, s->cy, sx - s->cx, 1);
#endif

	screen_write_clear_padding(ctx, s->cx);
	grid_view_clear(s->grid, s->cx, s->cy, sx - s->cx, 1, bg);

	ci->x = s->cx;
	ci->used = sx - s->cx;
	ci->type = CLEAR;
	ci->bg = bg;
	screen_write_collect_insert(ctx, ci, s->cy);
}

/* Clear to start of line from cursor. */
void
screen_write_clearstartofline(struct screen_write_ctx *ctx, u_int bg)
{
	struct screen			 *s = ctx->s;
	u_int				 sx = screen_size_x(s);
	struct screen_write_citem	*ci = ctx->item;

	if (s->cx >= sx - 1) {
		screen_write_clearline(ctx, bg);
		return;
	}

#ifdef ENABLE_IMAGES
	image_redraw_area(ctx, 0, s->cy, s->cx + 1, 1);
#endif

	if (s->cx > sx - 1)
		grid_view_clear(s->grid, 0, s->cy, sx, 1, bg);
	else {
		screen_write_clear_padding(ctx, s->cx + 1);
		grid_view_clear(s->grid, 0, s->cy, s->cx + 1, 1, bg);
	}

	ci->x = 0;
	ci->used = s->cx + 1;
	ci->type = CLEAR;
	ci->bg = bg;
	screen_write_collect_insert(ctx, ci, s->cy);
}

/* Move cursor to px,py. */
void
screen_write_cursormove(struct screen_write_ctx *ctx, int px, int py,
    int origin)
{
	struct screen	*s = ctx->s;

	if (origin && py != -1 && (s->mode & MODE_ORIGIN)) {
		if ((u_int)py > s->rlower - s->rupper)
			py = s->rlower;
		else
			py += s->rupper;
	}

	if (px != -1 && (u_int)px > screen_size_x(s) - 1)
		px = screen_size_x(s) - 1;
	if (py != -1 && (u_int)py > screen_size_y(s) - 1)
		py = screen_size_y(s) - 1;

	log_debug("%s: from %u,%u to %u,%u", __func__, s->cx, s->cy, px, py);
	screen_write_set_cursor(ctx, px, py);
}

/* Reverse index (up with scroll). */
void
screen_write_reverseindex(struct screen_write_ctx *ctx, u_int bg)
{
	struct screen	*s = ctx->s;
	struct tty_ctx	 ttyctx;
	u_int		 ry;

	if (s->cy != s->rupper) {
		if (s->cy > 0)
			screen_write_set_cursor(ctx, -1, s->cy - 1);
		return;
	}

#ifdef ENABLE_IMAGES
	image_redraw_scroll(ctx);
#endif

	grid_view_scroll_region_down(s->grid, s->rupper, s->rlower, bg);
	screen_write_collect_flush(ctx, 0, __func__);

	screen_write_initctx(ctx, &ttyctx, 1, 1);
	ttyctx.bg = bg;

	ry = s->rlower + 1 - s->rupper;
	if (!screen_write_should_draw_lines(ctx, s->rupper, ry))
		return;
	if (~ttyctx.flags & TTY_CTX_PANE_OBSCURED || ctx->wp == NULL) {
		tty_write(tty_cmd_reverseindex, &ttyctx);
		return;
	}

	screen_write_redraw_pane(ctx, &ttyctx);
}

/* Set scroll region. */
void
screen_write_scrollregion(struct screen_write_ctx *ctx, u_int rupper,
    u_int rlower)
{
	struct screen	*s = ctx->s;

	if (rupper > screen_size_y(s) - 1)
		rupper = screen_size_y(s) - 1;
	if (rlower > screen_size_y(s) - 1)
		rlower = screen_size_y(s) - 1;
	if (rupper >= rlower)	/* cannot be one line */
		return;

	screen_write_collect_flush(ctx, 0, __func__);

	/* Cursor moves to top-left. */
	screen_write_set_cursor(ctx, 0, 0);

	s->rupper = rupper;
	s->rlower = rlower;
}

/* Line feed. */
void
screen_write_linefeed(struct screen_write_ctx *ctx, int wrapped, u_int bg)
{
	struct screen		*s = ctx->s;
	struct grid		*gd = s->grid;
	struct grid_line	*gl;
	u_int			 rupper = s->rupper, rlower = s->rlower;

	gl = grid_get_line(gd, gd->hsize + s->cy);
	if (wrapped)
		gl->flags |= GRID_LINE_WRAPPED;

	if (wrapped && screen_write_keep_pending(ctx)) {
		/*
		 * To reproduce the wrap, tty_draw_line needs full lines. Mark
		 * this line and, unless scrolling will mark it, the next line.
		 */
		screen_write_collect_flush(ctx, 1, __func__);
		if (s->cy == s->rlower)
			screen_write_should_draw_lines(ctx, s->cy, 1);
		else
			screen_write_should_draw_lines(ctx, s->cy, 2);
	}

	log_debug("%s: at %u,%u (region %u-%u)", __func__, s->cx, s->cy,
	    rupper, rlower);

	if (s->scroll_lines != 0 && bg != s->write_bg)
		screen_write_collect_flush(ctx, 1, __func__);

	if (s->cy != s->rlower) {
		if (s->cy < screen_size_y(s) - 1)
			screen_write_set_cursor(ctx, -1, s->cy + 1);
		return;
	}

#ifdef ENABLE_IMAGES
	image_redraw_scroll(ctx);
#endif

	grid_view_scroll_region_up(gd, s->rupper, s->rlower, bg);
	screen_write_collect_scroll_up(ctx, bg);
}

/* Scroll up. */
void
screen_write_scrollup(struct screen_write_ctx *ctx, u_int lines, u_int bg)
{
	struct screen	*s = ctx->s;
	struct grid	*gd = s->grid;
	u_int		 i;

	if (lines == 0)
		lines = 1;
	else if (lines > s->rlower - s->rupper + 1)
		lines = s->rlower - s->rupper + 1;

	if (s->scroll_lines != 0 && bg != s->write_bg)
		screen_write_collect_flush(ctx, 1, __func__);

#ifdef ENABLE_IMAGES
	image_redraw_scroll(ctx);
#endif

	for (i = 0; i < lines; i++) {
		grid_view_scroll_region_up(gd, s->rupper, s->rlower, bg);
		screen_write_collect_scroll_up(ctx, bg);
	}
}

/* Scroll down. */
void
screen_write_scrolldown(struct screen_write_ctx *ctx, u_int lines, u_int bg)
{
	struct screen	*s = ctx->s;
	struct grid	*gd = s->grid;
	struct tty_ctx	 ttyctx;
	u_int		 i, ry;

	screen_write_initctx(ctx, &ttyctx, 1, 1);
	ttyctx.bg = bg;

	if (lines == 0)
		lines = 1;
	else if (lines > s->rlower - s->rupper + 1)
		lines = s->rlower - s->rupper + 1;

#ifdef ENABLE_IMAGES
	image_redraw_scroll(ctx);
#endif

	for (i = 0; i < lines; i++)
		grid_view_scroll_region_down(gd, s->rupper, s->rlower, bg);

	screen_write_collect_flush(ctx, 0, __func__);
	ttyctx.n = lines;

	ry = s->rlower + 1 - s->rupper;
	if (!screen_write_should_draw_lines(ctx, s->rupper, ry))
		return;
	if (~ttyctx.flags & TTY_CTX_PANE_OBSCURED || ctx->wp == NULL) {
		tty_write(tty_cmd_scrolldown, &ttyctx);
		return;
	}

	screen_write_redraw_pane(ctx, &ttyctx);
}

/* Carriage return (cursor to start of line). */
void
screen_write_carriagereturn(struct screen_write_ctx *ctx)
{
	screen_write_set_cursor(ctx, 0, -1);
}

/* Clear to end of screen from cursor. */
void
screen_write_clearendofscreen(struct screen_write_ctx *ctx, u_int bg)
{
	struct screen		*s = ctx->s;
	struct grid		*gd = s->grid;
	struct tty_ctx		 ttyctx;
	u_int			 sx = screen_size_x(s), sy = screen_size_y(s);
	u_int			 y;

	screen_write_initctx(ctx, &ttyctx, 1, 1);
	ttyctx.bg = bg;

#ifdef ENABLE_IMAGES
	if (s->cx < sx)
		image_redraw_area(ctx, s->cx, s->cy, sx - s->cx, 1);
	image_redraw_area(ctx, 0, s->cy + 1, sx, sy - (s->cy + 1));
#endif

	/* Scroll into history if it is enabled and clearing entire screen. */
	if (s->cx == 0 &&
	    s->cy == 0 &&
	    (gd->flags & GRID_HISTORY) &&
	    ctx->wp != NULL &&
	    options_get_number(ctx->wp->options, "scroll-on-clear"))
		grid_view_clear_history(gd, bg);
	else {
		if (s->cx <= sx - 1) {
			screen_write_clear_padding(ctx, s->cx);
			grid_view_clear(gd, s->cx, s->cy, sx - s->cx, 1, bg);
		}
		grid_view_clear(gd, 0, s->cy + 1, sx, sy - (s->cy + 1), bg);
	}

	screen_write_collect_clear(ctx, s->cy + 1, sy - (s->cy + 1));
	screen_write_collect_flush(ctx, 0, __func__);

	if (!screen_write_should_draw_lines(ctx, s->cy, sy - s->cy))
		return;
	if (~ttyctx.flags & TTY_CTX_PANE_OBSCURED) {
		tty_write(tty_cmd_clearendofscreen, &ttyctx);
		return;
	}

	/* Insert the clears. Clipping happens when flushed. */
	if (s->cx < sx)
		screen_write_collect_insert_clear(ctx, s->cx, s->cy, sx - s->cx, bg);
	for (y = s->cy + 1; y < sy; y++)
		screen_write_collect_insert_clear(ctx, 0, y, sx, bg);
}

/* Clear to start of screen. */
void
screen_write_clearstartofscreen(struct screen_write_ctx *ctx, u_int bg)
{
	struct screen		*s = ctx->s;
	struct tty_ctx		 ttyctx;
	u_int			 sx = screen_size_x(s);
	u_int			 y, nx;

	screen_write_initctx(ctx, &ttyctx, 1, 1);
	ttyctx.bg = bg;

#ifdef ENABLE_IMAGES
	image_redraw_area(ctx, 0, 0, sx, s->cy);
	image_redraw_area(ctx, 0, s->cy, s->cx + 1, 1);
#endif

	if (s->cy > 0)
		grid_view_clear(s->grid, 0, 0, sx, s->cy, bg);
	if (s->cx > sx - 1)
		grid_view_clear(s->grid, 0, s->cy, sx, 1, bg);
	else {
		screen_write_clear_padding(ctx, s->cx + 1);
		grid_view_clear(s->grid, 0, s->cy, s->cx + 1, 1, bg);
	}

	screen_write_collect_clear(ctx, 0, s->cy);
	screen_write_collect_flush(ctx, 0, __func__);

	if (!screen_write_should_draw_lines(ctx, 0, s->cy + 1))
		return;
	if (~ttyctx.flags & TTY_CTX_PANE_OBSCURED) {
		tty_write(tty_cmd_clearstartofscreen, &ttyctx);
		return;
	}

	/* Insert the clears. Clipping happens when flushed. */
	for (y = 0; y < s->cy; y++)
		screen_write_collect_insert_clear(ctx, 0, y, sx, bg);
	nx = s->cx + 1;
	if (nx > sx)
		nx = sx;
	screen_write_collect_insert_clear(ctx, 0, s->cy, nx, bg);
}

/* Clear entire screen. */
void
screen_write_clearscreen(struct screen_write_ctx *ctx, u_int bg)
{
	struct screen		*s = ctx->s;
	struct tty_ctx		 ttyctx;
	u_int			 sx = screen_size_x(s), sy = screen_size_y(s);
	u_int			 y;

	screen_write_initctx(ctx, &ttyctx, 1, 1);
	ttyctx.bg = bg;

#ifdef ENABLE_IMAGES
	image_redraw_all(ctx);
#endif

	/* Scroll into history if it is enabled. */
	if ((s->grid->flags & GRID_HISTORY) &&
	    ctx->wp != NULL &&
	    options_get_number(ctx->wp->options, "scroll-on-clear"))
		grid_view_clear_history(s->grid, bg);
	else {
#ifdef ENABLE_IMAGES
		for (y = 0; y < sy; y++) {
			image_grid_free_line(s->grid,
			    &s->grid->linedata[s->grid->hsize + y]);
		}
#endif
		grid_view_clear(s->grid, 0, 0, sx, sy, bg);
	}

	screen_write_collect_clear(ctx, 0, sy);

	if (!screen_write_should_draw_lines(ctx, 0, sy))
		return;
	if (~ttyctx.flags & TTY_CTX_PANE_OBSCURED) {
		tty_write(tty_cmd_clearscreen, &ttyctx);
		return;
	}

	/* Insert the clears. Clipping happens when flushed. */
	for (y = 0; y < sy; y++)
		screen_write_collect_insert_clear(ctx, 0, y, sx, bg);
}

/* Clear entire history. */
void
screen_write_clearhistory(struct screen_write_ctx *ctx)
{
	grid_clear_history(ctx->s->grid);
}

/* Force a full redraw. */
void
screen_write_fullredraw(struct screen_write_ctx *ctx)
{
	struct tty_ctx	 ttyctx;

	screen_write_collect_flush(ctx, 0, __func__);

	screen_write_initctx(ctx, &ttyctx, 1, 0);
	if (ttyctx.redraw_cb != NULL)
		ttyctx.redraw_cb(&ttyctx, 0, ttyctx.sy);
}

/* Trim collected items. */
static struct screen_write_citem *
screen_write_collect_trim(struct screen_write_ctx *ctx,
    struct screen_write_citem *new, u_int y)
{
	struct screen_write_cline	*cl = ctx->s->write_list[y];
	struct screen_write_citem	*ci, *ci2, *tmp, *before = NULL;
	u_int				 sx = new->x, ex = sx + new->used - 1;
	u_int				 csx, cex;
	int				 merge;

	if (TAILQ_EMPTY(&cl->items))
		return (NULL);
	TAILQ_FOREACH_SAFE(ci, &cl->items, entry, tmp) {
		csx = ci->x;
		cex = ci->x + ci->used - 1;

		/* Merge overlapping or adjacent items. */
		if (csx <= ex + 1 && cex + 1 >= sx && ci->type == new->type) {
			merge = 0;
			switch (ci->type) {
			case REDRAW:
				merge = 1;
				break;
			case CLEAR:
				if (ci->bg == new->bg)
					merge = 1;
				break;
			case TEXT:
				if (grid_cells_look_equal(&ci->gc, &new->gc) &&
				    (csx >= sx || !new->wrapped) &&
				    (sx >= csx || !ci->wrapped))
					merge = 1;
				break;
			}
			if (merge) {
				if (csx < sx)
					sx = csx;
				if (cex > ex)
					ex = cex;
				new->x = sx;
				new->used = ex - sx + 1;
				new->wrapped |= ci->wrapped;
				TAILQ_REMOVE(&cl->items, ci, entry);
				screen_write_free_citem(ci);
				continue;
			}
		}

		/* Item is entirely before. */
		if (cex < sx) {
			log_debug("%s: %p %u-%u before %u-%u", __func__, ci,
			    csx, cex, sx, ex);
			continue;
		}

		/* Item is entirely after. */
		if (csx > ex) {
			log_debug("%s: %p %u-%u after %u-%u", __func__, ci,
			    csx, cex, sx, ex);
			before = ci;
			break;
		}

		/* Item is entirely inside. */
		if (csx >= sx && cex <= ex) {
			log_debug("%s: %p %u-%u inside %u-%u", __func__, ci,
			    csx, cex, sx, ex);
			TAILQ_REMOVE(&cl->items, ci, entry);
			screen_write_free_citem(ci);
			if (csx == 0 && ci->wrapped)
				new->wrapped = 1;
			continue;
		}

		/* Item under the start. */
		if (csx < sx && cex >= sx && cex <= ex) {
			log_debug("%s: %p %u-%u start %u-%u", __func__, ci,
			    csx, cex, sx, ex);
			ci->used = sx - csx;
			log_debug("%s: %p now %u-%u", __func__, ci, ci->x,
			    ci->x + ci->used + 1);
			continue;
		}

		/* Item covers the end. */
		if (cex > ex && csx >= sx && csx <= ex) {
			log_debug("%s: %p %u-%u end %u-%u", __func__, ci,
			    csx, cex, sx, ex);
			ci->x = ex + 1;
			ci->used = cex - ex;
			log_debug("%s: %p now %u-%u", __func__, ci, ci->x,
			    ci->x + ci->used + 1);
			before = ci;
			break;
		}

		/* Item must cover both sides. */
		log_debug("%s: %p %u-%u under %u-%u", __func__, ci, csx, cex,
		    sx, ex);
		ci2 = screen_write_get_citem();
		ci2->type = ci->type;
		ci2->bg = ci->bg;
		memcpy(&ci2->gc, &ci->gc, sizeof ci2->gc);
		TAILQ_INSERT_AFTER(&cl->items, ci, ci2, entry);

		ci->used = sx - csx;
		ci2->x = ex + 1;
		ci2->used = cex - ex;

		log_debug("%s: %p now %u-%u (%p) and %u-%u (%p)", __func__, ci,
		    ci->x, ci->x + ci->used - 1, ci, ci2->x,
		    ci2->x + ci2->used - 1, ci2);
		before = ci2;
		break;
	}
	return (before);
}

/* Clear collected lines. */
static void
screen_write_collect_clear(struct screen_write_ctx *ctx, u_int y, u_int n)
{
	struct screen_write_cline	*cl;
	u_int				 i;

	for (i = y; i < y + n; i++) {
		cl = ctx->s->write_list[i];
		TAILQ_CONCAT(&screen_write_citem_freelist, &cl->items, entry);
	}
}

/* Check if this pane can defer scrolling with DL or IL. */
static int
screen_write_can_scroll_lines(struct screen_write_ctx *ctx)
{
	struct window_pane	*wp = ctx->wp;
	struct screen		*s = ctx->s;

	if (wp == NULL ||
	    wp->screen != s ||
	    wp->prompt != NULL ||
	    s->sel != NULL)
		return (0);
#ifdef ENABLE_IMAGES
	if (s->grid->images != NULL)
		return (0);
#endif
	return (1);
}

/* Defer DL or IL if the affected lines have no collected items. */
static int
screen_write_collect_scroll_lines(struct screen_write_ctx *ctx,
    enum screen_scroll_type scroll, u_int ny, u_int bg)
{
	struct screen	*s = ctx->s;
	u_int		 y, sx = screen_size_x(s);

	if (~s->mode & MODE_SYNC || !screen_write_can_scroll_lines(ctx))
		return (0);

	/* Redraw the affected lines if another DL or IL arrives. */
	if (s->scroll_lines != 0) {
		if (s->scroll_type != SCREEN_SCROLL_UP) {
			screen_write_collect_redraw(ctx, 0, s->scroll_y, sx,
			    s->write_rlower + 1 - s->scroll_y);
			s->scroll_lines = 0;
		}
		return (0);
	}

	/* Redraw if DL or IL clears the region from the cursor down. */
	if (ny >= s->rlower + 1 - s->cy)
		return (0);

	/* Redraw if collected items overlap the affected lines. */
	if (s->write_start != s->write_end &&
	    s->write_start <= s->rlower &&
	    s->write_end > s->cy)
		return (0);

	/* Save the cursor row and scroll region. */
	s->scroll_type = scroll;
	s->scroll_lines = ny;
	s->scroll_y = s->cy;
	s->write_rupper = s->rupper;
	s->write_rlower = s->rlower;
	s->write_bg = bg;

	/* Draw the exposed lines. */
	if (scroll == SCREEN_SCROLL_IL)
		y = s->cy;
	else
		y = s->rlower + 1 - ny;
	screen_write_collect_redraw(ctx, 0, y, sx, ny);

	/* Mark the affected lines for clients that need to redraw them. */
	screen_write_mark_lines(s, s->cy, s->rlower + 1);

	return (1);
}

/* Scroll collected lines up. */
static void
screen_write_collect_scroll_up(struct screen_write_ctx *ctx, u_int bg)
{
	struct screen			*s = ctx->s;
	struct screen_write_cline	*cl;
	u_int				 sx = screen_size_x(s);
	u_int				 sy = screen_size_y(s);
	struct screen_write_citem	*ci;

	log_debug("%s: at %u,%u (region %u-%u)", __func__, s->cx, s->cy,
	    s->rupper, s->rlower);

	if (s->scroll_lines != 0 &&
	    (s->scroll_type != SCREEN_SCROLL_UP ||
	    s->write_rupper != s->rupper ||
	    s->write_rlower != s->rlower ||
	    s->write_bg != bg)) {
		screen_write_collect_redraw(ctx, 0, 0, sx, sy);
		s->scroll_lines = 0;
	}
	if (s->scroll_lines == 0) {
		s->scroll_type = SCREEN_SCROLL_UP;
		s->write_rupper = s->rupper;
		s->write_rlower = s->rlower;
		s->write_bg = bg;
	}
	if (s->scroll_lines < s->rlower + 1 - s->rupper)
		s->scroll_lines++;

	screen_write_collect_clear(ctx, s->rupper, 1);
	cl = s->write_list[s->rupper];
	memmove(&s->write_list[s->rupper], &s->write_list[s->rupper + 1],
	    (s->rlower - s->rupper) * sizeof *s->write_list);
	s->write_list[s->rlower] = cl;

	ci = screen_write_get_citem();
	ci->x = 0;
	ci->used = sx;
	if (screen_write_keep_pending(ctx))
		ci->type = REDRAW;
	else
		ci->type = CLEAR;
	ci->bg = bg;
	TAILQ_INSERT_TAIL(&s->write_list[s->rlower]->items, ci, entry);
	screen_write_mark_lines(s, s->rupper, s->rlower + 1);
}

/* Flush collected scrolling. */
static int
screen_write_collect_flush_scrolled(struct screen_write_ctx *ctx)
{
	struct window_pane	*wp = ctx->wp;
	struct screen		*s = ctx->s;
	struct tty_ctx		 ttyctx;

	screen_write_initctx(ctx, &ttyctx, 1, 1);
	ttyctx.orupper = s->write_rupper;
	ttyctx.orlower = s->write_rlower;
	if (s->scroll_type != SCREEN_SCROLL_UP &&
	    ((ttyctx.flags & TTY_CTX_PANE_OBSCURED) ||
	    !screen_write_can_scroll_lines(ctx))) {
		screen_write_collect_redraw(ctx, 0, s->scroll_y,
		    screen_size_x(s), s->write_rlower + 1 - s->scroll_y);
		return (1);
	}
	if (ttyctx.flags & TTY_CTX_PANE_OBSCURED && wp != NULL) {
		screen_write_redraw_pane(ctx, &ttyctx);
		return 0;
	}
	if (wp != NULL && window_pane_scrollbar_overlay_visible(wp)) {
		wp->flags |= PANE_REDRAW;
		return 0;
	}

	log_debug("%s: scrolled %u (region %u-%u)", __func__, s->scroll_lines,
	    s->write_rupper, s->write_rlower);

	if (wp != NULL && wp->yoff + wp->sy > wp->window->sy)
		ttyctx.orlower -= (wp->yoff + wp->sy - wp->window->sy);
	ttyctx.n = s->scroll_lines;
	ttyctx.bg = s->write_bg;
	if (wp != NULL && (ctx->flags & SCREEN_WRITE_PENDING))
		ttyctx.redraw_cb = screen_write_collect_redraw_cb;
	if (s->scroll_type == SCREEN_SCROLL_UP)
		tty_write(tty_cmd_scrollup, &ttyctx);
	else {
		ttyctx.ocx = 0;
		ttyctx.ocy = s->scroll_y;
		if (s->scroll_type == SCREEN_SCROLL_DL)
			tty_write(tty_cmd_deleteline, &ttyctx);
		else
			tty_write(tty_cmd_insertline, &ttyctx);
	}

	if (wp != NULL)
		window_pane_scrollbar_redraw(wp);
	return 1;
}

/* Flush a collected line. */
static u_int
screen_write_collect_flush_line(struct screen_write_ctx *ctx, u_int y)
{
	struct window_pane		*wp = ctx->wp;
	struct screen			*s = ctx->s;
	struct screen_write_citem	*ci, *tmp;
	struct screen_write_cline	*cl = s->write_list[y];
	u_int				 last = UINT_MAX, items = 0, wsx, wsy;
	u_int				 w_length, i;
	int				 w_start, w_end, xoff, yoff, written;
	int				 r_start, r_end, c_start, c_end;
	struct tty_ctx			 ttyctx;
	struct visible_ranges		*r;
	struct visible_range		*ri;

	if (TAILQ_EMPTY(&cl->items))
		return (0);

	if (wp != NULL) {
		wsx = wp->window->sx;
		wsy = wp->window->sy;
		xoff = wp->xoff;
		yoff = wp->yoff;
	} else {
		wsx = screen_size_x(s);
		wsy = screen_size_y(s);
		xoff = 0;
		yoff = 0;
	}
	if (y + yoff >= wsy) {
		screen_write_collect_clear(ctx, y, 1);
		return (0);
	}

	r = window_visible_ranges(wp, 0, y + yoff, wsx, NULL);
	TAILQ_FOREACH_SAFE(ci, &cl->items, entry, tmp) {
		log_debug("collect list: x=%u (last %u), y=%u, used=%u", ci->x,
		    last, y, ci->used);
		if (last != UINT_MAX && ci->x <= last)
			fatalx("collect list bad order: %u <= %u", ci->x, last);

		w_length = 0;
		written = 0;
		for (i = 0; i < r->used; i++) {
			ri = &r->ranges[i];
			if (ri->nx == 0)
				continue;

			r_start = ri->px;
			r_end = ri->px + ri->nx;
			c_start = ci->x;
			c_end = ci->x + ci->used;

			if (c_start + xoff >= r_end || c_end + xoff <= r_start)
				continue;
			if (r_start > c_start + xoff)
				w_start = r_start - xoff;
			else
				w_start = c_start;
			if (c_end + xoff > r_end)
				w_end = r_end - xoff;
			else
				w_end = c_end;
			if (w_end <= w_start)
				continue;
			w_length = w_end - w_start;
			if (w_length <= 0)
				continue;

			screen_write_set_cursor(ctx, w_start, y);
			if (ci->type == CLEAR) {
				screen_write_initctx(ctx, &ttyctx, 1, 0);
				ttyctx.bg = ci->bg;
				ttyctx.n = w_length;
				tty_write(tty_cmd_clearcharacter, &ttyctx);
			} else if (ci->type == REDRAW) {
				screen_write_initctx(ctx, &ttyctx, 1, 1);
				ttyctx.n = w_length;
				if (wp != NULL && wp->prompt != NULL)
					screen_write_redraw_cb(&ttyctx, y, 1);
				else
					tty_write(tty_cmd_redrawline, &ttyctx);
			} else {
				screen_write_initctx(ctx, &ttyctx, 0, 1);
				if (ttyctx.flags & TTY_CTX_PANE_OBSCURED) {
					ttyctx.n = w_length;
					tty_write(tty_cmd_redrawline, &ttyctx);
				} else {
					ttyctx.cell = &ci->gc;
					if (ci->wrapped)
						ttyctx.flags |= TTY_CTX_WRAPPED;
					ttyctx.data.data = cl->data + w_start;
					ttyctx.data.size = w_length;
					tty_write(tty_cmd_cells, &ttyctx);
				}
			}
			items++;
			written = 1;
		}
		if (written)
			last = ci->x;
		TAILQ_REMOVE(&cl->items, ci, entry);
		screen_write_free_citem(ci);
	}
	return (items);
}

/* Flush collected lines. */
static void
screen_write_collect_flush(struct screen_write_ctx *ctx, int scroll_only,
    const char *from)
{
	struct screen			*s = ctx->s;
	struct window_pane		*wp = ctx->wp;
	u_int				 y, cx, cy, end, items = 0;

	if (wp != NULL && (wp->flags & (PANE_REDRAW|PANE_DROP)))
		goto discard;
	end = s->write_end;
	if (end > screen_size_y(s))
		end = screen_size_y(s);
	if (screen_write_keep_pending(ctx))
		return;

	if (s->scroll_lines != 0) {
		if (!screen_write_collect_flush_scrolled(ctx))
			goto discard;
		s->scroll_lines = 0;
	}
	if (scroll_only)
		return;

	cx = s->cx; cy = s->cy;
	for (y = s->write_start; y < end; y++)
		items += screen_write_collect_flush_line(ctx, y);
	s->write_start = s->write_end = 0;
	s->cx = cx; s->cy = cy;

	log_debug("%s: flushed %u items (%s)", __func__, items, from);
	return;

discard:
	screen_write_collect_clear(ctx, 0, screen_size_y(s));
	s->write_start = s->write_end = s->scroll_lines = 0;
}

/* Check if a line is already marked for a full redraw. */
static int
screen_write_collect_is_full_redraw(struct screen *s, u_int y)
{
	struct screen_write_citem	*ci;

	ci = TAILQ_FIRST(&s->write_list[y]->items);
	return (ci != NULL &&
	    ci->type == REDRAW &&
	    ci->x == 0 &&
	    ci->used == screen_size_x(s));
}

/* Insert an item. */
static void
screen_write_collect_insert(struct screen_write_ctx *ctx,
    struct screen_write_citem *ci, u_int y)
{
	struct screen			*s = ctx->s;
	struct screen_write_cline	*cl = s->write_list[y];
	struct screen_write_citem	*before;

	if (screen_write_keep_pending(ctx))
		ci->type = REDRAW;
	before = screen_write_collect_trim(ctx, ci, y);
	if (before == NULL)
		TAILQ_INSERT_TAIL(&cl->items, ci, entry);
	else
		TAILQ_INSERT_BEFORE(before, ci, entry);
	screen_write_mark_lines(s, y, y + 1);
	if (ci == ctx->item)
		ctx->item = screen_write_get_citem();
}

/* Insert a clear for part of a line. */
static void
screen_write_collect_insert_clear(struct screen_write_ctx *ctx, u_int px,
    u_int py, u_int nx, u_int bg)
{
	struct screen_write_citem	*ci = ctx->item;

	if (screen_write_collect_is_full_redraw(ctx->s, py))
		return;
	if (nx != 0) {
		ci->x = px;
		ci->used = nx;
		ci->type = CLEAR;
		ci->bg = bg;
		screen_write_collect_insert(ctx, ci, py);
	}
}

/* Add redraw items. */
static void
screen_write_collect_redraw(struct screen_write_ctx *ctx, u_int px, u_int py,
    u_int nx, u_int ny)
{
	struct screen			*s = ctx->s;
	struct screen_write_citem	*ci;
	u_int				 y, sx = screen_size_x(s);
	u_int				 sy = screen_size_y(s);

	if (px >= sx || py >= sy || nx == 0 || ny == 0)
		return;
	if (nx > sx - px)
		nx = sx - px;
	if (ny > sy - py)
		ny = sy - py;
	for (y = py; y < py + ny; y++) {
		if (screen_write_collect_is_full_redraw(s, y))
			continue;
		ci = screen_write_get_citem();
		ci->x = px;
		ci->used = nx;
		ci->type = REDRAW;
		screen_write_collect_insert(ctx, ci, y);
	}
}

/*
 * Clear a cell that is being broken up by a write over part of it, keeping the
 * background so the columns it covered do not lose their colour.
 */
static void
screen_write_clear_cell(struct screen_write_ctx *ctx, u_int px, u_int py)
{
	struct grid		*gd = ctx->s->grid;
	struct grid_cell	 gc;
	int			 bg;

	grid_view_get_cell(gd, px, py, &gc);
	bg = gc.bg;

#ifdef ENABLE_IMAGES
	image_damage_screen(ctx, px, py, 1, 1);
#endif

	memcpy(&gc, &grid_default_cell, sizeof gc);
	gc.bg = bg;
	grid_view_set_cell(gd, px, py, &gc);
}

/*
 * Insert clears for a range of cells already cleared in the grid. Adjacent
 * cells may have come from different characters and so have different
 * backgrounds, so this is done in runs of the same colour.
 */
static void
screen_write_insert_clears(struct screen_write_ctx *ctx, u_int px, u_int nx)
{
	struct screen		*s = ctx->s;
	struct grid_cell	 gc;
	u_int			 xx, start = px, n;
	int			 bg = 8;

	for (xx = px; xx < px + nx; xx++) {
		grid_view_get_cell(s->grid, xx, s->cy, &gc);
		if (xx == start)
			bg = gc.bg;
		else if (gc.bg != bg) {
			n = xx - start;
			log_debug("%s: from %u, size %u", __func__, start, n);
			screen_write_collect_insert_clear(ctx, start, s->cy, n, bg);
			start = xx;
			bg = gc.bg;
		}
	}
	log_debug("%s: from %u, size %u", __func__, start, xx - start);
	screen_write_collect_insert_clear(ctx, start, s->cy, xx - start, bg);
}

/* Finish and store collected cells. */
void
screen_write_collect_end(struct screen_write_ctx *ctx)
{
	struct screen			*s = ctx->s;
	struct screen_write_citem	*ci = ctx->item;
	struct screen_write_cline	*cl = s->write_list[s->cy];
	struct grid			*gd = s->grid;
	struct grid_cell		 gc;
	u_int				 px, bx, ex, i;
	u_int				 start = s->cx, end = start + ci->used;
	int				 check, redraw, changed;

	if (ci->used == 0)
		return;

	ci->x = s->cx;
	redraw = screen_write_collect_is_full_redraw(s, s->cy);
	if (!redraw)
		ctx->item = screen_write_get_citem();

	log_debug("%s: %u %.*s (at %u,%u)", __func__, ci->used,
	    (int)ci->used, cl->data + ci->x, s->cx, s->cy);

	check = 0;
	if (ctx->wp != NULL &&
	    (ctx->flags & SCREEN_WRITE_INPUT) &&
	    !ci->wrapped)
		check = 1;
	for (i = 0; i < 2; i++) {
		px = (i == 0 ? start : end);
		if (!screen_write_is_padding(s, px))
			continue;
		check = 0;
		bx = screen_write_clear_padding1(ctx, px, &gc);
		ex = bx + gc.data.width;
		if (~gc.flags & GRID_FLAG_TAB) {
			if (bx < start)
				screen_write_insert_clears(ctx, bx, start - bx);
			if (ex > end)
				screen_write_insert_clears(ctx, end, ex - end);
		}
	}

#ifdef ENABLE_IMAGES
	if (gd->images != NULL)
		check = 0;
	image_damage_screen(ctx, s->cx, s->cy, ci->used, 1);
#endif

	changed = grid_view_set_cells(gd, &ci->x, s->cy, &ci->gc, cl->data + start,
	    &ci->used, check);
	if (redraw)
		memset(ci, 0, sizeof *ci);
	else if (changed)
		screen_write_collect_insert(ctx, ci, s->cy);
	else
		screen_write_free_citem(ci);
	screen_write_set_cursor(ctx, end, -1);
}

/* Collect printable ASCII that fits before the next wrap or slow cell. */
size_t
screen_write_collect_multiple(struct screen_write_ctx *ctx,
    const struct grid_cell *gc, const u_char *data, size_t len)
{
	struct screen			*s = ctx->s;
	struct screen_write_citem	*ci = ctx->item;
	struct screen_write_cline	*cl = s->write_list[s->cy];
	u_int				 sx = screen_size_x(s), available;
	size_t				 n;

	if ((gc->flags & GRID_FLAG_TAB) ||
	    (gc->attr & GRID_ATTR_CHARSET) ||
	    (s->mode & MODE_INSERT) ||
	    s->sel != NULL ||
	    s->cx >= sx ||
	    ci->used >= sx - s->cx)
		return (0);
	available = sx - s->cx - ci->used;
	if (~s->mode & MODE_WRAP)
		available--; /* the last column must use screen_write_cell */
	if (len > available)
		len = available;
	for (n = 0; n < len; n++) {
		if (data[n] < 0x20 || data[n] > 0x7e)
			break;
	}
	if (n == 0)
		return (0);

	if (ci->used == 0) {
		memcpy(&ci->gc, gc, sizeof ci->gc);
		utf8_set(&ci->gc.data, *data);
	}
	if (cl->data == NULL)
		cl->data = xmalloc(sx);
	memcpy(cl->data + s->cx + ci->used, data, n);
	ci->used += n;
	return (n);
}

/* Write cell data, collecting if necessary. */
void
screen_write_collect_add(struct screen_write_ctx *ctx,
    const struct grid_cell *gc)
{
	struct screen			*s = ctx->s;
	struct screen_write_citem	*ci;
	u_int				 sx = screen_size_x(s);
	int				 collect;

	/*
	 * Don't need to check that the attributes and whatnot are still the
	 * same - input_parse will end the collection when anything that isn't
	 * a plain character is encountered.
	 *
	 * Without wrapping, collect up to but not including the last column.
	 * Leave that cell to screen_write_cell so repeated writes overwrite it
	 * and the cursor remains at the right edge.
	 */

	collect = 1;
	if (gc->data.width != 1 || gc->data.size != 1 || *gc->data.data >= 0x7f)
		collect = 0;
	else if (gc->flags & GRID_FLAG_TAB)
		collect = 0;
	else if (gc->attr & GRID_ATTR_CHARSET)
		collect = 0;
	else if ((~s->mode & MODE_WRAP) &&
	    s->cx + ctx->item->used >= sx - 1)
		collect = 0;
	else if (s->mode & MODE_INSERT)
		collect = 0;
	else if (s->sel != NULL)
		collect = 0;
	if (!collect) {
		screen_write_collect_end(ctx);
		screen_write_collect_flush(ctx, 0, __func__);
		screen_write_cell(ctx, gc);
		return;
	}

	if (s->cx > sx - 1 || ctx->item->used > sx - 1 - s->cx)
		screen_write_collect_end(ctx);
	ci = ctx->item; /* may have changed */

	if (s->cx > sx - 1) {
		log_debug("%s: wrapped at %u,%u", __func__, s->cx, s->cy);
		ci->wrapped = 1;
		screen_write_linefeed(ctx, 1, 8);
		screen_write_set_cursor(ctx, 0, -1);
	}

	if (ci->used == 0)
		memcpy(&ci->gc, gc, sizeof ci->gc);
	if (ctx->s->write_list[s->cy]->data == NULL)
		ctx->s->write_list[s->cy]->data = xmalloc(screen_size_x(ctx->s));
	ctx->s->write_list[s->cy]->data[s->cx + ci->used++] = gc->data.data[0];
}

/* Check for an unchanged single-column UTF-8 cell. */
static int
screen_write_should_skip_utf8(struct screen_write_ctx *ctx,
    struct grid_line *gl, struct grid_cell_entry *gce,
    const struct grid_cell *gc)
{
	const struct utf8_data	*ud = &gc->data;
	struct grid_extd_entry	*gee;
	utf8_char		 uc;
	int			 flags = gc->flags;

	if (ctx->wp == NULL ||
	    (~ctx->flags & SCREEN_WRITE_INPUT) ||
	    ctx->s->cx >= gl->cellused ||
	    (flags & (GRID_FLAG_TAB|GRID_FLAG_PADDING|GRID_FLAG_SELECTED)) ||
	    ud->width != 1 ||
	    ud->size < 2 ||
	    ud->size > 3 ||
	    gce->offset >= gl->extdsize)
		return (0);
	utf8_from_data(ud, &uc);

	gee = &gl->extddata[gce->offset];
	if (gee->data != uc ||
	    gee->attr != gc->attr ||
	    gee->flags != gc->flags ||
	    gee->fg != gc->fg ||
	    gee->bg != gc->bg ||
	    gee->us != gc->us ||
	    gee->link != gc->link)
		return (0);
	return (1);
}

/* Check whether the cell already has the same contents and attributes. */
static int
screen_write_should_skip(struct screen_write_ctx *ctx, struct grid_line *gl,
    const struct grid_cell *gc, int check_utf8)
{
	struct grid_cell_entry	*gce;
	u_int			 cx = ctx->s->cx;

	if (cx >= gl->cellsize)
		return (grid_cells_equal(gc, &grid_default_cell));

	gce = &gl->celldata[cx];
	if (gce->flags & GRID_FLAG_EXTENDED) {
		if (!check_utf8)
			return (0);
		return (screen_write_should_skip_utf8(ctx, gl, gce, gc));
	}

	if (gc->flags != gce->flags ||
	    gc->attr != gce->data.attr ||
	    gc->fg != gce->data.fg ||
	    gc->bg != gce->data.bg ||
	    gc->data.width != 1 ||
	    gc->data.size != 1 ||
	    gce->data.data != gc->data.data[0])
		return (0);
	return (1);
}

/* Write a cell, replacing any columns already written for its base. */
static void
screen_write_cell1(struct screen_write_ctx *ctx, const struct grid_cell *gc,
    u_int old_width)
{
	struct screen		*s = ctx->s;
	struct window_pane	*wp = ctx->wp;
	struct grid		*gd = s->grid;
	const struct utf8_data	*ud = &gc->data;
	struct grid_line	*gl;
	struct grid_cell	 tmp_gc;
	struct tty_ctx		 ttyctx;
	u_int			 sx = screen_size_x(s), sy = screen_size_y(s);
	u_int			 width = ud->width, cx, xx, not_wrap, i, n, vis;
	u_int			 ins_width = width;
	int			 selected, skip = 1, redraw = 0, wrapped = 0;
	int			 yoff = 0, xoff = 0;
	struct visible_ranges	*r;
	struct visible_range	*ri;

	/* If this character is wider than the screen, ignore it. */
	if (width > sx)
		return;

	/* Flush any existing scrolling. */
	screen_write_collect_flush(ctx, 1, __func__);

	/* If this character doesn't fit, ignore it. */
	if ((~s->mode & MODE_WRAP) &&
	    width > 1 &&
	    s->cx != sx &&
	    s->cx > sx - width)
		return;

	/* Do not insert again for columns already written on this line. */
	if (s->cx <= sx - width)
		ins_width -= old_width;

	/* Check this will fit on the current line and wrap if not. */
	if ((s->mode & MODE_WRAP) && s->cx > sx - width) {
		log_debug("%s: wrapped at %u,%u", __func__, s->cx, s->cy);
		screen_write_linefeed(ctx, 1, 8);
		screen_write_set_cursor(ctx, 0, -1);
		screen_write_collect_flush(ctx, 0, __func__);
		wrapped = 1;
	}

	/* Sanity check cursor position. */
	if (s->cx > sx - width || s->cy > sy - 1)
		return;

	/* If in insert mode, make space for the new columns. */
	if ((s->mode & MODE_INSERT) && ins_width != 0) {
		if (screen_write_clear_padding(ctx, s->cx + width - ins_width))
			redraw = 1;
		if (screen_write_clear_padding(ctx, sx - ins_width))
			redraw = 1;
		grid_view_insert_cells(s->grid, s->cx + width - ins_width,
		    s->cy, ins_width, 8);
		skip = 0;
	}
	cx = s->cx;

#ifdef ENABLE_IMAGES
	/* Mark images as damaged. */
	if (gd->images != NULL)
		skip = 0;
	image_damage_screen(ctx, s->cx, s->cy, width, 1);
#endif

	/* Clear tabs and wide characters cut by either end of the write. */
	gl = grid_get_line(s->grid, s->grid->hsize + s->cy);
	if (gl->flags & GRID_LINE_EXTENDED) {
		if (screen_write_clear_padding(ctx, s->cx)) {
			redraw = 1;
			skip = 0;
		}
		if (screen_write_clear_padding(ctx, s->cx + width)) {
			redraw = 1;
			skip = 0;
		}
	}

	/*
	 * If the new character is UTF-8 wide, fill in padding cells. Have
	 * already ensured there is enough room.
	 */
	for (xx = s->cx + 1; xx < s->cx + width; xx++) {
		log_debug("%s: new padding at %u,%u", __func__, xx, s->cy);
		grid_view_set_padding(gd, xx, s->cy, gc->bg);
		skip = 0;
	}

	/* Check if this cell has not changed and should be skipped. */
	if (skip) {
		if (old_width == 0 && !wrapped)
			skip = screen_write_should_skip(ctx, gl, gc, 1);
		else
			skip = screen_write_should_skip(ctx, gl, gc, 0);
	}

	/* Update the selected flag and set the cell. */
	selected = screen_check_selection(s, s->cx, s->cy);
	if (selected && (~gc->flags & GRID_FLAG_SELECTED)) {
		memcpy(&tmp_gc, gc, sizeof tmp_gc);
		tmp_gc.flags |= GRID_FLAG_SELECTED;
		grid_view_set_cell(gd, s->cx, s->cy, &tmp_gc);
	} else if (!selected && (gc->flags & GRID_FLAG_SELECTED)) {
		memcpy(&tmp_gc, gc, sizeof tmp_gc);
		tmp_gc.flags &= ~GRID_FLAG_SELECTED;
		grid_view_set_cell(gd, s->cx, s->cy, &tmp_gc);
	} else if (!skip)
		grid_view_set_cell(gd, s->cx, s->cy, gc);
	if (selected)
		skip = 0;

	/*
	 * Move the cursor. If not wrapping, stick at the last character and
	 * replace it.
	 */
	not_wrap = !(s->mode & MODE_WRAP);
	if (width <= sx - not_wrap && s->cx <= sx - not_wrap - width)
		screen_write_set_cursor(ctx, s->cx + width, -1);
	else
		screen_write_set_cursor(ctx, sx - not_wrap, -1);

	/* If not writing, done now. */
	if (skip)
		return;
	if ((s->mode & MODE_INSERT) && ins_width != 0) {
		screen_write_collect_flush(ctx, 0, __func__);
		if (!screen_write_should_draw_line(ctx, s->cy))
			return;
	} else if (redraw) {
		if (!screen_write_should_draw_line(ctx, s->cy))
			return;
	} else if (!screen_write_should_draw_cells(ctx, cx, s->cy, width, 1))
		return;

	screen_write_initctx(ctx, &ttyctx, 0, 0);
	ttyctx.ocx = cx;
	if (old_width != 0)
		ttyctx.flags |= TTY_CTX_CELL_INVALIDATE;

	/* Create space for character in insert mode. */
	if ((s->mode & MODE_INSERT) && ins_width != 0) {
		if (wp != NULL && screen_write_pane_is_obscured(ctx)) {
			screen_write_redraw_line(ctx, &ttyctx, s->cy);
			return;
		}
		ttyctx.ocx += width - ins_width;
		ttyctx.n = ins_width;
		tty_write(tty_cmd_insertcharacter, &ttyctx);
		ttyctx.ocx -= width - ins_width;
	}

	/* Do a full line redraw if needed. */
	if (redraw && wp != NULL) {
		screen_write_redraw_line(ctx, &ttyctx, s->cy);
		return;
	}

	/* Get visible ranges for the character. */
	if (wp != NULL) {
		xoff = wp->xoff;
		yoff = wp->yoff;
	}
	r = window_visible_ranges(wp, xoff + cx, s->cy + yoff, width, NULL);

	/* Work out the cell attributes. */
	if (selected)
		screen_select_cell(s, &tmp_gc, gc);
	else
		memcpy(&tmp_gc, gc, sizeof tmp_gc);
	ttyctx.cell = &tmp_gc;

	/* If the cell is fully visible, it can be written entirely. */
	for (i = 0, vis = 0; i < r->used; i++)
		vis += r->ranges[i].nx;
	if (vis >= width) {
		tty_write(tty_cmd_cell, &ttyctx);
		return;
	}

	/*
	 * Otherwise this is a wide character or tab partly obscured. Write
	 * spaces in the visible regions.
	 */
	utf8_set(&tmp_gc.data, ' ');
	for (i = 0; i < r->used; i++) {
		ri = &r->ranges[i];
		if (ri->nx == 0)
			continue;
		for (n = 0; n < ri->nx; n++) {
			ttyctx.ocx = (int)ri->px - xoff + (int)n;
			tty_write(tty_cmd_cell, &ttyctx);
		}
	}
}

/* Write cell data. */
void
screen_write_cell(struct screen_write_ctx *ctx, const struct grid_cell *gc)
{
	if (gc->flags & GRID_FLAG_PADDING)
		return;
	if (screen_write_combine(ctx, gc) != 0)
		return;
	screen_write_cell1(ctx, gc, 0);
}

/* Combine a UTF-8 zero-width character onto the previous if necessary. */
static int
screen_write_combine(struct screen_write_ctx *ctx, const struct grid_cell *gc)
{
	struct screen		*s = ctx->s;
	struct window_pane	*wp = ctx->wp;
	struct grid		*gd = s->grid;
	const struct utf8_data	*ud = &gc->data;
	struct options		*oo = global_options;
	u_int			 i, n, cx = s->cx, cy = s->cy, vis, width;
	u_int			 sx = screen_size_x(s);
	struct grid_cell	 last, tmp_gc;
	struct tty_ctx		 ttyctx;
	int			 force_wide = 0, zero_width = 0;
	int			 xoff = 0, yoff = 0;
	struct visible_ranges	*r;

	/* Ignore U+3164 HANGUL_FILLER entirely. */
	if (utf8_is_hangul_filler(ud))
		return (1);

	/*
	 * Is this character which makes no sense without being combined? If
	 * this is true then flag it here and discard the character (return 1)
	 * if we cannot combine it.
	 */
	if (utf8_is_zwj(ud))
		zero_width = 1;
	else if (utf8_is_vs(ud)) {
		zero_width = 1;
		if (options_get_number(oo, "variation-selector-always-wide"))
			force_wide = 1;
	} else if (ud->width == 0)
		zero_width = 1;

	/* Cannot combine empty character or at left. */
	if (ud->size < 2 || cx == 0)
		return (zero_width);
	log_debug("%s: character %.*s at %u,%u (width %u)", __func__,
	    (int)ud->size, ud->data, cx, cy, ud->width);

	/* Find the cell to combine with. */
	n = 1;
	grid_view_get_cell(gd, cx - n, cy, &last);
	if (cx != 1 && (last.flags & GRID_FLAG_PADDING)) {
		n = 2;
		grid_view_get_cell(gd, cx - n, cy, &last);
	}
	if (n != last.data.width || (last.flags & GRID_FLAG_PADDING))
		return (zero_width);

	/*
	 * Check if we need to combine characters. This could be an Indic
	 * conjunct or spacing mark, a Korean Hangul Jamo character, zero width
	 * (set above), a modifier character (with an existing Unicode
	 * character) or a previous ZWJ.
	 */
	if (utf8_join(&last.data, ud, &width)) {
		if (width > last.data.width)
			force_wide = 1;
	} else if (!zero_width) {
		switch (hanguljamo_check_state(&last.data, ud)) {
		case HANGULJAMO_STATE_NOT_COMPOSABLE:
			return (1);
		case HANGULJAMO_STATE_CHOSEONG:
			return (0);
		case HANGULJAMO_STATE_COMPOSABLE:
			break;
		case HANGULJAMO_STATE_NOT_HANGULJAMO:
			if (utf8_should_combine(ud, &last.data))
				force_wide = 1;
			else if (!utf8_has_zwj(&last.data))
				return (0);
			break;
		}
	}

	/* Check if this combined character would be too long. */
	if (last.data.size + ud->size > sizeof last.data.data)
		return (zero_width);

	/* Combining; flush any pending output. */
	screen_write_collect_flush(ctx, 0, __func__);

	log_debug("%s: %.*s -> %.*s at %u,%u (offset %u, width %u)", __func__,
	    (int)ud->size, ud->data, (int)last.data.size, last.data.data,
	    cx - n, cy, n, last.data.width);

	/* Append the data. */
	memcpy(last.data.data + last.data.size, ud->data, ud->size);
	last.data.size += ud->size;

	/* Force the width to 2 for modifiers and variation selector. */
	if (last.data.width == 1 && force_wide) {
		if (sx < 2 || (cx == sx && (~s->mode & MODE_WRAP)))
			return (1);
		last.data.width = 2;

		/* Clear the old character before moving to the next line. */
		if (cx == sx) {
			memcpy(&tmp_gc, &last, sizeof tmp_gc);
			utf8_set(&tmp_gc.data, ' ');
			screen_write_set_cursor(ctx, cx - 1, cy);
			screen_write_cell1(ctx, &tmp_gc, 1);
		}

		/* Write through the normal path. */
		screen_write_set_cursor(ctx, cx - 1, cy);
		screen_write_cell1(ctx, &last, 1);
		return (1);
	}

#ifdef ENABLE_IMAGES
	/* Mark images as damaged. */
	image_damage_screen(ctx, cx - n, cy, n, 1);
#endif

	/* Set the new cell. */
	grid_view_set_cell(gd, cx - n, cy, &last);

	/*
	 * Check if all of this character is visible. No character will be
	 * obscured in the middle, only on left or right, but there could be an
	 * empty range in the visible ranges so we add them all up.
	 */
	if (wp != NULL) {
		xoff = wp->xoff;
		yoff = wp->yoff;
	}
	r = window_visible_ranges(wp, xoff + cx - n, cy + yoff, n, NULL);
	for (i = 0, vis = 0; i < r->used; i++)
		vis += r->ranges[i].nx;
	if (vis < n) {
		/*
		 * Part of this character is obscured. Return 1 and let
		 * screen_write_cell write a space.
		 */
		return (1);
	}

	/* Redraw the combined cell. */
	screen_write_set_cursor(ctx, cx - n, cy);
	screen_write_initctx(ctx, &ttyctx, 0, 0);
	ttyctx.cell = &last;
	if (screen_write_should_draw_line(ctx, cy))
		tty_write(tty_cmd_cell, &ttyctx);
	screen_write_set_cursor(ctx, cx, cy);

	return (1);
}

/* Set external clipboard. */
void
screen_write_setselection(struct screen_write_ctx *ctx, const char *clip,
    u_char *str, u_int len)
{
	struct tty_ctx	ttyctx;

	screen_write_initctx(ctx, &ttyctx, 0, 0);
	ttyctx.sel.clip = clip;
	ttyctx.sel.data = str;
	ttyctx.sel.size = len;

	tty_write(tty_cmd_setselection, &ttyctx);
}

/* Write unmodified string. */
void
screen_write_rawstring(struct screen_write_ctx *ctx, u_char *str, u_int len,
    int allow_invisible_panes)
{
	struct tty_ctx	ttyctx;

	screen_write_flush(ctx);
	screen_write_initctx(ctx, &ttyctx, 0, 0);
	if (allow_invisible_panes)
		ttyctx.flags |= TTY_CTX_INVISIBLE_PANES;
	ttyctx.data.data = str;
	ttyctx.data.size = len;

	tty_write(tty_cmd_rawstring, &ttyctx);
}

/* Turn alternate screen on. */
void
screen_write_alternateon(struct screen_write_ctx *ctx, struct grid_cell *gc,
    int cursor)
{
	struct tty_ctx			 ttyctx;
	struct window_pane		*wp = ctx->wp;
	int				 pending;

	if (wp != NULL && !options_get_number(wp->options, "alternate-screen"))
		return;

	screen_write_flush(ctx);
	if (!screen_alternate_on(ctx->s, gc, cursor))
		return;

	if (wp != NULL) {
		if (ctx->s->mode & MODE_SYNC)
			wp->flags |= PANE_SYNCSEEN;
		else
			wp->flags &= ~PANE_SYNCSEEN;
		pending = 0;
		if (!TAILQ_EMPTY(&wp->resize_queue) &&
		    window_pane_is_visible(wp)) {
			pending = 1;
			window_pane_clear_resizes(wp, NULL);
		}
		if (event_initialized(&wp->resize_timer))
			evtimer_del(&wp->resize_timer);
		layout_fix_panes(wp->window, NULL);
		if (window_pane_is_visible(wp) &&
		    (pending || !TAILQ_EMPTY(&wp->resize_queue))) {
			window_pane_send_resize(wp, wp->sx, wp->sy);
			window_pane_clear_resizes(wp, NULL);
		}
		server_redraw_window_borders(wp->window);
	}

	screen_write_initctx(ctx, &ttyctx, 1, 0);
	if (ttyctx.redraw_cb != NULL)
		ttyctx.redraw_cb(&ttyctx, 0, ttyctx.sy);
}

/* Turn alternate screen off. */
void
screen_write_alternateoff(struct screen_write_ctx *ctx, struct grid_cell *gc,
    int cursor)
{
	struct tty_ctx		 ttyctx;
	struct window_pane	*wp = ctx->wp;

	if (wp != NULL && !options_get_number(wp->options, "alternate-screen"))
		return;

	screen_write_flush(ctx);
	if (!screen_alternate_off(ctx->s, gc, cursor))
		return;

	if (wp != NULL) {
		wp->flags &= ~PANE_SYNCSEEN;
		layout_fix_panes(wp->window, NULL);
		server_redraw_window_borders(wp->window);
	}

	screen_write_initctx(ctx, &ttyctx, 1, 0);
	if (ttyctx.redraw_cb != NULL)
		ttyctx.redraw_cb(&ttyctx, 0, ttyctx.sy);
}
