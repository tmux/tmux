/* $OpenBSD: tty.c,v 1.520 2026/12/22 08:55:21 nicm Exp $ */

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
#include <sys/ioctl.h>

#include <netinet/in.h>

#include <ctype.h>
#include <curses.h>
#include <errno.h>
#include <fcntl.h>
#include <resolv.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "tmux.h"

static int	tty_log_fd = -1;

static void	tty_start_timer_callback(int, short, void *);
static void	tty_start_start_timer(struct tty *);
static int	tty_block_maybe(struct tty *, int);
static void	tty_clipboard_query_callback(int, short, void *);
static void	tty_clipboard_cancel(struct tty *);
static void	tty_send_size_query(struct tty *, int);
static int	tty_try_colour(struct tty *, int, const char *);
static void	tty_force_cursor_colour(struct tty *, int);
static void	tty_cursor_pane(struct tty *, const struct tty_ctx *, u_int,
		    u_int);
static void	tty_cursor_pane_unless_wrap(struct tty *,
		    const struct tty_ctx *, u_int, u_int);
static void	tty_colours(struct tty *, const struct grid_cell *);
static void	tty_check_fg(struct tty *, struct colour_palette *,
		    struct grid_cell *);
static void	tty_check_bg(struct tty *, struct colour_palette *,
		    struct grid_cell *);
static void	tty_check_us(struct tty *, struct colour_palette *,
		    struct grid_cell *);
static void	tty_check_ncv(struct tty *, struct grid_cell *);
static int	tty_map_theme_colour(struct tty *, int);
static void	tty_colours_fg(struct tty *, const struct grid_cell *);
static void	tty_colours_bg(struct tty *, const struct grid_cell *);
static void	tty_colours_us(struct tty *, const struct grid_cell *);

static void	tty_region_pane(struct tty *, const struct tty_ctx *, u_int,
		    u_int);
static void	tty_region(struct tty *, u_int, u_int);
static void	tty_margin_pane(struct tty *, const struct tty_ctx *);
static void	tty_margin(struct tty *, u_int, u_int);
static int	tty_large_region(struct tty *, const struct tty_ctx *);
static void	tty_redraw_region(struct tty *, const struct tty_ctx *);
static void	tty_emulate_repeat(struct tty *, enum tty_code_code,
		    enum tty_code_code, u_int);
static void	tty_draw_pane(struct tty *, const struct tty_ctx *, u_int);

#define tty_use_margin(tty) \
	(tty->term->flags & TERM_DECSLRM)
#define tty_full_width(tty, ctx) \
	((ctx)->xoff == 0 && (ctx)->sx >= (tty)->sx)

#define TTY_BLOCK_INTERVAL (100000 /* 100 milliseconds */)
#define TTY_BLOCK_GRACE (10000 /* 10 milliseconds */)
#define TTY_BLOCK_START(tty) (1 + ((tty)->sx * (tty)->sy) * 8)
#define TTY_BLOCK_STOP(tty) (1 + ((tty)->sx * (tty)->sy) / 8)

#define TTY_QUERY_TIMEOUT 5
#define TTY_REQUEST_LIMIT 30
#define TTY_CLIPBOARD_MAX_QUERIES 10
#define TTY_CLIPBOARD_MAX_WAITERS 10

struct tty_clipboard_waiter {
	struct tty_clipboard_query		*query;
	tty_clipboard_cb			 cb;
	void					*arg;
	int					 is_client;
	TAILQ_ENTRY(tty_clipboard_waiter)	 entry;
};
TAILQ_HEAD(tty_clipboard_waiters, tty_clipboard_waiter);

struct tty_clipboard_query {
	struct tty				*tty;
	char					 clip;
	uint64_t				 sent_at;
	int					 sealed;
	int					 queued;
	u_int					 nwaiters;
	u_int					 nclient;
	struct tty_clipboard_waiters		 waiters;
	TAILQ_ENTRY(tty_clipboard_query)	 entry;
};

#define TTY_KITTY_GRAPHICS_QUERY \
	"\033_Gi=31,s=1,v=1,a=q,t=d,f=24,o=z;eJxjYGAAAAADAAE=\033\\"

static struct tty_style_ctx tty_default_style_ctx = {
	&grid_default_cell, NULL, 0, NULL
};

void
tty_create_log(void)
{
	char	name[64];

	xsnprintf(name, sizeof name, "tmux-out-%ld.log", (long)getpid());

	tty_log_fd = open(name, O_WRONLY|O_CREAT|O_TRUNC, 0644);
	if (tty_log_fd != -1 && fcntl(tty_log_fd, F_SETFD, FD_CLOEXEC) == -1)
		fatal("fcntl failed");
}

int
tty_init(struct tty *tty, struct client *c)
{
	if (!isatty(c->fd))
		return (-1);

	memset(tty, 0, sizeof *tty);
	tty->client = c;
	TAILQ_INIT(&tty->clipboard_queries);

	tty->cstyle = SCREEN_CURSOR_DEFAULT;
	tty->ccolour = -1;
	tty->fg = tty->bg = -1;
	tty->mouse_last_pane = -1;

	if (tcgetattr(c->fd, &tty->tio) != 0)
		return (-1);
	return (0);
}

static void
tty_send_size_query(struct tty *tty, int apply)
{
	tty_puts(tty, "\033[18t\033[14t");
	tty->flags |= (TTY_WINSZQUERY|TTY_WINSZPIXELS);
	if (apply)
		tty->flags |= TTY_WINSZAPPLY;
	tty_start_start_timer(tty);
}

void
tty_resize(struct tty *tty)
{
	struct client	*c = tty->client;
	struct winsize	 ws;
	u_int		 sx, sy, xpixel, ypixel;

	if (ioctl(c->fd, TIOCGWINSZ, &ws) != -1) {
		sx = ws.ws_col;
		if (sx == 0) {
			sx = 80;
			xpixel = 0;
		} else
			xpixel = ws.ws_xpixel / sx;
		sy = ws.ws_row;
		if (sy == 0) {
			sy = 24;
			ypixel = 0;
		} else
			ypixel = ws.ws_ypixel / sy;

#ifdef ENABLE_IMAGES
		if ((xpixel == 0 || ypixel == 0) &&
		    (tty->flags & TTY_STARTED) &&
		    !(tty->flags & (TTY_WINSZQUERY|TTY_WINSZPIXELS)) &&
		    (tty->term->flags & TERM_VT100LIKE))
			tty_send_size_query(tty, 0);
#endif
	} else {
		sx = 80;
		sy = 24;
		xpixel = 0;
		ypixel = 0;
	}
	log_debug("%s: %s now %ux%u (%ux%u)", __func__, c->name, sx, sy,
	    xpixel, ypixel);
	tty_set_size(tty, sx, sy, xpixel, ypixel);
	tty_invalidate(tty);
}

int
tty_set_size(struct tty *tty, u_int sx, u_int sy, u_int xpixel, u_int ypixel)
{
	if (tty->sx == sx &&
	    tty->sy == sy &&
	    tty->xpixel == xpixel &&
	    tty->ypixel == ypixel)
		return (0);
	tty->sx = sx;
	tty->sy = sy;
	tty->xpixel = xpixel;
	tty->ypixel = ypixel;
#ifdef ENABLE_IMAGES
	image_tty_size_changed(tty);
#endif
	return (1);
}

static void
tty_read_callback(__unused int fd, __unused short events, void *data)
{
	struct tty	*tty = data;
	struct client	*c = tty->client;
	const char	*name = c->name;
	size_t		 size = EVBUFFER_LENGTH(tty->in);
	int		 nread;

	nread = evbuffer_read(tty->in, c->fd, -1);
	if (nread == 0 || nread == -1) {
		if (nread == 0)
			log_debug("%s: read closed", name);
		else
			log_debug("%s: read error: %s", name, strerror(errno));
		event_del(&tty->event_in);
		server_client_lost(tty->client);
		return;
	}
	log_debug("%s: read %d bytes (already %zu)", name, nread, size);
	server_busy = 1;

	while (tty_keys_next(tty))
		;
}

static void
tty_timer_callback(__unused int fd, __unused short events, void *data)
{
	struct tty	*tty = data;
	struct client	*c = tty->client;
	struct timeval	 tv = { .tv_usec = TTY_BLOCK_INTERVAL };

	if (tty->flags & TTY_GRACE) {
		tty->flags &= ~TTY_GRACE;
		tty_block_maybe(tty, 1);
		return;
	}

	log_debug("%s: %zu discarded", c->name, tty->discarded);

	c->flags |= CLIENT_ALLREDRAWFLAGS;
	c->discarded += tty->discarded;

	if (tty->discarded < TTY_BLOCK_STOP(tty)) {
		tty->flags &= ~TTY_BLOCK;
		tty_invalidate(tty);
		return;
	}
	tty->discarded = 0;
	evtimer_add(&tty->timer, &tv);
}

static int
tty_block_maybe(struct tty *tty, int expired)
{
	struct client	*c = tty->client;
	size_t		 size = EVBUFFER_LENGTH(tty->out);
	struct timeval	 tv = { .tv_usec = TTY_BLOCK_INTERVAL };
	struct timeval	 grace = { .tv_usec = TTY_BLOCK_GRACE };

	if (size == 0)
		tty->flags &= ~TTY_NOBLOCK;
	if ((tty->flags & (TTY_NOBLOCK|TTY_NOBACKOFF)) ||
	    size < TTY_BLOCK_START(tty) ||
	    c->redraw > 0) {
		if (tty->flags & TTY_GRACE) {
			tty->flags &= ~TTY_GRACE;
			evtimer_del(&tty->timer);
		}
		return (0);
	}

	if (tty->flags & TTY_BLOCK)
		return (1);
	if (!expired) {
		if (~tty->flags & TTY_GRACE) {
			tty->flags |= TTY_GRACE;
			evtimer_add(&tty->timer, &grace);
		}
		return (0);
	}
	tty->flags |= TTY_BLOCK;

	log_debug("%s: can't keep up, %zu discarded", c->name, size);

	evbuffer_drain(tty->out, size);
	free(tty->program_status_last);
	tty->program_status_last = NULL;
	c->discarded += size;

	tty->discarded = 0;
	evtimer_add(&tty->timer, &tv);
	return (1);
}

static void
tty_write_callback(__unused int fd, __unused short events, void *data)
{
	struct tty	*tty = data;
	struct client	*c = tty->client;
	size_t		 size = EVBUFFER_LENGTH(tty->out);
	int		 nwrite;

	nwrite = evbuffer_write(tty->out, c->fd);
	if (nwrite == -1)
		return;
	log_debug("%s: wrote %d bytes (of %zu)", c->name, nwrite, size);

	if (c->redraw > 0) {
		if ((size_t)nwrite >= c->redraw)
			c->redraw = 0;
		else
			c->redraw -= nwrite;
		log_debug("%s: waiting for redraw, %zu bytes left", c->name,
		    c->redraw);
	} else if (tty_block_maybe(tty, 0))
		return;

	if (EVBUFFER_LENGTH(tty->out) != 0)
		event_add(&tty->event_out, NULL);
}

int
tty_open(struct tty *tty, char **cause)
{
	struct client	*c = tty->client;

	tty->term = tty_term_create(tty, c->term_name, c->term_caps,
	    c->term_ncaps, cause);
	if (tty->term == NULL) {
		tty_close(tty);
		return (-1);
	}
	tty->flags |= TTY_OPENED;

#ifdef ENABLE_IMAGES
	image_tty_update(tty);
#endif

	tty->flags &= ~(TTY_NOCURSOR|TTY_FREEZE|TTY_BLOCK|TTY_TIMER|TTY_GRACE);
	if (options_get_number(global_options, "disable-backoff"))
		tty->flags |= TTY_NOBACKOFF;
	else
		tty->flags &= ~TTY_NOBACKOFF;

	event_set(&tty->event_in, c->fd, EV_PERSIST|EV_READ,
	    tty_read_callback, tty);
	tty->in = evbuffer_new();
	if (tty->in == NULL)
		fatal("out of memory");

	event_set(&tty->event_out, c->fd, EV_WRITE, tty_write_callback, tty);
	tty->out = evbuffer_new();
	if (tty->out == NULL)
		fatal("out of memory");

	evtimer_set(&tty->clipboard_timer, tty_clipboard_query_callback, tty);
	evtimer_set(&tty->start_timer, tty_start_timer_callback, tty);
	evtimer_set(&tty->timer, tty_timer_callback, tty);

	tty_start_tty(tty);
	tty_keys_build(tty);

	return (0);
}

static void
tty_start_timer_callback(__unused int fd, __unused short events, void *data)
{
	struct tty	*tty = data;
	struct client	*c = tty->client;

	log_debug("%s: start timer fired", c->name);

	if ((tty->flags & (TTY_HAVEDA|TTY_HAVEDA2|TTY_HAVEXDA)) == 0)
		tty_update_features(tty);
	tty->flags |= TTY_ALL_REQUEST_FLAGS;

	if (tty->flags & TTY_WINSZQUERY)
		log_debug("%s: size query timed out", c->name);

	tty->flags &= ~(TTY_WAITBG|TTY_WAITFG);
	tty->flags &= ~(TTY_WINSZQUERY|TTY_WINSZPIXELS|TTY_WINSZAPPLY);
}

static void
tty_start_start_timer(struct tty *tty)
{
	struct client	*c = tty->client;
	struct timeval	 tv = { .tv_sec = TTY_QUERY_TIMEOUT };

	log_debug("%s: start timer started", c->name);
	evtimer_add(&tty->start_timer, &tv);
}

void
tty_start_tty(struct tty *tty)
{
	struct client	*c = tty->client;
	struct termios	 tio;
	u_int		 i;

	setblocking(c->fd, 0);
	event_add(&tty->event_in, NULL);

	memcpy(&tio, &tty->tio, sizeof tio);
	tio.c_iflag &= ~(IXON|IXOFF|ICRNL|INLCR|IGNCR|IMAXBEL|ISTRIP);
	tio.c_iflag |= IGNBRK;
	tio.c_oflag &= ~(OPOST|ONLCR|OCRNL|ONLRET);
	tio.c_lflag &= ~(IEXTEN|ICANON|ECHO|ECHOE|ECHONL|ECHOCTL|ECHOPRT|
	    ECHOKE|ISIG);
	tio.c_cc[VMIN] = 1;
	tio.c_cc[VTIME] = 0;
	if (tcsetattr(c->fd, TCSANOW, &tio) == 0)
		tcflush(c->fd, TCOFLUSH);

	if (options_get_number(global_options, "clear-on-attach")) {
		tty_putcode(tty, TTYC_SMCUP);
		tty_putcode(tty, TTYC_CLEAR);
	} else {
		tty_putcode_ii(tty, TTYC_CSR, 0, tty->sy - 1);
		tty_putcode_ii(tty, TTYC_CUP, 0, tty->sy - 1);
		if (tty_term_has(tty->term, TTYC_INDN))
			tty_putcode_i(tty, TTYC_INDN, tty->sy + 1);
		else if (tty_term_has(tty->term, TTYC_IND)) {
			for (i = 0; i < tty->sy + 1; i++)
				tty_putcode(tty, TTYC_IND);
		} else
			tty_putcode(tty, TTYC_CLEAR);
	}
	tty_putcode(tty, TTYC_SMKX);

	if (tty_acs_needed(tty))
		log_debug("%s: using capabilities for ACS", c->name);
	else
		log_debug("%s: using UTF-8 for ACS", c->name);
	tty_putcode(tty, TTYC_ENACS);

	tty_putcode(tty, TTYC_CNORM);
	if (tty_term_has(tty->term, TTYC_KMOUS)) {
		tty_puts(tty, "\033[?1000l\033[?1002l\033[?1003l");
		tty_puts(tty, "\033[?1006l\033[?1005l");
	}
	if (tty_term_has(tty->term, TTYC_ENBP))
		tty_putcode(tty, TTYC_ENBP);
	if (tty->term->flags & TERM_VT100LIKE)
		tty_puts(tty, "\033[?2031h\033[?996n");

	tty_start_start_timer(tty);

	tty->flags |= TTY_STARTED;
	tty_invalidate(tty);

	if (tty->ccolour != -1)
		tty_force_cursor_colour(tty, -1);

	tty->mouse_drag_flag = 0;
	tty->mouse_drag_update = NULL;
	tty->mouse_drag_release = NULL;
	tty->mouse_scrolling_flag = 0;
	tty->mouse_slider_mpos = -1;
	tty->mouse_last_pane = -1;
	tty->mouse_last_modifiers = -1;
}

void
tty_send_requests(struct tty *tty)
{
	struct tty_term	*term = tty->term;
	int		 flags = tty->flags;

	if (~flags & TTY_STARTED)
		return;

	if (~term->flags & TERM_VT100LIKE) {
		tty->flags |= TTY_ALL_REQUEST_FLAGS;
		tty->last_requests = time(NULL);
		return;
	}

	if (~flags & TTY_HAVEDA2)
		tty_puts(tty, "\033[>c");
	if (~flags & TTY_HAVEXDA)
		tty_puts(tty, "\033[>q");
	if (~flags & TTY_HAVESYNC)
		tty_puts(tty, "\033[?2026$p");
	if (~flags & TTY_HAVEPROGRAMSTATUS)
		tty_puts(tty, "\033]7501;?\033\\");

#ifdef ENABLE_IMAGES
	if (tty_term_flag(term, TTYC_XT) && (~flags & TTY_HAVEKITTYGRAPHICS))
		tty_puts(tty, TTY_KITTY_GRAPHICS_QUERY);
	else
		tty->flags |= TTY_HAVEKITTYGRAPHICS;
#else
	tty->flags |= TTY_HAVEKITTYGRAPHICS;
#endif

	tty_puts(tty, "\033]10;?\033\\\033]11;?\033\\");
	tty->flags |= (TTY_WAITBG|TTY_WAITFG);

	/* Primary DA marks the end of the startup requests. */
	if (~flags & TTY_HAVEDA)
		tty_puts(tty, "\033[c");

	tty->last_requests = time(NULL);
}

void
tty_repeat_requests(struct tty *tty, int force)
{
	struct client	*c = tty->client;
	time_t		 t = time(NULL);
	u_int		 n = t - tty->last_requests;

	if (~tty->flags & TTY_STARTED)
		return;

	if (!force && n <= TTY_REQUEST_LIMIT) {
		log_debug("%s: not repeating requests (%u seconds)", c->name,
		    n);
		return;
	}
	log_debug("%s: %srepeating requests (%u seconds)", c->name,
	    force ? "(force) " : "" , n);
	tty->last_requests = t;

	if (tty->term->flags & TERM_VT100LIKE) {
		tty_puts(tty, "\033]10;?\033\\\033]11;?\033\\");
		tty->flags |= (TTY_WAITBG|TTY_WAITFG);
	}
	tty_start_start_timer(tty);
}

void
tty_stop_tty(struct tty *tty)
{
	struct client	*c = tty->client;
	struct winsize	 ws;
	int		 reset_pointer;

	if (!(tty->flags & TTY_STARTED))
		return;
	tty->flags &= ~TTY_STARTED;

	reset_pointer = (tty->pointer != NULL);
	free(tty->pointer);
	tty->pointer = NULL;

	evtimer_del(&tty->start_timer);
	tty_clipboard_cancel(tty);
	free(tty->program_status_last);
	tty->program_status_last = NULL;
	tty->flags &= ~(TTY_WINSZQUERY|TTY_WINSZPIXELS|TTY_WINSZAPPLY);

	event_del(&tty->timer);
	tty->flags &= ~(TTY_BLOCK|TTY_GRACE);

	event_del(&tty->event_in);
	event_del(&tty->event_out);

	/*
	 * Be flexible about error handling and try not kill the server just
	 * because the fd is invalid. Things like ssh -t can easily leave us
	 * with a dead tty.
	 */
	if (ioctl(c->fd, TIOCGWINSZ, &ws) == -1)
		return;
	if (tcsetattr(c->fd, TCSANOW, &tty->tio) == -1)
		return;

	if (tty->term->flags & TERM_PROGRAMSTATUS)
		tty_raw(tty, "\033]7501;state=clear\033\\");
	tty_raw(tty, tty_term_string_ii(tty->term, TTYC_CSR, 0, ws.ws_row - 1));
	if (tty_acs_needed(tty))
		tty_raw(tty, tty_term_string(tty->term, TTYC_RMACS));
	tty_raw(tty, tty_term_string(tty->term, TTYC_SGR0));
	tty_raw(tty, tty_term_string(tty->term, TTYC_RMKX));
	if (options_get_number(global_options, "clear-on-attach"))
		tty_raw(tty, tty_term_string(tty->term, TTYC_CLEAR));
	if (tty->cstyle != SCREEN_CURSOR_DEFAULT) {
		if (tty_term_has(tty->term, TTYC_SE))
			tty_raw(tty, tty_term_string(tty->term, TTYC_SE));
		else if (tty_term_has(tty->term, TTYC_SS))
			tty_raw(tty, tty_term_string_i(tty->term, TTYC_SS, 0));
	}
	if (tty->ccolour != -1)
		tty_raw(tty, tty_term_string(tty->term, TTYC_CR));

	tty_raw(tty, tty_term_string(tty->term, TTYC_CNORM));
	if (tty_term_has(tty->term, TTYC_KMOUS)) {
		tty_raw(tty, "\033[?1000l\033[?1002l\033[?1003l");
		tty_raw(tty, "\033[?1006l\033[?1005l");
	}
	if (reset_pointer)
		tty_raw(tty, tty_term_string_s(tty->term, TTYC_SPT, ""));
	if (tty_term_has(tty->term, TTYC_DSBP))
		tty_raw(tty, tty_term_string(tty->term, TTYC_DSBP));

	tty_raw(tty, tty_term_string(tty->term, TTYC_DSESC));
	tty_raw(tty, tty_term_string(tty->term, TTYC_DSFCS));
	tty_raw(tty, tty_term_string(tty->term, TTYC_DSEKS));

#ifdef ENABLE_IMAGES
	image_tty_free(tty, 1);
#endif

	if (tty_use_margin(tty))
		tty_raw(tty, tty_term_string(tty->term, TTYC_DSMG));
	if (options_get_number(global_options, "clear-on-attach"))
		tty_raw(tty, tty_term_string(tty->term, TTYC_RMCUP));
	else
		tty_raw(tty, tty_term_string(tty->term, TTYC_CLEAR));

	if (tty->term->flags & TERM_VT100LIKE)
		tty_raw(tty, "\033[?2031l");

	setblocking(c->fd, 1);
}

void
tty_close(struct tty *tty)
{
	if (event_initialized(&tty->key_timer))
		evtimer_del(&tty->key_timer);
	tty_stop_tty(tty);
	tty->flags &= ~TTY_HAVEPROGRAMSTATUS;

	if (tty->flags & TTY_OPENED) {
#ifdef ENABLE_IMAGES
		image_tty_free(tty, 0);
#endif
		evbuffer_free(tty->in);
		event_del(&tty->event_in);
		evbuffer_free(tty->out);
		event_del(&tty->event_out);

		tty_term_free(tty->term);
		tty_keys_free(tty);

		tty->flags &= ~TTY_OPENED;
	}
}

void
tty_free(struct tty *tty)
{
	tty_close(tty);
#ifdef ENABLE_IMAGES
	image_tty_free(tty, 0);
#endif
}

void
tty_update_features(struct tty *tty)
{
	struct client	*c = tty->client;
	int		 changed = 0;

	if (tty_apply_features(tty->term)) {
		tty_term_apply_overrides(tty->term);
		changed = 1;
	}
#ifdef ENABLE_IMAGES
	if (image_tty_update(tty))
		changed = 1;
#endif

	if (tty_use_margin(tty))
		tty_putcode(tty, TTYC_ENMG);
	if (options_get_number(global_options, "extended-keys"))
		tty_puts(tty, tty_term_string(tty->term, TTYC_ENEKS));
	if (options_get_number(global_options, "focus-events"))
		tty_puts(tty, tty_term_string(tty->term, TTYC_ENFCS));
	tty_puts(tty, tty_term_string(tty->term, TTYC_ENESC));

	if (changed) {
		server_redraw_client(c);
		tty_invalidate(tty);
	}
}

void
tty_raw(struct tty *tty, const char *s)
{
	struct client	*c = tty->client;
	ssize_t		 n, slen;
	u_int		 i;

	slen = strlen(s);
	for (i = 0; i < 5; i++) {
		n = write(c->fd, s, slen);
		if (n >= 0) {
			s += n;
			slen -= n;
			if (slen == 0)
				break;
		} else if (n == -1 && errno != EAGAIN)
			break;
		usleep(100);
	}
}

void
tty_putcode(struct tty *tty, enum tty_code_code code)
{
	tty_puts(tty, tty_term_string(tty->term, code));
}

void
tty_putcode_i(struct tty *tty, enum tty_code_code code, int a)
{
	if (a < 0)
		return;
	tty_puts(tty, tty_term_string_i(tty->term, code, a));
}

void
tty_putcode_ii(struct tty *tty, enum tty_code_code code, int a, int b)
{
	if (a < 0 || b < 0)
		return;
	tty_puts(tty, tty_term_string_ii(tty->term, code, a, b));
}

void
tty_putcode_iii(struct tty *tty, enum tty_code_code code, int a, int b, int c)
{
	if (a < 0 || b < 0 || c < 0)
		return;
	tty_puts(tty, tty_term_string_iii(tty->term, code, a, b, c));
}

void
tty_putcode_s(struct tty *tty, enum tty_code_code code, const char *a)
{
	if (a != NULL)
		tty_puts(tty, tty_term_string_s(tty->term, code, a));
}

void
tty_putcode_ss(struct tty *tty, enum tty_code_code code, const char *a,
    const char *b)
{
	if (a != NULL && b != NULL)
		tty_puts(tty, tty_term_string_ss(tty->term, code, a, b));
}

static void
tty_add(struct tty *tty, const char *buf, size_t len)
{
	struct client	*c = tty->client;

	if (tty->flags & TTY_BLOCK) {
		tty->discarded += len;
		return;
	}

	evbuffer_add(tty->out, buf, len);
	log_debug("%s: %.*s", c->name, (int)len, buf);
	c->written += len;

	if (tty_log_fd != -1)
		write(tty_log_fd, buf, len);
	if ((tty->flags & TTY_STARTED) &&
	    !event_pending(&tty->event_out, EV_WRITE, NULL))
		event_add(&tty->event_out, NULL);
}

void
tty_puts(struct tty *tty, const char *s)
{
	if (*s != '\0')
		tty_add(tty, s, strlen(s));
}

void
tty_putc(struct tty *tty, u_char ch)
{
	const char	*acs;

	if ((tty->term->flags & TERM_NOAM) &&
	    ch >= 0x20 && ch != 0x7f &&
	    tty->cy == tty->sy - 1 &&
	    tty->cx + 1 >= tty->sx)
		return;

	if (tty->cell.attr & GRID_ATTR_CHARSET) {
		acs = tty_acs_get(tty, ch);
		if (acs != NULL)
			tty_add(tty, acs, strlen(acs));
		else
			tty_add(tty, &ch, 1);
	} else
		tty_add(tty, &ch, 1);

	if (ch >= 0x20 && ch != 0x7f) {
		if (tty->cx >= tty->sx) {
			tty->cx = 1;
			if (tty->cy != tty->rlower)
				tty->cy++;

			/*
			 * On !am terminals, force the cursor position to where
			 * we think it should be after a line wrap - this means
			 * it works on sensible terminals as well.
			 */
			if (tty->term->flags & TERM_NOAM)
				tty_putcode_ii(tty, TTYC_CUP, tty->cy, tty->cx);
		} else
			tty->cx++;
	}
}

void
tty_putn(struct tty *tty, const void *buf, size_t len, u_int width)
{
	if ((tty->term->flags & TERM_NOAM) &&
	    tty->cy == tty->sy - 1 &&
	    tty->cx + len >= tty->sx)
		len = tty->sx - tty->cx - 1;

	tty_add(tty, buf, len);
	if (tty->cx + width > tty->sx) {
		tty->cx = (tty->cx + width) - tty->sx;
		if (tty->cx <= tty->sx)
			tty->cy++;
		else
			tty->cx = tty->cy = UINT_MAX;
	} else
		tty->cx += width;
}

void
tty_set_title(struct tty *tty, const char *title)
{
	if (!tty_term_has(tty->term, TTYC_TSL) ||
	    !tty_term_has(tty->term, TTYC_FSL))
		return;

	tty_putcode(tty, TTYC_TSL);
	tty_puts(tty, title);
	tty_putcode(tty, TTYC_FSL);
}

void
tty_set_path(struct tty *tty, const char *title)
{
	if (!tty_term_has(tty->term, TTYC_SWD) ||
	    !tty_term_has(tty->term, TTYC_FSL))
		return;

	tty_putcode(tty, TTYC_SWD);
	tty_puts(tty, title);
	tty_putcode(tty, TTYC_FSL);
}

void
tty_set_pointer(struct tty *tty, const char *shape)
{
	const char	*cp;

	if (!tty_term_has(tty->term, TTYC_SPT) || *shape == '\0')
		return;
	for (cp = shape; *cp != '\0'; cp++) {
		if (!isalnum((u_char)*cp) && *cp != '-' && *cp != '_')
			return;
	}
	if (tty->pointer != NULL && strcmp(tty->pointer, shape) == 0)
		return;
	free(tty->pointer);
	tty->pointer = xstrdup(shape);
	tty_putcode_s(tty, TTYC_SPT, shape);
}

void
tty_reset_pointer(struct tty *tty)
{
	if (tty->pointer == NULL)
		return;
	tty_putcode_s(tty, TTYC_SPT, "");
	free(tty->pointer);
	tty->pointer = NULL;
}

static void
tty_force_cursor_colour(struct tty *tty, int c)
{
	u_char	r, g, b;
	char	s[13];

	if (c != -1) {
		c = tty_map_theme_colour(tty, c);
		c = colour_force_rgb(c);
	}
	if (c == tty->ccolour)
		return;
	if (c == -1)
		tty_putcode(tty, TTYC_CR);
	else {
		colour_split_rgb(c, &r, &g, &b);
		xsnprintf(s, sizeof s, "rgb:%02hhx/%02hhx/%02hhx", r, g, b);
		tty_putcode_s(tty, TTYC_CS, s);
	}
	tty->ccolour = c;
}

static int
tty_update_cursor(struct tty *tty, int mode, struct screen *s)
{
	enum screen_cursor_style	cstyle;
	int				ccolour, changed, cmode = mode;

	/* Set cursor colour if changed. */
	if (s != NULL) {
		ccolour = s->ccolour;
		if (s->ccolour == -1)
			ccolour = s->default_ccolour;
		tty_force_cursor_colour(tty, ccolour);
	}

	/* If cursor is off, set as invisible. */
	if (~cmode & MODE_CURSOR) {
		if (tty->mode & MODE_CURSOR)
			tty_putcode(tty, TTYC_CIVIS);
		return (cmode);
	}

	/* Check if blinking or very visible flag changed or style changed. */
	if (s == NULL)
		cstyle = tty->cstyle;
	else {
		cstyle = s->cstyle;
		if (cstyle == SCREEN_CURSOR_DEFAULT) {
			if (~cmode & MODE_CURSOR_BLINKING_SET) {
				if (s->default_mode & MODE_CURSOR_BLINKING)
					cmode |= MODE_CURSOR_BLINKING;
				else
					cmode &= ~MODE_CURSOR_BLINKING;
			}
			cstyle = s->default_cstyle;
		}
	}

	/* If nothing changed, do nothing. */
	changed = cmode ^ tty->mode;
	if ((changed & CURSOR_MODES) == 0 && cstyle == tty->cstyle)
		return (cmode);

	/*
	 * Set cursor style. If an explicit style has been set with DECSCUSR,
	 * set it if supported, otherwise send cvvis for blinking styles.
	 *
	 * If no style, has been set (SCREEN_CURSOR_DEFAULT), then send cvvis
	 * if either the blinking or very visible flags are set.
	 */
	tty_putcode(tty, TTYC_CNORM);
	switch (cstyle) {
	case SCREEN_CURSOR_DEFAULT:
		if (tty->cstyle != SCREEN_CURSOR_DEFAULT) {
			if (tty_term_has(tty->term, TTYC_SE))
				tty_putcode(tty, TTYC_SE);
			else
				tty_putcode_i(tty, TTYC_SS, 0);
		}
		if (cmode & (MODE_CURSOR_BLINKING|MODE_CURSOR_VERY_VISIBLE))
			tty_putcode(tty, TTYC_CVVIS);
		break;
	case SCREEN_CURSOR_BLOCK:
		if (tty_term_has(tty->term, TTYC_SS)) {
			if (cmode & MODE_CURSOR_BLINKING)
				tty_putcode_i(tty, TTYC_SS, 1);
			else
				tty_putcode_i(tty, TTYC_SS, 2);
		} else if (cmode & MODE_CURSOR_BLINKING)
			tty_putcode(tty, TTYC_CVVIS);
		break;
	case SCREEN_CURSOR_UNDERLINE:
		if (tty_term_has(tty->term, TTYC_SS)) {
			if (cmode & MODE_CURSOR_BLINKING)
				tty_putcode_i(tty, TTYC_SS, 3);
			else
				tty_putcode_i(tty, TTYC_SS, 4);
		} else if (cmode & MODE_CURSOR_BLINKING)
			tty_putcode(tty, TTYC_CVVIS);
		break;
	case SCREEN_CURSOR_BAR:
		if (tty_term_has(tty->term, TTYC_SS)) {
			if (cmode & MODE_CURSOR_BLINKING)
				tty_putcode_i(tty, TTYC_SS, 5);
			else
				tty_putcode_i(tty, TTYC_SS, 6);
		} else if (cmode & MODE_CURSOR_BLINKING)
			tty_putcode(tty, TTYC_CVVIS);
		break;
	}
	tty->cstyle = cstyle;
	return (cmode);
 }

void
tty_update_mode(struct tty *tty, int mode, struct screen *s)
{
	struct tty_term	*term = tty->term;
	struct client	*c = tty->client;
	int		 changed;

	if (tty->flags & TTY_NOCURSOR)
		mode &= ~MODE_CURSOR;

	if (tty_update_cursor(tty, mode, s) & MODE_CURSOR_BLINKING)
		mode |= MODE_CURSOR_BLINKING;
	else
		mode &= ~MODE_CURSOR_BLINKING;

	changed = mode ^ tty->mode;
	if (changed != 0) {
		log_debug("%s: current mode %s", c->name,
		    screen_mode_to_string(tty->mode));
		log_debug("%s: setting mode %s", c->name,
		    screen_mode_to_string(mode));
	}

	if ((changed & ALL_MOUSE_MODES) && tty_term_has(term, TTYC_KMOUS)) {
		/*
		 * If the mouse modes have changed, clear then all and apply
		 * again. There are differences in how terminals track the
		 * various bits.
		 */
		tty_puts(tty, "\033[?1006l\033[?1000l\033[?1002l\033[?1003l");
		if (mode & ALL_MOUSE_MODES)
			tty_puts(tty, "\033[?1006h");
		if (mode & MODE_MOUSE_ALL)
			tty_puts(tty, "\033[?1000h\033[?1002h\033[?1003h");
		else if (mode & MODE_MOUSE_BUTTON)
			tty_puts(tty, "\033[?1000h\033[?1002h");
		else if (mode & MODE_MOUSE_STANDARD)
			tty_puts(tty, "\033[?1000h");
		if ((mode & ALL_MOUSE_MODES) &&
		    tty->pointer != NULL &&
		    tty_term_has(term, TTYC_SPT))
			tty_putcode_s(tty, TTYC_SPT, tty->pointer);
	}
	tty->mode = mode;
}

static void
tty_emulate_repeat(struct tty *tty, enum tty_code_code code,
    enum tty_code_code code1, u_int n)
{
	if (tty_term_has(tty->term, code))
		tty_putcode_i(tty, code, n);
	else {
		while (n-- > 0)
			tty_putcode(tty, code1);
	}
}

void
tty_repeat_space(struct tty *tty, u_int n)
{
	static char s[500];

	switch (n) {
	case 0:
		return;
	case 1:
		tty_putc(tty, ' ');
		return;
	case 2:
		tty_putn(tty, "  ", 2, 2);
		return;
	}

	if (*s != ' ')
		memset(s, ' ', sizeof s);

	while (n > sizeof s) {
		tty_putn(tty, s, sizeof s, sizeof s);
		n -= sizeof s;
	}
	if (n != 0)
		tty_putn(tty, s, n, n);
}

/* Is this window bigger than the terminal? */
int
tty_window_bigger(struct tty *tty)
{
	struct client	*c = tty->client;
	struct window	*w = c->session->curw->window;

	if (tty->sx - status_side_size(c) < w->sx)
		return (1);
	if (tty->sy - status_line_size(c) < w->sy)
		return (1);
	return (0);
}

/* What offset should this window be drawn at? */
int
tty_window_offset(struct tty *tty, u_int *ox, u_int *oy, u_int *sx, u_int *sy)
{
	*ox = tty->oox;
	*oy = tty->ooy;
	*sx = tty->osx;
	*sy = tty->osy;

	return (tty->oflag);
}

/* What offset should this window be drawn at? */
static int
tty_window_offset1(struct tty *tty, u_int *ox, u_int *oy, u_int *sx, u_int *sy)
{
	struct client		*c = tty->client;
	struct window		*w = c->session->curw->window;
	struct window_pane	*wp = w->active;
	u_int			 cx, cy, lines, side;

	lines = status_line_size(c);
	side = status_side_size(c);

	if (tty->sx - side >= w->sx && tty->sy - lines >= w->sy) {
		*ox = 0;
		*oy = 0;
		*sx = w->sx;
		*sy = w->sy;

		c->pan_window = NULL;
		return (0);
	}

	*sx = tty->sx - side;
	*sy = tty->sy - lines;

	if (c->pan_window == w) {
		if (*sx >= w->sx)
			c->pan_ox = 0;
		else if (c->pan_ox + *sx > w->sx)
			c->pan_ox = w->sx - *sx;
		*ox = c->pan_ox;
		if (*sy >= w->sy)
			c->pan_oy = 0;
		else if (c->pan_oy + *sy > w->sy)
			c->pan_oy = w->sy - *sy;
		*oy = c->pan_oy;
		return (1);
	}

	if (~wp->screen->mode & MODE_CURSOR) {
		*ox = 0;
		*oy = 0;
	} else {
		cx = wp->xoff + wp->screen->cx;
		cy = wp->yoff + wp->screen->cy;

		if (cx < *sx)
			*ox = 0;
		else if (cx > w->sx - *sx)
			*ox = w->sx - *sx;
		else
			*ox = cx - *sx / 2;

		if (cy < *sy)
			*oy = 0;
		else if (cy > w->sy - *sy)
			*oy = w->sy - *sy;
		else
			*oy = cy - *sy + 1;
	}

	c->pan_window = NULL;
	return (1);
}

/* Update stored offsets for a window and redraw if necessary. */
void
tty_update_window_offset(struct window *w)
{
	struct client	*c;

	TAILQ_FOREACH(c, &clients, entry) {
		if (c->session != NULL &&
		    c->session->curw != NULL &&
		    c->session->curw->window == w)
			tty_update_client_offset(c);
	}
}

/* Update stored offsets for a client and redraw if necessary. */
void
tty_update_client_offset(struct client *c)
{
	u_int	ox, oy, sx, sy;

	if (~c->flags & CLIENT_TERMINAL)
		return;

	c->tty.oflag = tty_window_offset1(&c->tty, &ox, &oy, &sx, &sy);
	if (ox == c->tty.oox &&
	    oy == c->tty.ooy &&
	    sx == c->tty.osx &&
	    sy == c->tty.osy)
		return;

	log_debug ("%s: %s offset has changed (%u,%u %ux%u -> %u,%u %ux%u)",
	    __func__, c->name, c->tty.oox, c->tty.ooy, c->tty.osx, c->tty.osy,
	    ox, oy, sx, sy);

	c->tty.oox = ox;
	c->tty.ooy = oy;
	c->tty.osx = sx;
	c->tty.osy = sy;

	c->flags |= (CLIENT_REDRAWWINDOW|CLIENT_REDRAWSTATUS);
}

/*
 * Is the region large enough to be worth redrawing once later rather than
 * probably several times now? Currently yes if it is more than 50% of the
 * pane.
 */
static int
tty_large_region(__unused struct tty *tty, const struct tty_ctx *ctx)
{
	return (ctx->orlower - ctx->orupper >= ctx->sy / 2);
}

/*
 * Return if BCE is needed but the terminal doesn't have it - it'll need to be
 * emulated.
 */
int
tty_fake_bce(const struct tty *tty, const struct grid_cell *gc, u_int bg)
{
	if (tty_term_flag(tty->term, TTYC_BCE))
		return (0);
	if (!COLOUR_DEFAULT(bg) || !COLOUR_DEFAULT(gc->bg))
		return (1);
	return (0);
}

/*
 * Redraw scroll region using data from screen (already updated). Used when
 * CSR not supported, or window is a pane that doesn't take up the full
 * width of the terminal.
 */
static void
tty_redraw_region(struct tty *tty, const struct tty_ctx *ctx)
{
	struct client		*c = tty->client;
	u_int			 i;

	/*
	 * If region is large, schedule a redraw. In most cases this is likely
	 * to be followed by some more scrolling.
	 */
	if (tty_large_region(tty, ctx) || ctx->flags & TTY_CTX_PANE_OBSCURED) {
		log_debug("%s: %s large region redraw", __func__, c->name);
		ctx->redraw_cb(ctx, ctx->orupper, ctx->orlower - ctx->orupper + 1);
		return;
	}

	log_debug("%s: %s small region redraw (%u-%u)", __func__, c->name,
	    ctx->orupper, ctx->orlower);
	for (i = ctx->orupper; i <= ctx->orlower; i++)
		tty_draw_pane(tty, ctx, i);
}

/* Is this position visible in the pane? */
static int
tty_is_visible(__unused struct tty *tty, const struct tty_ctx *ctx, u_int px,
    u_int py, u_int nx, u_int ny)
{
	u_int	xoff = ctx->rxoff + px, yoff = ctx->ryoff + py;

	if (~ctx->flags & TTY_CTX_WINDOW_BIGGER)
		return (1);

	if (xoff + nx <= ctx->wox || xoff >= ctx->wox + ctx->wsx ||
	    yoff + ny <= ctx->woy || yoff >= ctx->woy + ctx->wsy)
		return (0);
	return (1);
}

/* Clamp line position to visible part of pane. */
static int
tty_clamp_line(struct tty *tty, const struct tty_ctx *ctx, u_int px, u_int py,
    u_int nx, u_int *i, u_int *x, u_int *rx, u_int *ry)
{
	int	xoff = ctx->rxoff + px;

	/*
	 * px = x position in pane
	 * py = y position in pane
	 * nx = width
	 *
	 * i = new x position in pane
	 * x = x position on terminal
	 * rx = new width
	 * ry = y position on terminal
	 */

	if (!tty_is_visible(tty, ctx, px, py, nx, 1))
		return (0);
	*ry = ctx->yoff + py - ctx->woy;

	if (xoff >= (int)ctx->wox && xoff + nx <= ctx->wox + ctx->wsx) {
		/* All visible. */
		*i = 0;
		*x = ctx->xoff + px - ctx->wox;
		*rx = nx;
	} else if (xoff < (int)ctx->wox && xoff + nx > ctx->wox + ctx->wsx) {
		/* Both left and right not visible. */
		*i = ctx->wox - xoff;
		*x = ctx->xoff - ctx->rxoff;
		*rx = ctx->wsx;
	} else if (xoff < (int)ctx->wox) {
		/* Left not visible. */
		*i = ctx->wox - xoff;
		*x = ctx->xoff - ctx->rxoff;
		*rx = nx - *i;
	} else {
		/* Right not visible. */
		*i = 0;
		*x = (ctx->xoff + px) - ctx->wox;
		*rx = ctx->wox + ctx->wsx - xoff;
	}
	if (*rx > nx)
		fatalx("%s: x too big, %u > %u", __func__, *rx, nx);

	return (1);
}

/* Clear a line. */
void
tty_clear_line(struct tty *tty, const struct grid_cell *gc,
    const struct tty_style_ctx *style_ctx, u_int py, u_int px, u_int nx,
    int wrapped)
{
	struct client		*c = tty->client;
	enum tty_code_code	 code;

	log_debug("%s: %s, %u at %u,%u", __func__, c->name, nx, px, py);

	/* Nothing to clear. */
	if (nx == 0)
		return;

	tty_attributes(tty, gc, style_ctx);

	/* Erase sequences preserve the background but discard other styles. */
	if (wrapped ||
	    nx < 10 ||
	    tty->cell.attr != 0 ||
	    tty->cell.link != 0 ||
	    tty_fake_bce(tty, style_ctx->defaults, gc->bg))
		goto spaces;
	if (px + nx >= tty->sx && tty_term_has(tty->term, TTYC_EL)) {
		/* Off the end of the line, use EL if available. */
		code = TTYC_EL;
	} else if (px == 0 && tty_term_has(tty->term, TTYC_EL1)) {
		/* At the start of the line, use EL1. */
		code = TTYC_EL1;
	} else if (tty_term_has(tty->term, TTYC_ECH)) {
		/* Section of line. Use ECH if possible. */
		code = TTYC_ECH;
	} else
		goto spaces;

	if (code == TTYC_EL1)
		px += nx - 1;
	tty_cursor(tty, px, py);
	if (code == TTYC_ECH)
		tty_putcode_i(tty, code, nx);
	else
		tty_putcode(tty, code);
	return;

spaces:
	/* Couldn't use an escape sequence, use spaces. */
	if (px != 0 || !wrapped)
		tty_cursor(tty, px, py);
	tty_repeat_space(tty, nx);
}

/* Clear a line, adjusting to visible part of pane. */
static void
tty_clear_pane_line(struct tty *tty, const struct tty_ctx *ctx, u_int py,
    u_int px, u_int nx, u_int bg)
{
	struct client		*c = tty->client;
	struct grid_cell	 gc;
	u_int			 l, x, rx, ry;

	log_debug("%s: %s, %u at %u,%u", __func__, c->name, nx, px, py);

	if (tty_clamp_line(tty, ctx, px, py, nx, &l, &x, &rx, &ry)) {
		memcpy(&gc, &grid_default_cell, sizeof gc);
		gc.bg = bg;
		tty_clear_line(tty, &gc, &ctx->style_ctx, ry, x, rx, 0);
	}
}

/* Clamp area position to visible part of pane. */
static int
tty_clamp_area(struct tty *tty, const struct tty_ctx *ctx, u_int px, u_int py,
    u_int nx, u_int ny, u_int *i, u_int *j, u_int *x, u_int *y, u_int *rx,
    u_int *ry)
{
	u_int	xoff = ctx->rxoff + px, yoff = ctx->ryoff + py;

	if (!tty_is_visible(tty, ctx, px, py, nx, ny))
		return (0);

	if (xoff >= ctx->wox && xoff + nx <= ctx->wox + ctx->wsx) {
		/* All visible. */
		*i = 0;
		*x = ctx->xoff + px - ctx->wox;
		*rx = nx;
	} else if (xoff < ctx->wox && xoff + nx > ctx->wox + ctx->wsx) {
		/* Both left and right not visible. */
		*i = ctx->wox - xoff;
		*x = ctx->xoff - ctx->rxoff;
		*rx = ctx->wsx;
	} else if (xoff < ctx->wox) {
		/* Left not visible. */
		*i = ctx->wox - xoff;
		*x = ctx->xoff - ctx->rxoff;
		*rx = nx - *i;
	} else {
		/* Right not visible. */
		*i = 0;
		*x = (ctx->xoff + px) - ctx->wox;
		*rx = ctx->wox + ctx->wsx - xoff;
	}
	if (*rx > nx)
		fatalx("%s: x too big, %u > %u", __func__, *rx, nx);

	/*
	 * yoff is in window coordinates; ctx->yoff - ctx->ryoff is the number
	 * of status lines above the window on the terminal.
	 */
	if (yoff >= ctx->woy && yoff + ny <= ctx->woy + ctx->wsy) {
		/* All visible. */
		*j = 0;
		*y = ctx->yoff + py - ctx->woy;
		*ry = ny;
	} else if (yoff < ctx->woy && yoff + ny > ctx->woy + ctx->wsy) {
		/* Both top and bottom not visible. */
		*j = ctx->woy - yoff;
		*y = ctx->yoff - ctx->ryoff;
		*ry = ctx->wsy;
	} else if (yoff < ctx->woy) {
		/* Top not visible. */
		*j = ctx->woy - yoff;
		*y = ctx->yoff - ctx->ryoff;
		*ry = ny - *j;
	} else {
		/* Bottom not visible. */
		*j = 0;
		*y = (ctx->yoff + py) - ctx->woy;
		*ry = ctx->woy + ctx->wsy - yoff;
	}
	if (*ry > ny)
		fatalx("%s: y too big, %u > %u", __func__, *ry, ny);

	return (1);
}

/* Clear an area, adjusting to visible part of pane. */
static void
tty_clear_area(struct tty *tty, const struct tty_ctx *ctx, u_int py,
    u_int ny, u_int px, u_int nx, u_int bg)
{
	struct client		*c = tty->client;
	const struct grid_cell	*defaults = &ctx->defaults;
	struct grid_cell	 gc;
	u_int			 yy;
	char			 tmp[64];

	log_debug("%s: %s, %u,%u at %u,%u", __func__, c->name, nx, ny, px, py);

	/* Nothing to clear. */
	if (nx == 0 || ny == 0)
		return;

	/* If BCE is available, can try to clear as a region. */
	if (!tty_fake_bce(tty, defaults, bg)) {
		/* Use ED if clearing off the bottom of the terminal. */
		if (px == 0 &&
		    px + nx >= tty->sx &&
		    py + ny >= tty->sy &&
		    tty_term_has(tty->term, TTYC_ED)) {
			tty_cursor(tty, 0, py);
			tty_putcode(tty, TTYC_ED);
			return;
		}

		/*
		 * On VT420 compatible terminals we can use DECFRA if the
		 * background colour isn't default (because it doesn't work
		 * after SGR 0).
		 */
		if ((tty->term->flags & TERM_DECFRA) && !COLOUR_DEFAULT(bg)) {
			xsnprintf(tmp, sizeof tmp, "\033[32;%u;%u;%u;%u$x",
			    py + 1, px + 1, py + ny, px + nx);
			tty_puts(tty, tmp);
			return;
		}

		/* Full lines can be scrolled away to clear them. */
		if (px == 0 &&
		    px + nx >= tty->sx &&
		    ny > 2 &&
		    tty_term_has(tty->term, TTYC_CSR) &&
		    tty_term_has(tty->term, TTYC_INDN)) {
			tty_region(tty, py, py + ny - 1);
			tty_margin_off(tty);
			tty_putcode_i(tty, TTYC_INDN, ny);
			return;
		}

		/*
		 * If margins are supported, can just scroll the area off to
		 * clear it.
		 */
		if (nx > 2 &&
		    ny > 2 &&
		    tty_term_has(tty->term, TTYC_CSR) &&
		    tty_use_margin(tty) &&
		    tty_term_has(tty->term, TTYC_INDN)) {
			tty_region(tty, py, py + ny - 1);
			tty_margin(tty, px, px + nx - 1);
			tty_putcode_i(tty, TTYC_INDN, ny);
			return;
		}
	}

	/* Couldn't use an escape sequence, loop over the lines. */
	memcpy(&gc, &grid_default_cell, sizeof gc);
	gc.bg = bg;
	for (yy = py; yy < py + ny; yy++)
		tty_clear_line(tty, &gc, &ctx->style_ctx, yy, px, nx, 0);
}

/* Clear an area in a pane. */
static void
tty_clear_pane_area(struct tty *tty, const struct tty_ctx *ctx, u_int py,
    u_int ny, u_int px, u_int nx, u_int bg)
{
	u_int	i, j, x, y, rx, ry;

	if (tty_clamp_area(tty, ctx, px, py, nx, ny, &i, &j, &x, &y, &rx, &ry))
		tty_clear_area(tty, ctx, y, ry, x, rx, bg);
}

/* Redraw a line of a screen at py. */
static void
tty_draw_pane(struct tty *tty, const struct tty_ctx *ctx, u_int py)
{
	struct screen		*s = ctx->s;
	u_int			 nx = ctx->sx, i, x, rx, ry;

	log_debug("%s: %s %u", __func__, tty->client->name, py);

	if (~ctx->flags & TTY_CTX_WINDOW_BIGGER) {
		tty_draw_line(tty, s, 0, py, nx, ctx->xoff, ctx->yoff + py,
		    &ctx->style_ctx);
		return;
	}
	if (tty_clamp_line(tty, ctx, 0, py, nx, &i, &x, &rx, &ry))
		tty_draw_line(tty, s, i, py, rx, x, ry, &ctx->style_ctx);
}

void
tty_cmd_redrawline(struct tty *tty, const struct tty_ctx *ctx)
{
	u_int			 i, x, rx, ry;

	if (tty_clamp_line(tty, ctx, ctx->ocx, ctx->ocy, ctx->n,
	    &i, &x, &rx, &ry))
		tty_draw_line(tty, ctx->s, ctx->ocx + i, ctx->ocy, rx, x, ry,
		    &ctx->style_ctx);
}

/* Check if character needs to be mapped for codeset. */
const struct grid_cell *
tty_check_codeset(struct tty *tty, const struct grid_cell *gc)
{
	static struct grid_cell	new;
	int			c;

	/* Characters less than 0x7f are always fine, no matter what. */
	if (gc->data.size == 1 && *gc->data.data < 0x7f)
		return (gc);
	if (gc->flags & GRID_FLAG_TAB)
		return (gc);

	/* UTF-8 terminal and a UTF-8 character - fine. */
	if (tty->client->flags & CLIENT_UTF8)
		return (gc);
	memcpy(&new, gc, sizeof new);

	/* See if this can be mapped to an ACS character. */
	c = tty_acs_reverse_get(tty, gc->data.data, gc->data.size);
	if (c != -1 && gc->data.width == 1) {
		utf8_set(&new.data, c);
		new.attr |= GRID_ATTR_CHARSET;
		return (&new);
	}

	/* Replace by the right number of underscores. */
	new.data.size = gc->data.width;
	if (new.data.size > UTF8_SIZE)
		new.data.size = UTF8_SIZE;
	memset(new.data.data, '_', new.data.size);
	return (&new);
}

void
tty_sync_start(struct tty *tty)
{
	if (tty->flags & TTY_BLOCK)
		return;
	if (tty->flags & TTY_SYNCING)
		return;
	tty->flags |= TTY_SYNCING;
	tty->sync_offset = EVBUFFER_LENGTH(tty->out);

	if (tty_term_has(tty->term, TTYC_SYNC)) {
		log_debug("%s sync start", tty->client->name);
		tty_putcode_i(tty, TTYC_SYNC, 1);
	}
}

void
tty_sync_end(struct tty *tty)
{
	if (tty->flags & TTY_BLOCK)
		return;
	if (~tty->flags & TTY_SYNCING)
		return;
	tty->flags &= ~TTY_SYNCING;

	if (tty_term_has(tty->term, TTYC_SYNC)) {
		log_debug("%s sync end", tty->client->name);
		tty_putcode_i(tty, TTYC_SYNC, 2);
	}
}

static int
tty_client_ready(const struct tty_ctx *ctx, struct client *c)
{
	if (c->session == NULL || c->tty.term == NULL)
		return (0);
	if (c->flags & CLIENT_SUSPENDED)
		return (0);

	/*
	 * If invisible panes are allowed (used for passthrough), don't care if
	 * redrawing or frozen.
	 */
	if (ctx->flags & TTY_CTX_INVISIBLE_PANES)
		return (1);

	if (c->flags & CLIENT_REDRAWWINDOW)
		return (0);
	if (c->tty.flags & TTY_FREEZE)
		return (0);
	return (1);
}

void
tty_write(void (*cmdfn)(struct tty *, const struct tty_ctx *),
    struct tty_ctx *ctx)
{
	struct client	*c;
	int		 state;

	if (ctx->set_client_cb == NULL)
		return;
	TAILQ_FOREACH(c, &clients, entry) {
		if (tty_client_ready(ctx, c)) {
			state = ctx->set_client_cb(ctx, c);
			if (state == -1)
				break;
			if (state == 0)
				continue;
			cmdfn(&c->tty, ctx);
		}
	}
}

void
tty_cmd_insertcharacter(struct tty *tty, const struct tty_ctx *ctx)
{
	if ((ctx->flags & TTY_CTX_WINDOW_BIGGER) ||
	    !tty_full_width(tty, ctx) ||
	    tty_fake_bce(tty, &ctx->defaults, ctx->bg) ||
	    (!tty_term_has(tty->term, TTYC_ICH) &&
	    !tty_term_has(tty->term, TTYC_ICH1))) {
		tty_draw_pane(tty, ctx, ctx->ocy);
		return;
	}

	tty_default_attributes(tty, ctx->bg, &ctx->style_ctx);

	tty_cursor_pane(tty, ctx, ctx->ocx, ctx->ocy);

	tty_emulate_repeat(tty, TTYC_ICH, TTYC_ICH1, ctx->n);
}

void
tty_cmd_deletecharacter(struct tty *tty, const struct tty_ctx *ctx)
{
	if ((ctx->flags & TTY_CTX_WINDOW_BIGGER) ||
	    !tty_full_width(tty, ctx) ||
	    tty_fake_bce(tty, &ctx->defaults, ctx->bg) ||
	    (!tty_term_has(tty->term, TTYC_DCH) &&
	    !tty_term_has(tty->term, TTYC_DCH1))) {
		tty_draw_pane(tty, ctx, ctx->ocy);
		return;
	}

	tty_default_attributes(tty, ctx->bg, &ctx->style_ctx);

	tty_cursor_pane(tty, ctx, ctx->ocx, ctx->ocy);

	tty_emulate_repeat(tty, TTYC_DCH, TTYC_DCH1, ctx->n);
}

void
tty_cmd_clearcharacter(struct tty *tty, const struct tty_ctx *ctx)
{
	tty_clear_pane_line(tty, ctx, ctx->ocy, ctx->ocx, ctx->n, ctx->bg);
}

void
tty_cmd_insertline(struct tty *tty, const struct tty_ctx *ctx)
{
	if ((ctx->flags & TTY_CTX_WINDOW_BIGGER) ||
	    !tty_full_width(tty, ctx) ||
	    tty_fake_bce(tty, &ctx->defaults, ctx->bg) ||
	    !tty_term_has(tty->term, TTYC_CSR) ||
	    !tty_term_has(tty->term, TTYC_IL1) ||
	    ctx->sx == 1 ||
	    ctx->sy == 1) {
		tty_redraw_region(tty, ctx);
		return;
	}

	tty_default_attributes(tty, ctx->bg, &ctx->style_ctx);

	tty_region_pane(tty, ctx, ctx->orupper, ctx->orlower);
	tty_margin_off(tty);
	tty_cursor_pane(tty, ctx, ctx->ocx, ctx->ocy);

	tty_emulate_repeat(tty, TTYC_IL, TTYC_IL1, ctx->n);
	tty->cx = tty->cy = UINT_MAX;
}

void
tty_cmd_deleteline(struct tty *tty, const struct tty_ctx *ctx)
{
	if ((ctx->flags & TTY_CTX_WINDOW_BIGGER) ||
	    !tty_full_width(tty, ctx) ||
	    tty_fake_bce(tty, &ctx->defaults, ctx->bg) ||
	    !tty_term_has(tty->term, TTYC_CSR) ||
	    !tty_term_has(tty->term, TTYC_DL1) ||
	    ctx->sx == 1 ||
	    ctx->sy == 1) {
		tty_redraw_region(tty, ctx);
		return;
	}

	tty_default_attributes(tty, ctx->bg, &ctx->style_ctx);

	tty_region_pane(tty, ctx, ctx->orupper, ctx->orlower);
	tty_margin_off(tty);
	tty_cursor_pane(tty, ctx, ctx->ocx, ctx->ocy);

	tty_emulate_repeat(tty, TTYC_DL, TTYC_DL1, ctx->n);
	tty->cx = tty->cy = UINT_MAX;
}

void
tty_cmd_clearline(struct tty *tty, const struct tty_ctx *ctx)
{
	tty_clear_pane_line(tty, ctx, ctx->ocy, 0, ctx->sx, ctx->bg);
}

void
tty_cmd_clearendofline(struct tty *tty, const struct tty_ctx *ctx)
{
	u_int	nx = ctx->sx - ctx->ocx;

	tty_clear_pane_line(tty, ctx, ctx->ocy, ctx->ocx, nx, ctx->bg);
}

void
tty_cmd_clearstartofline(struct tty *tty, const struct tty_ctx *ctx)
{
	tty_clear_pane_line(tty, ctx, ctx->ocy, 0, ctx->ocx + 1, ctx->bg);
}

void
tty_cmd_reverseindex(struct tty *tty, const struct tty_ctx *ctx)
{
	if (ctx->ocy != ctx->orupper)
		return;

	if ((ctx->flags & TTY_CTX_WINDOW_BIGGER) ||
	    (!tty_full_width(tty, ctx) && !tty_use_margin(tty)) ||
	    tty_fake_bce(tty, &ctx->defaults, 8) ||
	    !tty_term_has(tty->term, TTYC_CSR) ||
	    (!tty_term_has(tty->term, TTYC_RI) &&
	    !tty_term_has(tty->term, TTYC_RIN)) ||
	    ctx->sx == 1 ||
	    ctx->sy == 1) {
		redraw_scroll_result(tty, ctx, 1);
		tty_redraw_region(tty, ctx);
		return;
	}

	redraw_scroll_result(tty, ctx, 0);
	tty_default_attributes(tty, ctx->bg, &ctx->style_ctx);

	tty_region_pane(tty, ctx, ctx->orupper, ctx->orlower);
	tty_margin_pane(tty, ctx);
	tty_cursor_pane(tty, ctx, ctx->ocx, ctx->orupper);

	if (tty_term_has(tty->term, TTYC_RI))
		tty_putcode(tty, TTYC_RI);
	else
		tty_putcode_i(tty, TTYC_RIN, 1);
#ifdef ENABLE_IMAGES
	image_scroll(tty, ctx->xoff, ctx->yoff + ctx->orupper, ctx->sx,
	    ctx->orlower - ctx->orupper + 1, -1);
#endif
}

void
tty_cmd_linefeed(struct tty *tty, const struct tty_ctx *ctx)
{
	if (ctx->ocy != ctx->orlower)
		return;

	if ((ctx->flags & TTY_CTX_WINDOW_BIGGER) ||
	    (!tty_full_width(tty, ctx) && !tty_use_margin(tty)) ||
	    tty_fake_bce(tty, &ctx->defaults, 8) ||
	    !tty_term_has(tty->term, TTYC_CSR) ||
	    ctx->sx == 1 ||
	    ctx->sy == 1) {
		redraw_scroll_result(tty, ctx, 1);
		tty_redraw_region(tty, ctx);
		return;
	}

	redraw_scroll_result(tty, ctx, 0);
	tty_default_attributes(tty, ctx->bg, &ctx->style_ctx);

	tty_region_pane(tty, ctx, ctx->orupper, ctx->orlower);
	tty_margin_pane(tty, ctx);

	/*
	 * If we want to wrap a pane while using margins, the cursor needs to
	 * be exactly on the right of the region. If the cursor is entirely off
	 * the edge - move it back to the right. Some terminals are funny about
	 * this and insert extra spaces, so only use the right if margins are
	 * enabled.
	 */
	if (ctx->xoff + ctx->ocx > tty->rright) {
		if (!tty_use_margin(tty))
			tty_cursor(tty, 0, ctx->yoff + ctx->ocy);
		else
			tty_cursor(tty, tty->rright, ctx->yoff + ctx->ocy);
	} else
		tty_cursor_pane(tty, ctx, ctx->ocx, ctx->ocy);

	tty_putc(tty, '\n');
#ifdef ENABLE_IMAGES
	image_scroll(tty, ctx->xoff, ctx->yoff + ctx->orupper, ctx->sx,
	    ctx->orlower - ctx->orupper + 1, 1);
#endif
}

void
tty_cmd_scrollup(struct tty *tty, const struct tty_ctx *ctx)
{
	u_int			 i;

	if ((ctx->flags & TTY_CTX_WINDOW_BIGGER) ||
	    (!tty_full_width(tty, ctx) && !tty_use_margin(tty)) ||
	    tty_fake_bce(tty, &ctx->defaults, 8) ||
	    !tty_term_has(tty->term, TTYC_CSR) ||
	    ctx->sx == 1 ||
	    ctx->sy == 1) {
		redraw_scroll_result(tty, ctx, 1);
		tty_redraw_region(tty, ctx);
		return;
	}

	redraw_scroll_result(tty, ctx, 0);
	tty_default_attributes(tty, ctx->bg, &ctx->style_ctx);

	tty_region_pane(tty, ctx, ctx->orupper, ctx->orlower);
	tty_margin_pane(tty, ctx);

	if (ctx->n == 1 || !tty_term_has(tty->term, TTYC_INDN)) {
		if (!tty_use_margin(tty))
			tty_cursor(tty, 0, tty->rlower);
		else
			tty_cursor(tty, tty->rright, tty->rlower);
		for (i = 0; i < ctx->n; i++)
			tty_putc(tty, '\n');
	} else {
		if (tty->cy == UINT_MAX)
			tty_cursor(tty, 0, 0);
		else
			tty_cursor(tty, 0, tty->cy);
		tty_putcode_i(tty, TTYC_INDN, ctx->n);
	}
#ifdef ENABLE_IMAGES
	image_scroll(tty, ctx->xoff, ctx->yoff + ctx->orupper, ctx->sx,
	    ctx->orlower - ctx->orupper + 1, ctx->n);
#endif
}

void
tty_cmd_scrolldown(struct tty *tty, const struct tty_ctx *ctx)
{
	u_int		 i;

	if ((ctx->flags & TTY_CTX_WINDOW_BIGGER) ||
	    (!tty_full_width(tty, ctx) && !tty_use_margin(tty)) ||
	    tty_fake_bce(tty, &ctx->defaults, 8) ||
	    !tty_term_has(tty->term, TTYC_CSR) ||
	    (!tty_term_has(tty->term, TTYC_RI) &&
	    !tty_term_has(tty->term, TTYC_RIN)) ||
	    ctx->sx == 1 ||
	    ctx->sy == 1) {
		redraw_scroll_result(tty, ctx, 1);
		tty_redraw_region(tty, ctx);
		return;
	}

	redraw_scroll_result(tty, ctx, 0);
	tty_default_attributes(tty, ctx->bg, &ctx->style_ctx);

	tty_region_pane(tty, ctx, ctx->orupper, ctx->orlower);
	tty_margin_pane(tty, ctx);
	tty_cursor_pane(tty, ctx, ctx->ocx, ctx->orupper);

	if (tty_term_has(tty->term, TTYC_RIN))
		tty_putcode_i(tty, TTYC_RIN, ctx->n);
	else {
		for (i = 0; i < ctx->n; i++)
			tty_putcode(tty, TTYC_RI);
	}
#ifdef ENABLE_IMAGES
	image_scroll(tty, ctx->xoff, ctx->yoff + ctx->orupper, ctx->sx,
	    ctx->orlower - ctx->orupper + 1, -(int)ctx->n);
#endif
}

void
tty_cmd_clearendofscreen(struct tty *tty, const struct tty_ctx *ctx)
{
	u_int	px, py, nx, ny;

	tty_default_attributes(tty, ctx->bg, &ctx->style_ctx);

	tty_region_pane(tty, ctx, 0, ctx->sy - 1);
	tty_margin_off(tty);

	px = 0;
	nx = ctx->sx;
	py = ctx->ocy + 1;
	ny = ctx->sy - ctx->ocy - 1;

	tty_clear_pane_area(tty, ctx, py, ny, px, nx, ctx->bg);

	px = ctx->ocx;
	nx = ctx->sx - ctx->ocx;
	py = ctx->ocy;

	tty_clear_pane_line(tty, ctx, py, px, nx, ctx->bg);
}

void
tty_cmd_clearstartofscreen(struct tty *tty, const struct tty_ctx *ctx)
{
	u_int	px, py, nx, ny;

	tty_default_attributes(tty, ctx->bg, &ctx->style_ctx);

	tty_region_pane(tty, ctx, 0, ctx->sy - 1);
	tty_margin_off(tty);

	px = 0;
	nx = ctx->sx;
	py = 0;
	ny = ctx->ocy;

	tty_clear_pane_area(tty, ctx, py, ny, px, nx, ctx->bg);

	px = 0;
	nx = ctx->ocx + 1;
	py = ctx->ocy;

	tty_clear_pane_line(tty, ctx, py, px, nx, ctx->bg);
}

void
tty_cmd_clearscreen(struct tty *tty, const struct tty_ctx *ctx)
{
	u_int	px, py, nx, ny;

	tty_default_attributes(tty, ctx->bg, &ctx->style_ctx);

	tty_region_pane(tty, ctx, 0, ctx->sy - 1);
	tty_margin_off(tty);

	px = 0;
	nx = ctx->sx;
	py = 0;
	ny = ctx->sy;

	tty_clear_pane_area(tty, ctx, py, ny, px, nx, ctx->bg);
}

void
tty_cmd_alignmenttest(struct tty *tty, const struct tty_ctx *ctx)
{
	u_int		 i, j;

	if (ctx->flags & TTY_CTX_WINDOW_BIGGER) {
		ctx->redraw_cb(ctx, 0, ctx->sy);
		return;
	}

	tty_attributes(tty, &grid_default_cell, &ctx->style_ctx);

	tty_region_pane(tty, ctx, 0, ctx->sy - 1);
	tty_margin_off(tty);

	for (j = 0; j < ctx->sy; j++) {
		tty_cursor_pane(tty, ctx, 0, j);
		for (i = 0; i < ctx->sx; i++)
			tty_putc(tty, 'E');
	}
}

void
tty_cmd_cell(struct tty *tty, const struct tty_ctx *ctx)
{
	if (!tty_is_visible(tty, ctx, ctx->ocx, ctx->ocy, 1, 1))
		return;

	if (ctx->xoff + ctx->ocx - ctx->wox > tty->sx - 1 &&
	    ctx->ocy == ctx->orlower &&
	    tty_full_width(tty, ctx))
		tty_region_pane(tty, ctx, ctx->orupper, ctx->orlower);

	tty_margin_off(tty);
	if (ctx->flags & TTY_CTX_CELL_INVALIDATE)
		tty->cx = tty->cy = UINT_MAX;
	tty_cursor_pane_unless_wrap(tty, ctx, ctx->ocx, ctx->ocy);

	tty_cell(tty, ctx->cell, &ctx->style_ctx);

	if (ctx->flags & TTY_CTX_CELL_INVALIDATE)
		tty->cx = tty->cy = UINT_MAX;
}

void
tty_cmd_cells(struct tty *tty, const struct tty_ctx *ctx)
{
	const char		*cp = ctx->data.data;
	size_t			 n = ctx->data.size;

	if (!tty_is_visible(tty, ctx, ctx->ocx, ctx->ocy, n, 1))
		return;

	if ((ctx->flags & TTY_CTX_WINDOW_BIGGER) &&
	    (ctx->rxoff + ctx->ocx < ctx->wox ||
	    ctx->rxoff + ctx->ocx + n > ctx->wox + ctx->wsx)) {
		if ((~ctx->flags & TTY_CTX_WRAPPED) ||
		    !tty_full_width(tty, ctx) ||
		    (tty->term->flags & TERM_NOAM) ||
		    ctx->xoff + ctx->ocx != 0 ||
		    ctx->yoff + ctx->ocy != tty->cy + 1 ||
		    tty->cx < tty->sx ||
		    tty->cy == tty->rlower)
			tty_draw_pane(tty, ctx, ctx->ocy);
		else
			ctx->redraw_cb(ctx, ctx->ocy, 1);
		return;
	}

	tty_margin_off(tty);
	tty_cursor_pane_unless_wrap(tty, ctx, ctx->ocx, ctx->ocy);
	tty_attributes(tty, ctx->cell, &ctx->style_ctx);
	tty_putn(tty, cp, n, n);
}

void
tty_cmd_setselection(struct tty *tty, const struct tty_ctx *ctx)
{
	tty_set_selection(tty, ctx->sel.clip, ctx->sel.data, ctx->sel.size);
}

void
tty_set_selection(struct tty *tty, const char *clip, const char *buf,
    size_t len)
{
	struct tty_clipboard_query	*q;
	char				*encoded;
	size_t				 size;

	if (~tty->flags & TTY_STARTED)
		return;
	if (!tty_term_has(tty->term, TTYC_MS))
		return;

	size = 4 * ((len + 2) / 3) + 1; /* storage for base64 */
	encoded = xmalloc(size);

	b64_ntop(buf, len, encoded, size);
	tty->flags |= TTY_NOBLOCK;
	tty_putcode_ss(tty, TTYC_MS, clip, encoded);
	if ((q = TAILQ_FIRST(&tty->clipboard_queries)) != NULL)
		q->sealed = 1;

	free(encoded);
}

void
tty_cmd_rawstring(struct tty *tty, const struct tty_ctx *ctx)
{
	tty->flags |= TTY_NOBLOCK;
	tty_add(tty, ctx->data.data, ctx->data.size);
	tty_invalidate(tty);
}

void
tty_cmd_syncstart(struct tty *tty, const struct tty_ctx *ctx)
{
	if (ctx->flags & TTY_CTX_SYNC)
		tty_sync_start(tty);
}

void
tty_cell(struct tty *tty, const struct grid_cell *gc,
    const struct tty_style_ctx *style_ctx)
{
	const struct grid_cell	*gcp;

	/* Skip last character if terminal is stupid. */
	if ((tty->term->flags & TERM_NOAM) &&
	    tty->cy == tty->sy - 1 &&
	    tty->cx == tty->sx - 1)
		return;

	/* If this is a padding character, do nothing. */
	if (gc->flags & GRID_FLAG_PADDING)
		return;

	/* Check the output codeset and apply attributes. */
	gcp = tty_check_codeset(tty, gc);
	tty_attributes(tty, gcp, style_ctx);

	/* If it is a single character, write with putc to handle ACS. */
	if (gcp->data.size == 1) {
		if (*gcp->data.data < 0x20 || *gcp->data.data == 0x7f)
			return;
		tty_putc(tty, *gcp->data.data);
		return;
	}

	/* Write the data. */
	tty_putn(tty, gcp->data.data, gcp->data.size, gcp->data.width);
}

void
tty_reset(struct tty *tty)
{
	struct grid_cell	*gc = &tty->cell;

	if (!grid_cells_equal(gc, &grid_default_cell)) {
		if (gc->link != 0)
			tty_putcode_ss(tty, TTYC_HLS, "", "");
		if ((gc->attr & GRID_ATTR_CHARSET) && tty_acs_needed(tty))
			tty_putcode(tty, TTYC_RMACS);
		tty_putcode(tty, TTYC_SGR0);
		memcpy(gc, &grid_default_cell, sizeof *gc);
	}
	memcpy(&tty->last_cell, &grid_default_cell, sizeof tty->last_cell);
}

void
tty_invalidate(struct tty *tty)
{
	memcpy(&tty->cell, &grid_default_cell, sizeof tty->cell);
	memcpy(&tty->last_cell, &grid_default_cell, sizeof tty->last_cell);

	tty->cx = tty->cy = UINT_MAX;
	tty->rupper = tty->rleft = UINT_MAX;
	tty->rlower = tty->rright = UINT_MAX;

	if (tty->flags & TTY_STARTED) {
		if (tty_use_margin(tty))
			tty_putcode(tty, TTYC_ENMG);
		tty_putcode(tty, TTYC_SGR0);

		tty->mode = ALL_MODES;
		tty_update_mode(tty, MODE_CURSOR, NULL);

		tty_cursor(tty, 0, 0);
		tty_region_off(tty);
		tty_margin_off(tty);
	} else
		tty->mode = MODE_CURSOR;
}

/* Turn off margin. */
void
tty_region_off(struct tty *tty)
{
	tty_region(tty, 0, tty->sy - 1);
}

/* Set region inside pane. */
static void
tty_region_pane(struct tty *tty, const struct tty_ctx *ctx, u_int rupper,
    u_int rlower)
{
	tty_region(tty, ctx->yoff + rupper - ctx->woy,
	    ctx->yoff + rlower - ctx->woy);
}

/* Set region at absolute position. */
static void
tty_region(struct tty *tty, u_int rupper, u_int rlower)
{
	if (tty->rlower == rlower && tty->rupper == rupper)
		return;
	if (!tty_term_has(tty->term, TTYC_CSR))
		return;

	tty->rupper = rupper;
	tty->rlower = rlower;

	/*
	 * Some terminals (such as PuTTY) do not correctly reset the cursor to
	 * 0,0 if it is beyond the last column (they do not reset their wrap
	 * flag so further output causes a line feed). As a workaround, do an
	 * explicit move to 0 first.
	 */
	if (tty->cx >= tty->sx) {
		if (tty->cy == UINT_MAX)
			tty_cursor(tty, 0, 0);
		else
			tty_cursor(tty, 0, tty->cy);
	}

	tty_putcode_ii(tty, TTYC_CSR, tty->rupper, tty->rlower);
	tty->cx = tty->cy = UINT_MAX;
}

/* Turn off margin. */
void
tty_margin_off(struct tty *tty)
{
	tty_margin(tty, 0, tty->sx - 1);
}

/* Set margin inside pane. */
static void
tty_margin_pane(struct tty *tty, const struct tty_ctx *ctx)
{
	u_int	xoff = ctx->xoff - ctx->rxoff;
	int	l, r;

	l = ctx->rxoff - ctx->wox;
	r = ctx->rxoff + ctx->sx - 1 - ctx->wox;

	if (l < 0)
		l = 0;
	if (l > (int)ctx->wsx)
		l = ctx->wsx;
	if (r < 0)
		r = 0;
	if (r > (int)ctx->wsx)
		r = ctx->wsx;

	tty_margin(tty, xoff + l, xoff + r);
}

/* Set margin at absolute position. */
static void
tty_margin(struct tty *tty, u_int rleft, u_int rright)
{
	if (!tty_use_margin(tty))
		return;
	if (tty->rleft == rleft && tty->rright == rright)
		return;

	tty_putcode_ii(tty, TTYC_CSR, tty->rupper, tty->rlower);

	tty->rleft = rleft;
	tty->rright = rright;

	if (rleft == 0 && rright == tty->sx - 1)
		tty_putcode(tty, TTYC_CLMG);
	else
		tty_putcode_ii(tty, TTYC_CMG, rleft, rright);
	tty->cx = tty->cy = UINT_MAX;
}

/*
 * Move the cursor, unless it would wrap itself when the next character is
 * printed.
 */
static void
tty_cursor_pane_unless_wrap(struct tty *tty, const struct tty_ctx *ctx,
    u_int cx, u_int cy)
{
	if ((~ctx->flags & TTY_CTX_WRAPPED) ||
	    !tty_full_width(tty, ctx) ||
	    (tty->term->flags & TERM_NOAM) ||
	    ctx->xoff + cx != 0 ||
	    ctx->yoff + cy != tty->cy + 1 ||
	    tty->cx < tty->sx ||
	    tty->cy == tty->rlower)
		tty_cursor_pane(tty, ctx, cx, cy);
	else
		log_debug("%s: will wrap at %u,%u", __func__, tty->cx, tty->cy);
}

/* Move cursor inside pane. */
static void
tty_cursor_pane(struct tty *tty, const struct tty_ctx *ctx, u_int cx, u_int cy)
{
	tty_cursor(tty, ctx->xoff + cx - ctx->wox, ctx->yoff + cy - ctx->woy);
}

/* Move cursor to absolute position. */
void
tty_cursor(struct tty *tty, u_int cx, u_int cy)
{
	struct tty_term	*term = tty->term;
	u_int		 thisx, thisy;
	int		 change;

	if (tty->flags & TTY_BLOCK)
		return;

	thisx = tty->cx;
	thisy = tty->cy;

	/*
	 * If in the automargin space, and want to be there, do not move.
	 * Otherwise, force the cursor to be in range (and complain).
	 */
	if (cx == thisx && cy == thisy && cx == tty->sx)
		return;
	if (cx > tty->sx - 1) {
		log_debug("%s: x too big %u > %u", __func__, cx, tty->sx - 1);
		cx = tty->sx - 1;
	}

	/* No change. */
	if (cx == thisx && cy == thisy)
		return;

	/* Currently at the very end of the line - use absolute movement. */
	if (thisx > tty->sx - 1)
		goto absolute;

	/* Move to home position (0, 0). */
	if (cx == 0 && cy == 0 && tty_term_has(term, TTYC_HOME)) {
		tty_putcode(tty, TTYC_HOME);
		goto out;
	}

	/* Zero on the next line. */
	if (cx == 0 && cy == thisy + 1 && thisy != tty->rlower &&
	    (!tty_use_margin(tty) || tty->rleft == 0)) {
		tty_putc(tty, '\r');
		tty_putc(tty, '\n');
		goto out;
	}

	/* Moving column or row. */
	if (cy == thisy) {
		/*
		 * Moving column only, row staying the same.
		 */

		/* To left edge. */
		if (cx == 0 && (!tty_use_margin(tty) || tty->rleft == 0)) {
			tty_putc(tty, '\r');
			goto out;
		}

		/* One to the left. */
		if (cx == thisx - 1 && tty_term_has(term, TTYC_CUB1)) {
			tty_putcode(tty, TTYC_CUB1);
			goto out;
		}

		/* One to the right. */
		if (cx == thisx + 1 && tty_term_has(term, TTYC_CUF1)) {
			tty_putcode(tty, TTYC_CUF1);
			goto out;
		}

		/* Calculate difference. */
		change = thisx - cx;	/* +ve left, -ve right */

		/*
		 * Use HPA if change is larger than absolute, otherwise move
		 * the cursor with CUB/CUF.
		 */
		if ((u_int) abs(change) > cx && tty_term_has(term, TTYC_HPA)) {
			tty_putcode_i(tty, TTYC_HPA, cx);
			goto out;
		} else if (change > 0 &&
		    tty_term_has(term, TTYC_CUB) &&
		    !tty_use_margin(tty)) {
			if (change == 2 && tty_term_has(term, TTYC_CUB1)) {
				tty_putcode(tty, TTYC_CUB1);
				tty_putcode(tty, TTYC_CUB1);
				goto out;
			}
			tty_putcode_i(tty, TTYC_CUB, change);
			goto out;
		} else if (change < 0 &&
		    tty_term_has(term, TTYC_CUF) &&
		    !tty_use_margin(tty)) {
			tty_putcode_i(tty, TTYC_CUF, -change);
			goto out;
		}
	} else if (cx == thisx) {
		/*
		 * Moving row only, column staying the same.
		 */

		/* One above. */
		if (thisy != tty->rupper &&
		    cy == thisy - 1 && tty_term_has(term, TTYC_CUU1)) {
			tty_putcode(tty, TTYC_CUU1);
			goto out;
		}

		/* One below. */
		if (thisy != tty->rlower &&
		    cy == thisy + 1 && tty_term_has(term, TTYC_CUD1)) {
			tty_putcode(tty, TTYC_CUD1);
			goto out;
		}

		/* Calculate difference. */
		change = thisy - cy;	/* +ve up, -ve down */

		/*
		 * Try to use VPA if change is larger than absolute or if this
		 * change would cross the scroll region, otherwise use CUU/CUD.
		 */
		if ((u_int) abs(change) > cy ||
		    (change < 0 && cy - change > tty->rlower) ||
		    (change > 0 && cy - change < tty->rupper)) {
			    if (tty_term_has(term, TTYC_VPA)) {
				    tty_putcode_i(tty, TTYC_VPA, cy);
				    goto out;
			    }
		} else if (change > 0 && tty_term_has(term, TTYC_CUU)) {
			tty_putcode_i(tty, TTYC_CUU, change);
			goto out;
		} else if (change < 0 && tty_term_has(term, TTYC_CUD)) {
			tty_putcode_i(tty, TTYC_CUD, -change);
			goto out;
		}
	}

absolute:
	/* Absolute movement. */
	tty_putcode_ii(tty, TTYC_CUP, cy, cx);

out:
	tty->cx = cx;
	tty->cy = cy;
}

static void
tty_hyperlink(struct tty *tty, const struct grid_cell *gc,
    struct hyperlinks *hl)
{
	const char	*uri, *id;

	if (gc->link == tty->cell.link)
		return;
	tty->cell.link = gc->link;

	if (hl == NULL)
		return;

	if (gc->link == 0 || !hyperlinks_get(hl, gc->link, &uri, NULL, &id))
		tty_putcode_ss(tty, TTYC_HLS, "", "");
	else
		tty_putcode_ss(tty, TTYC_HLS, id, uri);
}

static int
tty_dim_default_colour(struct tty *tty, int c, int foreground)
{
	enum client_theme	 theme;

	if (!COLOUR_DEFAULT(c))
		return (c);

	if (foreground && tty->fg != -1)
		return (tty->fg);
	if (!foreground && tty->bg != -1)
		return (tty->bg);

	theme = tty->client->theme;
	if (theme == THEME_DARK)
		return (foreground ? 7 : 0);
	if (theme == THEME_LIGHT)
		return (foreground ? 0 : 7);
	return (c);
}

static void
tty_check_ncv(struct tty *tty, struct grid_cell *gc)
{
	int	n;

	if (COLOUR_DEFAULT(gc->fg) && COLOUR_DEFAULT(gc->bg))
		return;

	n = tty_term_number(tty->term, TTYC_NCV);
	if (n & 2)
		gc->attr &= ~GRID_ATTR_ALL_UNDERSCORE;
	if (n & 4)
		gc->attr &= ~GRID_ATTR_REVERSE;
	if (n & 8)
		gc->attr &= ~GRID_ATTR_BLINK;
	if (n & 16)
		gc->attr &= ~GRID_ATTR_DIM;
	if (n & 32)
		gc->attr &= ~GRID_ATTR_BRIGHT;
	if (n & 64)
		gc->attr &= ~GRID_ATTR_HIDDEN;
	if (n & 256)
		gc->attr &= ~GRID_ATTR_CHARSET;
	if (n & 32768)
		gc->attr &= ~GRID_ATTR_ITALICS;
}

/* Append an SGR parameter. */
static char *
tty_attributes_append(char *s, u_int n)
{
	*s++ = '0' + n / 10;
	*s++ = '0' + n % 10;
	*s++ = ';';
	return (s);
}

/* Turn off attributes with an SGR sequence. */
static void
tty_attributes_off(struct tty *tty, u_int removed)
{
	char	buf[32], *s = buf;

	*s++ = '\033';
	*s++ = '[';

	if (removed & (GRID_ATTR_BRIGHT|GRID_ATTR_DIM)) {
		s = tty_attributes_append(s, 22);
		removed |= GRID_ATTR_BRIGHT|GRID_ATTR_DIM;
	}
	if (removed & GRID_ATTR_ALL_UNDERSCORE) {
		s = tty_attributes_append(s, 24);
		removed |= GRID_ATTR_ALL_UNDERSCORE;
	}

	if (removed & GRID_ATTR_ITALICS)
		s = tty_attributes_append(s, 23);
	if (removed & GRID_ATTR_BLINK)
		s = tty_attributes_append(s, 25);
	if (removed & GRID_ATTR_REVERSE)
		s = tty_attributes_append(s, 27);
	if (removed & GRID_ATTR_HIDDEN)
		s = tty_attributes_append(s, 28);
	if (removed & GRID_ATTR_STRIKETHROUGH)
		s = tty_attributes_append(s, 29);

	s[-1] = 'm';
	tty_add(tty, buf, s - buf);
	tty->cell.attr &= ~removed;
}

void
tty_attributes(struct tty *tty, const struct grid_cell *gc,
    const struct tty_style_ctx *style_ctx)
{
	struct tty_term		*term = tty->term;
	struct grid_cell	*tc = &tty->cell, gc2;
	struct colour_palette	*palette;
	int			 c, changed, reset = term->separate_reset;
	u_int			 removed;

	/* Use default style if not given. */
	if (style_ctx == NULL)
		style_ctx = &tty_default_style_ctx;
	palette = style_ctx->palette;

	/* Copy cell and update default colours. */
	memcpy(&gc2, gc, sizeof gc2);
	if (~gc->flags & GRID_FLAG_NOPALETTE) {
		if (gc2.fg == 8)
			gc2.fg = style_ctx->defaults->fg;
		if (gc2.bg == 8)
			gc2.bg = style_ctx->defaults->bg;
		if (palette != NULL) {
			/*
			 * If bold uses bright colours, look up the bright
			 * foreground before applying the palette and dimming.
			 */
			c = gc2.fg;
			if (c < 8 &&
			    gc2.attr & GRID_ATTR_BRIGHT &&
			    !tty_term_has(tty->term, TTYC_NOBR))
				c += 90;
			changed = colour_palette_get(palette, c);
			if (changed != -1)
				gc2.fg = changed;
			changed = colour_palette_get(palette, gc2.bg);
			if (changed != -1)
				gc2.bg = changed;
			changed = colour_palette_get(palette, gc2.us);
			if (changed != -1)
				gc2.us = changed;
		}
	}
	gc2.fg = tty_map_theme_colour(tty, gc2.fg);
	gc2.bg = tty_map_theme_colour(tty, gc2.bg);
	gc2.us = tty_map_theme_colour(tty, gc2.us);
	if (style_ctx->dim != 0) {
		gc2.fg = tty_dim_default_colour(tty, gc2.fg, 1);
		gc2.bg = tty_dim_default_colour(tty, gc2.bg, 0);
		changed = colour_dim(gc2.fg, style_ctx->dim);
		if (changed != -1)
			gc2.fg = changed;
		changed = colour_dim(gc2.bg, style_ctx->dim);
		if (changed != -1)
			gc2.bg = changed;
	}

	/* Ignore cell if it is the same as the last one. */
	if (gc2.attr == tty->last_cell.attr &&
	    gc2.fg == tty->last_cell.fg &&
	    gc2.bg == tty->last_cell.bg &&
	    gc2.us == tty->last_cell.us &&
		gc2.link == tty->last_cell.link)
		return;

	/*
	 * If no setab, try to use the reverse attribute as a best-effort for a
	 * non-default background. This is a bit of a hack but it doesn't do
	 * any serious harm and makes a couple of applications happier.
	 */
	if (!tty_term_has(tty->term, TTYC_SETAB)) {
		if (gc2.attr & GRID_ATTR_REVERSE) {
			if (gc2.fg != 7 && !COLOUR_DEFAULT(gc2.fg))
				gc2.attr &= ~GRID_ATTR_REVERSE;
		} else {
			if (gc2.bg != 0 && !COLOUR_DEFAULT(gc2.bg))
				gc2.attr |= GRID_ATTR_REVERSE;
		}
	}

	/* Fix up the colours if necessary. */
	tty_check_fg(tty, palette, &gc2);
	tty_check_bg(tty, palette, &gc2);
	tty_check_us(tty, palette, &gc2);
	tty_check_ncv(tty, &gc2);

	/* Use a full reset if required or to replace SGR 39 and 22. */
	removed = tc->attr & ~gc2.attr;
	if ((removed & ~reset) || (tc->us != gc2.us && gc2.us == 0))
		tty_reset(tty);
	else if ((removed & (GRID_ATTR_BRIGHT|GRID_ATTR_DIM)) &&
	    !COLOUR_DEFAULT(tc->fg) &&
	    COLOUR_DEFAULT(gc2.fg) &&
	    COLOUR_DEFAULT(gc2.bg) &&
	    COLOUR_DEFAULT(gc2.us) &&
	    gc2.attr == 0 &&
	    tc->link == 0)
		tty_reset(tty);

	/* Set the colours, which may also reset the attributes. */
	tty_colours(tty, &gc2);

	/* Clear any remaining attributes that are no longer needed. */
	removed &= tc->attr;
	if (removed != 0)
		tty_attributes_off(tty, removed);

	/* Filter out attribute bits already set. */
	changed = gc2.attr & ~tc->attr;
	tc->attr = gc2.attr;

	/* Set the attributes. */
	if (changed & GRID_ATTR_BRIGHT)
		tty_putcode(tty, TTYC_BOLD);
	if (changed & GRID_ATTR_DIM)
		tty_putcode(tty, TTYC_DIM);
	if (changed & GRID_ATTR_ITALICS)
		tty_putcode(tty, term->italics);
	if (changed & GRID_ATTR_ALL_UNDERSCORE) {
		if (changed & GRID_ATTR_UNDERSCORE)
			tty_putcode(tty, TTYC_SMUL);
		else if (changed & GRID_ATTR_UNDERSCORE_2)
			tty_putcode_i(tty, TTYC_SMULX, 2);
		else if (changed & GRID_ATTR_UNDERSCORE_3)
			tty_putcode_i(tty, TTYC_SMULX, 3);
		else if (changed & GRID_ATTR_UNDERSCORE_4)
			tty_putcode_i(tty, TTYC_SMULX, 4);
		else if (changed & GRID_ATTR_UNDERSCORE_5)
			tty_putcode_i(tty, TTYC_SMULX, 5);
	}
	if (changed & GRID_ATTR_BLINK)
		tty_putcode(tty, TTYC_BLINK);
	if (changed & GRID_ATTR_REVERSE) {
		if (tty_term_has(tty->term, TTYC_REV))
			tty_putcode(tty, TTYC_REV);
		else if (tty_term_has(tty->term, TTYC_SMSO))
			tty_putcode(tty, TTYC_SMSO);
	}
	if (changed & GRID_ATTR_HIDDEN)
		tty_putcode(tty, TTYC_INVIS);
	if (changed & GRID_ATTR_STRIKETHROUGH)
		tty_putcode(tty, TTYC_SMXX);
	if (changed & GRID_ATTR_OVERLINE)
		tty_putcode(tty, TTYC_SMOL);
	if ((changed & GRID_ATTR_CHARSET) &&
	    tty_acs_needed(tty) &&
	    tty_term_has(term, TTYC_ACSC))
		tty_putcode(tty, TTYC_SMACS);

	/* Set hyperlink if any. */
	tty_hyperlink(tty, gc, style_ctx->hyperlinks);

	memcpy(&tty->last_cell, &gc2, sizeof tty->last_cell);
}

static void
tty_colours(struct tty *tty, const struct grid_cell *gc)
{
	struct grid_cell	*tc = &tty->cell;

	/* No changes? Nothing is necessary. */
	if (gc->fg == tc->fg && gc->bg == tc->bg && gc->us == tc->us)
		return;

	/*
	 * Is either the default colour? This is handled specially because the
	 * best solution might be to reset both colours to default, in which
	 * case if only one is default need to fall onward to set the other
	 * colour.
	 */
	if (COLOUR_DEFAULT(gc->fg) || COLOUR_DEFAULT(gc->bg)) {
		/*
		 * If don't have AX, send sgr0. This resets both colours to
		 * default. Otherwise, try to set the default colour only as
		 * needed.
		 */
		if (!tty_term_flag(tty->term, TTYC_AX))
			tty_reset(tty);
		else {
			if (COLOUR_DEFAULT(gc->fg) && !COLOUR_DEFAULT(tc->fg)) {
				tty_puts(tty, "\033[39m");
				tc->fg = gc->fg;
			}
			if (COLOUR_DEFAULT(gc->bg) && !COLOUR_DEFAULT(tc->bg)) {
				tty_puts(tty, "\033[49m");
				tc->bg = gc->bg;
			}
		}
	}

	/* Set the foreground colour. */
	if (!COLOUR_DEFAULT(gc->fg) && gc->fg != tc->fg)
		tty_colours_fg(tty, gc);

	/*
	 * Set the background colour. This must come after the foreground as
	 * tty_colours_fg() can call tty_reset().
	 */
	if (!COLOUR_DEFAULT(gc->bg) && gc->bg != tc->bg)
		tty_colours_bg(tty, gc);

	/* Set the underscore colour. */
	if (gc->us != tc->us)
		tty_colours_us(tty, gc);
}

static int
tty_map_theme_colour(struct tty *tty, int colour)
{
	struct client	*c;
	u_int		 n;
	int		 m;

	if (~colour & COLOUR_FLAG_THEME)
		return (colour);

	n = colour & 0xff;
	if (n >= COLOUR_THEME_COUNT)
		return (8);
	if (tty == NULL || (c = tty->client) == NULL)
		return (8);

	m = c->theme_colours[n];
	if (m == -1 || (m & COLOUR_FLAG_THEME))
		return (8);
	return (m);
}

static void
tty_check_fg(struct tty *tty, struct colour_palette *palette,
    struct grid_cell *gc)
{
	u_char	r, g, b;
	u_int	colours;
	int	c;

	/*
	 * Perform substitution if this pane has a palette. If the bright
	 * attribute is set and Nobr is not present, use the bright entry in
	 * the palette by changing to the aixterm colour
	 */
	if (~gc->flags & GRID_FLAG_NOPALETTE) {
		c = gc->fg;
		if (c < 8 &&
		    gc->attr & GRID_ATTR_BRIGHT &&
		    !tty_term_has(tty->term, TTYC_NOBR))
			c += 90;
		if ((c = colour_palette_get(palette, c)) != -1)
			gc->fg = c;
	}
	gc->fg = tty_map_theme_colour(tty, gc->fg);

	/* Is this a 24-bit colour? */
	if (gc->fg & COLOUR_FLAG_RGB) {
		/* Not a 24-bit terminal? Translate to 256-colour palette. */
		if (tty->term->flags & TERM_RGBCOLOURS)
			return;
		colour_split_rgb(gc->fg, &r, &g, &b);
		gc->fg = colour_find_rgb(r, g, b);
	}

	/* How many colours does this terminal have? */
	if (tty->term->flags & TERM_256COLOURS)
		colours = 256;
	else
		colours = tty_term_number(tty->term, TTYC_COLORS);

	/* Is this a 256-colour colour? */
	if (gc->fg & COLOUR_FLAG_256) {
		/* And not a 256 colour mode? */
		if (colours >= 256)
			return;
		gc->fg = colour_256to16(gc->fg);
		if (~gc->fg & 8)
			return;
		gc->fg &= 7;
		if (colours >= 16)
			gc->fg += 90;
		else {
			/*
			 * Mapping to black-on-black or white-on-white is not
			 * much use, so change the foreground.
			 */
			if (gc->fg == 0 && gc->bg == 0)
				gc->fg = 7;
			else if (gc->fg == 7 && gc->bg == 7)
				gc->fg = 0;
		}
		return;
	}

	/* Is this an aixterm colour? */
	if (gc->fg >= 90 && gc->fg <= 97 && colours < 16) {
		gc->fg -= 90;
		gc->attr |= GRID_ATTR_BRIGHT;
	}
}

static void
tty_check_bg(struct tty *tty, struct colour_palette *palette,
    struct grid_cell *gc)
{
	u_char	r, g, b;
	u_int	colours;
	int	c;

	/* Perform substitution if this pane has a palette. */
	if (~gc->flags & GRID_FLAG_NOPALETTE) {
		if ((c = colour_palette_get(palette, gc->bg)) != -1)
			gc->bg = c;
	}
	gc->bg = tty_map_theme_colour(tty, gc->bg);

	/* Is this a 24-bit colour? */
	if (gc->bg & COLOUR_FLAG_RGB) {
		/* Not a 24-bit terminal? Translate to 256-colour palette. */
		if (tty->term->flags & TERM_RGBCOLOURS)
			return;
		colour_split_rgb(gc->bg, &r, &g, &b);
		gc->bg = colour_find_rgb(r, g, b);
	}

	/* How many colours does this terminal have? */
	if (tty->term->flags & TERM_256COLOURS)
		colours = 256;
	else
		colours = tty_term_number(tty->term, TTYC_COLORS);

	/* Is this a 256-colour colour? */
	if (gc->bg & COLOUR_FLAG_256) {
		/*
		 * And not a 256 colour mode? Translate to 16-colour
		 * palette. Bold background doesn't exist portably, so just
		 * discard the bold bit if set.
		 */
		if (colours >= 256)
			return;
		gc->bg = colour_256to16(gc->bg);
		if (~gc->bg & 8)
			return;
		gc->bg &= 7;
		if (colours >= 16)
			gc->bg += 90;
		return;
	}

	/* Is this an aixterm colour? */
	if (gc->bg >= 90 && gc->bg <= 97 && colours < 16)
		gc->bg -= 90;
}

static void
tty_check_us(struct tty *tty, struct colour_palette *palette,
    struct grid_cell *gc)
{
	int	c;

	/* Perform substitution if this pane has a palette. */
	if (~gc->flags & GRID_FLAG_NOPALETTE) {
		if ((c = colour_palette_get(palette, gc->us)) != -1)
			gc->us = c;
	}
	gc->us = tty_map_theme_colour(tty, gc->us);

	/* Convert underscore colour if only RGB can be supported. */
	if (!tty_term_has(tty->term, TTYC_SETULC1)) {
		    if ((c = colour_force_rgb (gc->us)) == -1)
			    gc->us = 8;
		    else
			    gc->us = c;
	}
}

static void
tty_colours_fg(struct tty *tty, const struct grid_cell *gc)
{
	struct grid_cell	*tc = &tty->cell;
	char			 s[32];

	/*
	 * If the current colour is an aixterm bright colour and the new is not,
	 * reset because some terminals do not clear bright correctly.
	 */
	if (tty->cell.fg >= 90 &&
	    tty->cell.fg <= 97 &&
	    (gc->fg < 90 || gc->fg > 97))
		tty_reset(tty);

	/* Is this a 24-bit or 256-colour colour? */
	if (gc->fg & COLOUR_FLAG_RGB || gc->fg & COLOUR_FLAG_256) {
		if (tty_try_colour(tty, gc->fg, "38") == 0)
			goto save;
		/* Should not get here, already converted in tty_check_fg. */
		return;
	}

	/* Is this an aixterm bright colour? */
	if (gc->fg >= 90 && gc->fg <= 97) {
		if (tty->term->flags & TERM_256COLOURS) {
			xsnprintf(s, sizeof s, "\033[%dm", gc->fg);
			tty_puts(tty, s);
		} else
			tty_putcode_i(tty, TTYC_SETAF, gc->fg - 90 + 8);
		goto save;
	}

	/* Otherwise set the foreground colour. */
	tty_putcode_i(tty, TTYC_SETAF, gc->fg);

save:
	/* Save the new values in the terminal current cell. */
	tc->fg = gc->fg;
}

static void
tty_colours_bg(struct tty *tty, const struct grid_cell *gc)
{
	struct grid_cell	*tc = &tty->cell;
	char			 s[32];

	/* Is this a 24-bit or 256-colour colour? */
	if (gc->bg & COLOUR_FLAG_RGB || gc->bg & COLOUR_FLAG_256) {
		if (tty_try_colour(tty, gc->bg, "48") == 0)
			goto save;
		/* Should not get here, already converted in tty_check_bg. */
		return;
	}

	/* Is this an aixterm bright colour? */
	if (gc->bg >= 90 && gc->bg <= 97) {
		if (tty->term->flags & TERM_256COLOURS) {
			xsnprintf(s, sizeof s, "\033[%dm", gc->bg + 10);
			tty_puts(tty, s);
		} else
			tty_putcode_i(tty, TTYC_SETAB, gc->bg - 90 + 8);
		goto save;
	}

	/* Otherwise set the background colour. */
	tty_putcode_i(tty, TTYC_SETAB, gc->bg);

save:
	/* Save the new values in the terminal current cell. */
	tc->bg = gc->bg;
}

static void
tty_colours_us(struct tty *tty, const struct grid_cell *gc)
{
	struct grid_cell	*tc = &tty->cell;
	u_int			 c;
	u_char			 r, g, b;

	/* Clear underline colour. */
	if (COLOUR_DEFAULT(gc->us)) {
		tty_putcode(tty, TTYC_OL);
		goto save;
	}

	/*
	 * If this is not an RGB colour, use Setulc1 if it exists, otherwise
	 * convert.
	 */
	if (~gc->us & COLOUR_FLAG_RGB) {
		c = gc->us;
		if ((~c & COLOUR_FLAG_256) && (c >= 90 && c <= 97))
			c -= 82;
		tty_putcode_i(tty, TTYC_SETULC1, c & ~COLOUR_FLAG_256);
		goto save;
	}

	/*
	 * Setulc and setal follows the ncurses(3) one argument "direct colour"
	 * capability format. Calculate the colour value.
	 */
	colour_split_rgb(gc->us, &r, &g, &b);
	c = (65536 * r) + (256 * g) + b;

	/*
	 * Write the colour. Only use setal if the RGB flag is set because the
	 * non-RGB version may be wrong.
	 */
	if (tty_term_has(tty->term, TTYC_SETULC))
		tty_putcode_i(tty, TTYC_SETULC, c);
	else if (tty_term_has(tty->term, TTYC_SETAL) &&
	    tty_term_has(tty->term, TTYC_RGB))
		tty_putcode_i(tty, TTYC_SETAL, c);

save:
	/* Save the new values in the terminal current cell. */
	tc->us = gc->us;
}

static int
tty_try_colour(struct tty *tty, int colour, const char *type)
{
	u_char	r, g, b;

	if (colour & COLOUR_FLAG_256) {
		if (*type == '3' && tty_term_has(tty->term, TTYC_SETAF))
			tty_putcode_i(tty, TTYC_SETAF, colour & 0xff);
		else if (tty_term_has(tty->term, TTYC_SETAB))
			tty_putcode_i(tty, TTYC_SETAB, colour & 0xff);
		return (0);
	}

	if (colour & COLOUR_FLAG_RGB) {
		colour_split_rgb(colour & 0xffffff, &r, &g, &b);
		if (*type == '3' && tty_term_has(tty->term, TTYC_SETRGBF))
			tty_putcode_iii(tty, TTYC_SETRGBF, r, g, b);
		else if (tty_term_has(tty->term, TTYC_SETRGBB))
			tty_putcode_iii(tty, TTYC_SETRGBB, r, g, b);
		return (0);
	}

	return (-1);
}

static void
tty_window_default_style(struct grid_cell *gc, struct window_pane *wp)
{
	memcpy(gc, &grid_default_cell, sizeof *gc);
	gc->fg = wp->palette.fg;
	gc->bg = wp->palette.bg;
}

static void
tty_style_changed(struct window_pane *wp)
{
	struct options		*oo = wp->options;
	struct format_tree	*ft;
	struct style		*sy;

	log_debug("%%%u: style changed", wp->id);
	wp->flags &= ~PANE_STYLECHANGED;

	ft = format_create(NULL, NULL, FORMAT_PANE|wp->id, FORMAT_NOJOBS);
	format_defaults(ft, NULL, NULL, NULL, wp);

	tty_window_default_style(&wp->cached_active_gc, wp);
	sy = style_add(&wp->cached_active_gc, oo, "window-active-style", ft);
	wp->cached_active_dim = sy->dim;

	tty_window_default_style(&wp->cached_gc, wp);
	sy = style_add(&wp->cached_gc, oo, "window-style", ft);
	wp->cached_dim = sy->dim;

	format_free(ft);
}

void
tty_default_colours(struct grid_cell *gc, struct window_pane *wp, u_int *dim)
{
	if (wp->flags & PANE_STYLECHANGED)
		tty_style_changed (wp);

	memcpy(gc, &grid_default_cell, sizeof *gc);
	if (wp == wp->window->active && wp->cached_active_gc.fg != 8)
		gc->fg = wp->cached_active_gc.fg;
	else
		gc->fg = wp->cached_gc.fg;
	if (wp == wp->window->active && wp->cached_active_gc.bg != 8)
		gc->bg = wp->cached_active_gc.bg;
	else
		gc->bg = wp->cached_gc.bg;

	if (dim != NULL) {
		if (wp == wp->window->active)
			*dim = wp->cached_active_dim;
		else
			*dim = wp->cached_dim;
	}
}

void
tty_default_attributes(struct tty *tty, u_int bg,
    const struct tty_style_ctx *style_ctx)
{
	struct grid_cell	gc;

	memcpy(&gc, &grid_default_cell, sizeof gc);
	gc.bg = bg;
	tty_attributes(tty, &gc, style_ctx);
}

static void
tty_clipboard_schedule_timer(struct tty *tty)
{
	struct tty_clipboard_query	*q;
	struct timeval			 tv;
	uint64_t			 now, expiry_time, left, timeout;

	q = TAILQ_FIRST(&tty->clipboard_queries);
	if (q == NULL) {
		tty->flags &= ~TTY_OSC52QUERY;
		evtimer_del(&tty->clipboard_timer);
		return;
	}
	if (q->sent_at == 0)
		return;

	timeout = (q->nclient != 0 ? TTY_QUERY_TIMEOUT * 1000ULL :
	    INPUT_REQUEST_TIMEOUT);
	expiry_time = q->sent_at + timeout;
	now = get_timer();
	if (expiry_time <= now) {
		tv.tv_sec = 0;
		tv.tv_usec = 0;
	} else {
		left = expiry_time - now;
		tv.tv_sec = left / 1000;
		tv.tv_usec = (left % 1000) * 1000;
	}
	evtimer_add(&tty->clipboard_timer, &tv);
}

static void
tty_clipboard_advance(struct tty *tty)
{
	struct tty_clipboard_query	*q;
	char				 clip_str[2];

	q = TAILQ_FIRST(&tty->clipboard_queries);
	if (q != NULL && q->sent_at == 0) {
		if (!(tty->flags & TTY_STARTED) ||
		    !tty_term_has(tty->term, TTYC_MS)) {
			tty_clipboard_cancel(tty);
			return;
		}
		q->sent_at = get_timer();
		if (q->sent_at == 0)
			q->sent_at = 1;
		clip_str[0] = q->clip;
		clip_str[1] = '\0';
		tty->flags |= TTY_OSC52QUERY;
		tty_putcode_ss(tty, TTYC_MS, clip_str, "?");
	}
	tty_clipboard_schedule_timer(tty);
}

static void
tty_clipboard_fail_query(struct tty_clipboard_query *q)
{
	struct tty_clipboard_waiter	*w;
	tty_clipboard_cb		 cb;
	void				*arg;

	while ((w = TAILQ_FIRST(&q->waiters)) != NULL) {
		TAILQ_REMOVE(&q->waiters, w, entry);
		cb = w->cb;
		arg = w->arg;
		free(w);
		if (cb != NULL)
			cb(arg, NULL);
	}
	free(q);
}

static void
tty_clipboard_cancel(struct tty *tty)
{
	struct tty_clipboard_query	*q;

	while ((q = TAILQ_FIRST(&tty->clipboard_queries)) != NULL) {
		TAILQ_REMOVE(&tty->clipboard_queries, q, entry);
		q->queued = 0;
		tty_clipboard_fail_query(q);
	}
	tty_clipboard_schedule_timer(tty);
}

static struct tty_clipboard_query *
tty_clipboard_find_coalesce(struct tty *tty, char clip,
    const struct tty_clipboard_query *stop_query)
{
	struct tty_clipboard_query	*q;

	TAILQ_FOREACH_REVERSE(q, &tty->clipboard_queries,
	    tty_clipboard_queries, entry) {
		if (q->clip == clip) {
			if (!q->sealed && q->nwaiters > 0 &&
			    q->nwaiters < TTY_CLIPBOARD_MAX_WAITERS)
				return (q);
			return (NULL);
		}
		if (q == stop_query)
			break;
	}
	return (NULL);
}

static struct tty_clipboard_waiter *
tty_clipboard_add_waiter(struct tty *tty, struct tty_clipboard_query *q,
    char clip, int is_client, tty_clipboard_cb cb, void *arg)
{
	struct tty_clipboard_waiter	*w;

	if (q == NULL) {
		q = xcalloc(1, sizeof *q);
		q->tty = tty;
		q->clip = clip;
		q->queued = 1;
		TAILQ_INIT(&q->waiters);
		TAILQ_INSERT_TAIL(&tty->clipboard_queries, q, entry);
	}

	w = xcalloc(1, sizeof *w);
	w->query = q;
	w->cb = cb;
	w->arg = arg;
	w->is_client = is_client;
	TAILQ_INSERT_TAIL(&q->waiters, w, entry);
	q->nwaiters++;
	if (is_client)
		q->nclient++;

	if (q == TAILQ_FIRST(&tty->clipboard_queries))
		tty_clipboard_advance(tty);
	return (w);
}

static u_int
tty_clipboard_query_count(struct tty *tty)
{
	struct tty_clipboard_query	*q;
	u_int				 count = 0;

	TAILQ_FOREACH(q, &tty->clipboard_queries, entry)
		count++;
	return (count);
}

struct tty_clipboard_waiter *
tty_clipboard_request(struct tty *tty, char clip,
    const struct tty_clipboard_waiter *last_waiter, int allow_coalesce,
    tty_clipboard_cb cb, void *arg)
{
	struct tty_clipboard_query		*q = NULL;
	const struct tty_clipboard_query	*stop_query;

	if (!(tty->flags & TTY_STARTED) || !tty_term_has(tty->term, TTYC_MS))
		return (NULL);

	if (allow_coalesce) {
		stop_query = (last_waiter != NULL ? last_waiter->query : NULL);
		q = tty_clipboard_find_coalesce(tty, clip, stop_query);
	}
	if (q == NULL &&
	    tty_clipboard_query_count(tty) >= TTY_CLIPBOARD_MAX_QUERIES)
		return (NULL);

	return (tty_clipboard_add_waiter(tty, q, clip, 0, cb, arg));
}

void
tty_clipboard_drop_waiter(struct tty_clipboard_waiter *w)
{
	struct tty_clipboard_query	*q = w->query;
	struct tty			*tty = q->tty;

	TAILQ_REMOVE(&q->waiters, w, entry);
	q->nwaiters--;
	free(w);

	if (q->queued && TAILQ_EMPTY(&q->waiters) && q->sent_at == 0) {
		TAILQ_REMOVE(&tty->clipboard_queries, q, entry);
		free(q);
	}
}

void
tty_clipboard_reply(struct tty *tty, const char *buf, size_t len, char clip)
{
	struct tty_clipboard_query	*q;
	struct tty_clipboard_waiter	*w;
	tty_clipboard_cb		 cb;
	void				*arg;
	struct tty_clipboard_data	 cd;
	int				 add, auto_added = 0, is_client;
	char				*copy;

	q = TAILQ_FIRST(&tty->clipboard_queries);
	if (q == NULL || q->sent_at == 0)
		return;

	TAILQ_REMOVE(&tty->clipboard_queries, q, entry);
	q->queued = 0;

	cd.buf = buf;
	cd.len = len;
	cd.clip = (clip != 0 ? clip : q->clip);

	while ((w = TAILQ_FIRST(&q->waiters)) != NULL) {
		TAILQ_REMOVE(&q->waiters, w, entry);
		is_client = w->is_client;
		cb = w->cb;
		arg = w->arg;
		free(w);

		add = is_client;
		if (cb != NULL && cb(arg, &cd))
			add = 1;
		if (add && len != 0 && !auto_added) {
			copy = xmalloc(len);
			memcpy(copy, buf, len);
			paste_add(NULL, copy, len);
			auto_added = 1;
		}
	}
	free(q);

	tty_clipboard_advance(tty);
}

static void
tty_clipboard_query_callback(__unused int fd, __unused short events, void *data)
{
	struct tty			*tty = data;
	struct tty_clipboard_query	*q;
	uint64_t			 now, timeout;

	q = TAILQ_FIRST(&tty->clipboard_queries);
	if (q == NULL || q->sent_at == 0) {
		tty_clipboard_advance(tty);
		return;
	}

	timeout = (q->nclient != 0 ? TTY_QUERY_TIMEOUT * 1000ULL :
	    INPUT_REQUEST_TIMEOUT);
	now = get_timer();
	if (now < q->sent_at + timeout) {
		tty_clipboard_schedule_timer(tty);
		return;
	}

	TAILQ_REMOVE(&tty->clipboard_queries, q, entry);
	q->queued = 0;
	tty_clipboard_fail_query(q);
	tty_clipboard_advance(tty);
}

void
tty_clipboard_query(struct tty *tty)
{
	struct tty_clipboard_query	*q;

	if (!(tty->flags & TTY_STARTED) || !tty_term_has(tty->term, TTYC_MS))
		return;

	q = tty_clipboard_find_coalesce(tty, 0, NULL);
	if (q == NULL &&
	    tty_clipboard_query_count(tty) >= TTY_CLIPBOARD_MAX_QUERIES)
		return;

	tty_clipboard_add_waiter(tty, q, 0, 1, NULL, NULL);
}

void
tty_size_query(struct tty *tty)
{
	if (!(tty->flags & TTY_STARTED) ||
	    tty->out == NULL ||
	    tty->client->flags & CLIENT_CONTROL ||
	    !(tty->term->flags & TERM_VT100LIKE) ||
	    tty->flags & (TTY_WINSZQUERY|TTY_WINSZPIXELS))
		return;
	log_debug("%s: querying terminal size", tty->client->name);
	tty_send_size_query(tty, 1);
}

void
tty_set_progress_bar(struct tty *tty, struct progress_bar *pb)
{
	if (tty_term_has(tty->term, TTYC_SPB))
		tty_putcode_ii(tty, TTYC_SPB, pb->state, pb->progress);
}

void
tty_set_program_status(struct tty *tty, const struct window_pane *wp)
{
	struct client	*c = tty->client;
	char		*frame, *encoded = NULL;
	size_t		 len, size;

	if (!(tty->flags & TTY_STARTED) ||
	    c->session == NULL ||
	    (c->flags & (CLIENT_CONTROL|CLIENT_UNATTACHEDFLAGS)))
		return;
	if (tty->flags & TTY_BLOCK)
		return;
	if (~tty->term->flags & TERM_PROGRAMSTATUS)
		return;

	if (wp == NULL || wp->program_state == NULL)
		frame = xstrdup("\033]7501;state=clear\033\\");
	else {
		if (wp->program_message != NULL) {
			len = strlen(wp->program_message);
			size = 4 * ((len + 2) / 3) + 1; /* storage for base64 */
			encoded = xmalloc(size);
			b64_ntop(wp->program_message, len, encoded, size);
		}
		xasprintf(&frame, "\033]7501;state=%s%s%s%s%s%s%s\033\\",
		    wp->program_state,
		    wp->program_kind == NULL ? "" : ":kind=",
		    wp->program_kind == NULL ? "" : wp->program_kind,
		    wp->program_name == NULL ? "" : ":app=",
		    wp->program_name == NULL ? "" : wp->program_name,
		    wp->program_message == NULL ? "" : ":msg=",
		    wp->program_message == NULL ? "" : encoded);
		free(encoded);
	}
	if (tty->program_status_last == NULL ||
	    strcmp(tty->program_status_last, frame) != 0) {
		tty_puts(tty, frame);
		free(tty->program_status_last);
		tty->program_status_last = frame;
		frame = NULL;
	}
	free(frame);
}
