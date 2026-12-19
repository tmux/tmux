/* $OpenBSD: window-copy.c,v 1.459 2026/12/15 11:13:33 nicm Exp $ */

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

#include <ctype.h>
#include <regex.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "tmux.h"

struct window_copy_mode_data;
struct window_copy_fold_request;
struct window_copy_fold;

#define WINDOW_COPY_LINE_CONTROL 0x1
#define WINDOW_COPY_LINE_MEMBER 0x2
#define WINDOW_COPY_LINE_INITIAL 0x4
#define WINDOW_COPY_LINE_EXPANDABLE 0x8

#define WINDOW_COPY_FOLD_OUTPUT 0x1
#define WINDOW_COPY_FOLD_SEPARATOR 0x2
#define WINDOW_COPY_FOLD_INITIAL 0x4

static const char *window_copy_key_table(struct window_mode_entry *);
static void	window_copy_command(struct window_mode_entry *, struct client *,
		    struct session *, struct winlink *, struct args *,
		    struct mouse_event *);
static struct screen *window_copy_init(struct window_mode_entry *,
		    struct cmdq_item *, struct cmd_find_state *, struct args *);
static struct screen *window_copy_view_init(struct window_mode_entry *,
		    struct cmdq_item *, struct cmd_find_state *, struct args *);
static void	window_copy_free(struct window_mode_entry *);
static void	window_copy_resize(struct window_mode_entry *, u_int, u_int);
static void	window_copy_formats(struct window_mode_entry *,
		    struct format_tree *);
static struct screen *window_copy_get_screen(struct window_mode_entry *);
static void	window_copy_scroll1(struct window_mode_entry *,
		    struct window_pane *, int, u_int, u_int, int);
static void	window_copy_pageup1(struct window_mode_entry *, int);
static int	window_copy_pagedown1(struct window_mode_entry *, int, int);
static void	window_copy_next_paragraph(struct window_mode_entry *);
static void	window_copy_previous_paragraph(struct window_mode_entry *);
static void	window_copy_redraw_selection(struct window_mode_entry *, u_int);
static void	window_copy_redraw_lines(struct window_mode_entry *, u_int,
		    u_int);
static void	window_copy_redraw_screen(struct window_mode_entry *);
static void	window_copy_do_refresh(struct window_mode_entry *, int);
static void	window_copy_refresh_timer(int, short, void *);
static void	window_copy_refresh_arm(struct window_mode_entry *);
static int	window_copy_refresh_allowed(struct window_mode_entry *);
static void	window_copy_refresh_start(struct window_mode_entry *);
static void	window_copy_refresh_stop(struct window_mode_entry *);
static void	window_copy_style_changed(struct window_mode_entry *);
static void	window_copy_set_line_numbers1(struct window_mode_entry *, int,
		    int);
static int	window_copy_line_number_mode(struct window_mode_entry *);
static int	window_copy_line_number_is_absolute(struct window_mode_entry *);
static int	window_copy_line_numbers_active(struct window_mode_entry *);
static int	window_copy_cursor_line_active(struct window_mode_entry *);
static u_int	window_copy_line_number_width(struct window_mode_entry *);
static u_int	window_copy_left_margin(struct window_mode_entry *);
static int	window_copy_update_view(struct window_mode_entry *);
static u_int	window_copy_cursor_offset(struct window_mode_entry *, u_int);
static u_int	window_copy_cursor_unoffset(struct window_mode_entry *, u_int);
static void	window_copy_write_line(struct window_mode_entry *,
		    struct screen_write_ctx *, u_int);
static void	window_copy_write_lines(struct window_mode_entry *,
		    struct screen_write_ctx *, u_int, u_int);
static void	window_copy_write_gutter(struct window_mode_entry *,
		    struct screen_write_ctx *, u_int, u_int,
		    const struct grid_cell *);
static void	window_copy_rebuild_backing(struct window_mode_entry *);
static void	window_copy_create_fold_view(struct window_mode_entry *);
static void	window_copy_destroy_fold_view(struct window_mode_entry *);
static int	window_copy_apply_fold_request(struct window_mode_entry *,
		    struct window_copy_fold_request *);
static int	window_copy_find_fold(struct window_mode_entry *, u_int,
		    u_int, struct window_copy_fold *);
static void	window_copy_get_cursor_source(struct window_mode_entry *,
		    u_int *, u_int *);
static int	window_copy_find_backing_position(struct window_mode_entry *,
		    u_int, u_int, u_int *, u_int *);
static u_int	window_copy_source_line(struct window_copy_mode_data *, u_int);
static void	window_copy_show_line(struct window_copy_mode_data *, u_int);
static int	window_copy_restore_cursor(struct window_mode_entry *, u_int,
		    u_int);
static int	window_copy_restore_command_end(struct window_mode_entry *,
		    struct window_copy_fold *);
static int	window_copy_restore_before(struct window_mode_entry *, u_int);
#ifdef ENABLE_IMAGES
static void	window_copy_update_image_refresh(
		    struct window_copy_mode_data *);
static int	window_copy_visible_has_images(struct window_copy_mode_data *);
#endif
static char    *window_copy_match_at_cursor(struct window_copy_mode_data *);
static void	window_copy_scroll_to(struct window_mode_entry *, u_int, u_int,
		    int);
static int	window_copy_search_compare(struct grid *, u_int, u_int,
		    struct grid *, u_int, int);
static int	window_copy_search_lr(struct grid *, struct grid *, u_int *,
		    u_int, u_int, u_int, int);
static int	window_copy_search_rl(struct grid *, struct grid *, u_int *,
		    u_int, u_int, u_int, int);
static int	window_copy_last_regex(struct grid *, u_int, u_int, u_int,
		    u_int, u_int *, u_int *, const char *, const regex_t *,
		    int);
static int	window_copy_search_mark_at(struct window_copy_mode_data *,
		    u_int, u_int, u_int *);
static int	window_copy_search_mark_at_cursor(
		    struct window_copy_mode_data *, u_int *, int *);
static int	window_copy_grow_searchpos(struct window_copy_mode_data *,
		    u_int, u_int, u_int);
static void	window_copy_search_set_index(struct window_copy_mode_data *,
		    u_int, u_int);
static char    *window_copy_stringify(struct grid *, u_int, u_int, u_int,
		    char *, u_int *);
static void	window_copy_cstrtocellpos(struct grid *, u_int, u_int *,
		    u_int *, const char *);
static int	window_copy_search_marks(struct window_mode_entry *,
		    struct screen *, int, int);
static void	window_copy_clear_marks(struct window_mode_entry *);
static int	window_copy_is_lowercase(const char *);
static void	window_copy_search_back_overlap(struct grid *, regex_t *,
		    u_int *, u_int *, u_int *, u_int);
static int	window_copy_search_jump(struct window_mode_entry *,
		    struct grid *, struct grid *, u_int, u_int, u_int, int, int,
		    int, int);
static int	window_copy_search(struct window_mode_entry *, int, int);
static int	window_copy_search_up(struct window_mode_entry *, int);
static int	window_copy_search_down(struct window_mode_entry *, int);
static void	window_copy_goto_line(struct window_mode_entry *, const char *);
static void	window_copy_update_cursor(struct window_mode_entry *, u_int,
		    u_int, int);
static void	window_copy_start_selection(struct window_mode_entry *);
static int	window_copy_mouse_in_selection(struct window_mode_entry *,
		    u_int, u_int, int *, int *);
static int	window_copy_adjust_selection(struct window_mode_entry *,
		    u_int *, u_int *);
static int	window_copy_update_selection_view(struct window_mode_entry *,
		    int, int);
static int	window_copy_set_selection(struct window_mode_entry *, int, int);
static int	window_copy_update_selection(struct window_mode_entry *, int,
		    int);
static void	window_copy_synchronize_cursor(struct window_mode_entry *, int);
static int	window_copy_get_output_range(struct window_mode_entry *, int,
		    u_int *, u_int *, u_int *, u_int *);
static void    *window_copy_get_selection(struct window_mode_entry *, size_t *);
static void    *window_copy_get_output(struct window_mode_entry *, size_t *,
		    int);
static void    *window_copy_get_grid_range(struct grid *, u_int,
		    u_int, u_int, u_int, size_t *);
static void	window_copy_copy_buffer(struct window_mode_entry *,
		    const char *, void *, size_t, int, int);
static void	window_copy_pipe_buffer(struct session *, const char *,
		    void *, size_t);
static void	window_copy_pipe(struct window_mode_entry *,
		    struct session *, const char *);
static void	window_copy_copy_pipe(struct window_mode_entry *,
		    struct session *, const char *, const char *,
		    int, int);
static void	window_copy_copy_selection(struct window_mode_entry *,
		    const char *, int, int);
static void	window_copy_append_selection(struct window_mode_entry *);
static void	window_copy_clear_selection(struct window_mode_entry *);
static u_int	window_copy_copy_grid_line_length(struct grid *,
		    u_int, int *);
static void	window_copy_copy_line(struct window_mode_entry *, char **,
		    size_t *, u_int, u_int, u_int);
static void	window_copy_copy_grid_line(struct grid *, char **, size_t *,
		    u_int, u_int, u_int);
static int	window_copy_in_set(struct window_mode_entry *, u_int, u_int,
		    const char *);
static u_int	window_copy_find_length(struct window_mode_entry *, u_int);
static u_int	window_copy_cursor_limit(struct window_mode_entry *, u_int,
		    int);
static void	window_copy_cursor_start_of_line(struct window_mode_entry *);
static void	window_copy_cursor_back_to_indentation(
		    struct window_mode_entry *);
static void	window_copy_cursor_end_of_line(struct window_mode_entry *);
static void	window_copy_other_end(struct window_mode_entry *);
static void	window_copy_cursor_left(struct window_mode_entry *);
static void	window_copy_cursor_right(struct window_mode_entry *, int);
static void	window_copy_cursor_up(struct window_mode_entry *, int);
static void	window_copy_cursor_down(struct window_mode_entry *, int);
static void	window_copy_cursor_jump(struct window_mode_entry *);
static void	window_copy_cursor_jump_back(struct window_mode_entry *);
static void	window_copy_cursor_jump_to(struct window_mode_entry *);
static void	window_copy_cursor_jump_to_back(struct window_mode_entry *);
static void	window_copy_cursor_next_word(struct window_mode_entry *,
		    const char *);
static void	window_copy_cursor_next_word_end_pos(struct window_mode_entry *,
		    const char *, u_int *, u_int *);
static void	window_copy_cursor_next_word_end(struct window_mode_entry *,
		    const char *, int);
static void	window_copy_cursor_previous_word_pos(struct window_mode_entry *,
		    const char *, u_int *, u_int *);
static void	window_copy_cursor_previous_word(struct window_mode_entry *,
		    const char *, int);
static void	window_copy_cursor_prompt(struct window_mode_entry *, int,
		    int);
static void	window_copy_scroll_up(struct window_mode_entry *, u_int);
static void	window_copy_scroll_down(struct window_mode_entry *, u_int);
static void	window_copy_keep_column_set(struct window_mode_entry *, int);
static void	window_copy_rectangle_set(struct window_mode_entry *, int);
static void	window_copy_move_mouse(struct mouse_event *);
static void	window_copy_drag_update(struct client *, struct mouse_event *);
static void	window_copy_drag_release(struct client *, struct mouse_event *);
static void	window_copy_jump_to_mark(struct window_mode_entry *);
static void	window_copy_acquire_cursor_up(struct window_mode_entry *,
		    u_int, u_int, u_int, u_int, u_int);
static void	window_copy_acquire_cursor_down(struct window_mode_entry *,
		    u_int, u_int, u_int, u_int, u_int, u_int, int);
static u_int	window_copy_clip_width(u_int, u_int, u_int, u_int);
static u_int	window_copy_search_mark_match(struct window_copy_mode_data *,
		    u_int , u_int, u_int, int);

const struct window_mode window_copy_mode = {
	.name = "copy-mode",

	.init = window_copy_init,
	.free = window_copy_free,
	.resize = window_copy_resize,
	.style_changed = window_copy_style_changed,
	.key_table = window_copy_key_table,
	.command = window_copy_command,
	.formats = window_copy_formats,
	.get_screen = window_copy_get_screen
};

const struct window_mode window_view_mode = {
	.name = "view-mode",

	.init = window_copy_view_init,
	.free = window_copy_free,
	.resize = window_copy_resize,
	.style_changed = window_copy_style_changed,
	.key_table = window_copy_key_table,
	.command = window_copy_command,
	.formats = window_copy_formats,
	.get_screen = window_copy_get_screen
};

enum {
	WINDOW_COPY_OFF,
	WINDOW_COPY_SEARCHUP,
	WINDOW_COPY_SEARCHDOWN,
	WINDOW_COPY_JUMPFORWARD,
	WINDOW_COPY_JUMPBACKWARD,
	WINDOW_COPY_JUMPTOFORWARD,
	WINDOW_COPY_JUMPTOBACKWARD,
};

enum {
	WINDOW_COPY_REL_POS_ABOVE,
	WINDOW_COPY_REL_POS_ON_SCREEN,
	WINDOW_COPY_REL_POS_BELOW,
};

enum window_copy_cmd_action {
	WINDOW_COPY_CMD_NOTHING,
	WINDOW_COPY_CMD_MOVE,
	WINDOW_COPY_CMD_REDRAW,
	WINDOW_COPY_CMD_CANCEL,
};

enum window_copy_cmd_clear {
	WINDOW_COPY_CMD_CLEAR_ALWAYS,
	WINDOW_COPY_CMD_CLEAR_NEVER,
	WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
};

enum window_copy_line_numbers {
	WINDOW_COPY_LINE_NUMBERS_OFF,
	WINDOW_COPY_LINE_NUMBERS_DEFAULT,
	WINDOW_COPY_LINE_NUMBERS_ABSOLUTE,
	WINDOW_COPY_LINE_NUMBERS_RELATIVE,
	WINDOW_COPY_LINE_NUMBERS_HYBRID,
};

struct window_copy_cmd_state {
	struct window_mode_entry	*wme;
	struct args			*args;
	struct args			*wargs;
	struct mouse_event		*m;

	struct client			*c;
	struct session			*s;
	struct winlink			*wl;
};

enum window_copy_fold_action {
	WINDOW_COPY_FOLD_COLLAPSE,
	WINDOW_COPY_FOLD_EXPAND,
	WINDOW_COPY_FOLD_TOGGLE,
};

enum window_copy_fold_scan_mode {
	WINDOW_COPY_FOLD_SCAN_LINE,
	WINDOW_COPY_FOLD_SCAN_TO_PROMPT,
};

struct window_copy_fold_request {
	enum window_copy_fold_action	 action;
	int				 all;
	u_int				 target;	/* cursor if UINT_MAX */
	u_int				 column;	/* source column */
	int				 command_end;
};

/* Source position and collapse flag for a command. */
struct window_copy_fold {
	u_int	 prompt;	/* primary prompt row or UINT_MAX */
	u_int	 line;		/* anchor row or UINT_MAX */
	int	 flag;		/* WINDOW_COPY_FOLD_* */
};

/* Marker scan state. */
struct window_copy_fold_scan {
	struct window_copy_fold	 fold;
	int			 command;	/* B since the last A or D */
	int			 output;	/* C since the last A or D */
};

#ifdef ENABLE_IMAGES
/* Pending image cells; rows include history. */
struct window_copy_image_ctx {
	struct screen	*source;
	struct screen	*backing;
	u_int		 source_x;
	u_int		 source_y;
	u_int		 backing_x;
	u_int		 backing_y;
	u_int		 width;
};
#endif

/* Fold state; rows include history. */
struct window_copy_fold_ctx {
	u_int	 source_y;
	u_int	 source_x;
	u_int	 tab_end;	/* end of current tab */
	u_int	 wrapped_y;	/* first source row of this wrapped line */
	u_int	 wrapped_x;	/* cells in preceding rows of this line */
	u_int	 prompt_dy;	/* backing prompt row, or UINT_MAX */
	u_int	 output_line;	/* source flag row, or UINT_MAX */
	int	 output_flag;	/* WINDOW_COPY_FOLD_* */
	int	 collapsed;
	int	 command;	/* B seen since the last A or D */
	int	 hiding;
	int	 tree;
	int	 in_output;	/* C seen, but not D or the next A */
	int	 output_empty;	/* no non-padding cells after C */
	int	 initial;	/* rows precede the first primary prompt */
	int	 keep_line;	/* keep this row on one backing row */
};

/*
 * Mapping and gutter data for a backing row. source_line is the source row
 * at the recorded boundary; wrapped_line is its first wrapped source row.
 * Backing column x maps to source_col + x - backing_col cells from
 * wrapped_line. Unmapped rows use UINT_MAX for source_line and wrapped_line.
 */
struct window_copy_line {
	u_int	 source_line;
	u_int	 wrapped_line;
	u_int	 source_col;
	u_int	 backing_col;
	u_int	 output_line;		/* source fold flag row, or UINT_MAX */
	int	 output_flag;		/* WINDOW_COPY_FOLD_* */
	int	 flags;			/* WINDOW_COPY_LINE_* */
	int	 exit_status;		/* -1 if absent */
};

/*
 * The mode owns its screens. screen is the viewport drawn from backing.
 * backing holds a pane snapshot or generated view-mode text.
 *
 * In a fold view, source holds the unfolded snapshot and backing is rebuilt
 * from it; source is NULL otherwise. lines maps backing rows to source
 * positions and source_flags holds collapse flags indexed by source row.
 *
 * Source and backing row numbers include history; screen rows do not.
 */
struct window_copy_mode_data {
	struct screen	 screen;

	struct screen	*backing;
	int		 backing_written; /* backing display started */
	struct input_ctx *ictx;

	struct screen	*source;	/* unfolded copy of the pane */
	int		*source_flags;	/* WINDOW_COPY_FOLD_* */
	u_int		 source_line_count;
	struct window_copy_line	*lines;	/* backing row metadata */
	u_int		 line_count;	/* allocated backing metadata rows */

	u_int		 sync_added;	/* snapshot of backing grid counters */
	u_int		 sync_collected;
	u_int		 sync_generation;
	u_int		 sync_resize_generation;

	int		 viewmode;	/* view mode entered */

	u_int		 ox;		/* first visible backing column */
	u_int		 oy;		/* number of lines scrolled up */
	u_int		 line_width;	/* visible gutter width */

#ifdef ENABLE_IMAGES
	u_int		 image_base;	/* where images were last drawn for */
	int		 image_base_set;
	int		 image_refresh;
#endif

	u_int		 selx;		/* beginning of selection */
	u_int		 sely;

	u_int		 endselx;	/* end of selection */
	u_int		 endsely;

	enum {
		CURSORDRAG_NONE,	/* selection is independent of cursor */
		CURSORDRAG_ENDSEL,	/* end is synchronized with cursor */
		CURSORDRAG_SEL,		/* start is synchronized with cursor */
	} cursordrag;

	int		 modekeys;
	enum {
		LINE_SEL_NONE,
		LINE_SEL_LEFT_RIGHT,
		LINE_SEL_RIGHT_LEFT,
	} lineflag;			/* line selection mode */
	int		 rectflag;	/* in rectangle copy mode? */
	int		 keepflag;	/* keep column on vertical movement? */
	int		 scroll_exit;	/* exit on scroll to end? */
	int		 hide_position;	/* hide position marker */
	int		 line_numbers;	/* 0 off, 1 from option, 2 absolute */
	int		 fold_view;
	u_int		 output_status_width;

	enum {
		SEL_CHAR,		/* select one char at a time */
		SEL_WORD,		/* select one word at a time */
		SEL_LINE,		/* select one line at a time */
	} selflag;

	enum {
		RECENTRE_TOP,
		RECENTRE_MIDDLE,
		RECENTRE_BOTTOM,
	} recentre_state;
	u_int		 recentre_line;

	const char	*separators;	/* word separators */

	u_int		 dx;		/* drag start position */
	u_int		 dy;

	u_int		 selrx;		/* selection reset positions */
	u_int		 selry;
	u_int		 endselrx;
	u_int		 endselry;

	u_int		 cx;
	u_int		 cy;

	u_int		 lastcx; 	/* position in last line w/ content */
	u_int		 lastsx;	/* size of last line w/ content */

	u_int		 mx;		/* mark position */
	u_int		 my;
	int		 showmark;

	int		 searchtype;
	int		 searchdirection;
	int		 searchregex;
	char		*searchstr;
	u_char		*searchmark;
	int		 searchcount;
	int		 searchindex;
	u_int		*searchpos;
	u_int		 searchposcount;
	u_int		 searchpossize;
	int		 searchmore;
	int		 searchall;
	int		 searchx;
	int		 searchy;
	int		 searcho;
	u_char		 searchgen;

	int		 timeout;	/* search has timed out */
#define WINDOW_COPY_SEARCH_TIMEOUT 10000
#define WINDOW_COPY_SEARCH_ALL_TIMEOUT 200
#define WINDOW_COPY_SEARCH_MAX_LINE 2000

	int			 jumptype;
	struct utf8_data	*jumpchar;

	struct event	 dragtimer;
#define WINDOW_COPY_DRAG_REPEAT_TIME 50000

	struct event	 refresh_timer;
#define WINDOW_COPY_REFRESH_INTERVAL 50000
	int		 refresh_active;
};

static void
window_copy_scroll_timer(__unused int fd, __unused short events, void *arg)
{
	struct window_mode_entry	*wme = arg;
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	struct timeval			 tv = {
		.tv_usec = WINDOW_COPY_DRAG_REPEAT_TIME
	};

	evtimer_del(&data->dragtimer);

	if (TAILQ_FIRST(&wp->modes) != wme)
		return;

	if (data->cy == 0) {
		evtimer_add(&data->dragtimer, &tv);
		window_copy_cursor_up(wme, 1);
	} else if (data->cy == screen_size_y(&data->screen) - 1) {
		evtimer_add(&data->dragtimer, &tv);
		window_copy_cursor_down(wme, 1);
	}
}

static struct screen *
window_copy_clone_screen(struct screen *src, struct screen *hint, u_int *cx,
    u_int *cy, int trim)
{
	struct screen		*dst;
	const struct grid_line	*gl;
	u_int			 sy, wx, wy;
	int			 reflow;

	dst = xcalloc(1, sizeof *dst);

	sy = screen_hsize(src) + screen_size_y(src);
	if (trim) {
		while (sy > screen_hsize(src) + 1) {
			gl = grid_peek_line(src->grid, sy - 1);
			if (gl == NULL || gl->cellused != 0)
				break;
			sy--;
		}
	}
	log_debug("%s: target screen is %ux%u, source %ux%u", __func__,
	    screen_size_x(src), sy, screen_size_x(hint),
	    screen_hsize(src) + screen_size_y(src));
	screen_init(dst, screen_size_x(src), sy, screen_hlimit(src));

	/*
	 * Ensure history is on for the backing grid so lines are not deleted
	 * during resizing.
	 */
	dst->grid->flags |= GRID_HISTORY;
	grid_duplicate_lines(dst->grid, 0, src->grid, 0, sy);

	dst->grid->sy = sy - screen_hsize(src);
	dst->grid->hsize = screen_hsize(src);
	dst->grid->hscrolled = src->grid->hscrolled;
	if (src->cy > dst->grid->sy - 1) {
		dst->cx = 0;
		dst->cy = dst->grid->sy - 1;
	} else {
		dst->cx = src->cx;
		dst->cy = src->cy;
	}

	if (cx != NULL && cy != NULL) {
		*cx = dst->cx;
		*cy = screen_hsize(dst) + dst->cy;
		reflow = (screen_size_x(hint) != screen_size_x(dst));
	}
	else
		reflow = 0;
	if (reflow)
		grid_wrap_position(dst->grid, *cx, *cy, &wx, &wy);
	screen_resize_cursor(dst, screen_size_x(hint), screen_size_y(hint), 1,
	    0, 0);
	if (reflow)
		grid_unwrap_position(dst->grid, cx, cy, wx, wy);

	return (dst);
}

/* Grow the backing row metadata. */
static void
window_copy_grow_line_info(struct window_copy_mode_data *data, u_int count)
{
	u_int	 old_count = data->line_count, new_count, y;

	if (count <= old_count)
		return;
	new_count = count;
	if (new_count < 2 * old_count)
		new_count = 2 * old_count;
	data->lines = xreallocarray(data->lines, new_count,
	    sizeof *data->lines);
	memset(data->lines + old_count, 0,
	    (new_count - old_count) * sizeof *data->lines);
	for (y = old_count; y < new_count; y++) {
		data->lines[y].source_line = UINT_MAX;
		data->lines[y].wrapped_line = UINT_MAX;
		data->lines[y].output_line = UINT_MAX;
		data->lines[y].exit_status = -1;
	}
	data->line_count = new_count;
}

/* Get the metadata for a backing row. */
static struct window_copy_line *
window_copy_get_line_info(struct window_copy_mode_data *data, u_int y)
{
	if (data->lines == NULL || y >= data->line_count)
		return (NULL);
	return (&data->lines[y]);
}

/* Set the source and fold for a backing row. */
static void
window_copy_set_line_info(struct window_copy_mode_data *data, u_int y,
    u_int source_line, u_int output_line, int output_flag, int flags)
{
	struct window_copy_line	*line;

	line = window_copy_get_line_info(data, y);
	if (line == NULL)
		return;
	line->source_line = source_line;
	line->output_line = output_line;
	line->output_flag = output_flag;
	line->flags |= flags;
}

/* Check a source position against a backing row's mapping. */
static int
window_copy_line_mapping_matches(struct window_copy_line *line,
    struct window_copy_fold_ctx *fold, u_int backing_x)
{
	u_int	 source_col;

	if (line->wrapped_line == UINT_MAX)
		return (1);
	if (line->wrapped_line != fold->wrapped_y)
		return (0);
	source_col = fold->wrapped_x + fold->source_x;
	if (source_col < line->source_col || backing_x < line->backing_col)
		return (0);
	return (source_col - line->source_col ==
	    backing_x - line->backing_col);
}

/* Record a backing row's source mapping. */
static void
window_copy_map_line(struct window_copy_mode_data *data,
    struct window_copy_fold_ctx *fold, const struct screen *dst)
{
	struct window_copy_line	*line;
	u_int			 y = screen_hsize(dst) + dst->cy;

	line = window_copy_get_line_info(data, y);
	if (line == NULL)
		return;

	/* Count columns from the first wrapped source row. */
	line->source_line = fold->source_y;
	line->wrapped_line = fold->wrapped_y;
	line->source_col = fold->wrapped_x + fold->source_x;
	line->backing_col = dst->cx;
	line->output_line = fold->output_line;
	line->output_flag = fold->output_flag;
}

/* Set a fold control on a backing row. */
static void
window_copy_set_line_control(struct window_copy_mode_data *data, u_int y,
    u_int output_line, int output_flag, int expandable)
{
	struct window_copy_line	*line;

	line = window_copy_get_line_info(data, y);
	if (line == NULL)
		return;
	line->output_line = output_line;
	line->output_flag = output_flag;
	line->flags |= WINDOW_COPY_LINE_CONTROL;
	if (expandable)
		line->flags |= WINDOW_COPY_LINE_EXPANDABLE;
	else
		line->flags &= ~WINDOW_COPY_LINE_EXPANDABLE;
}

/* Set the exit status on a fold control. */
static void
window_copy_set_line_exit_status(struct window_copy_mode_data *data, u_int y,
    int exit_status)
{
	struct window_copy_line	*line;

	line = window_copy_get_line_info(data, y);
	if (line == NULL)
		return;
	line->exit_status = exit_status;
}

/* Expand the exit status format. */
static char *
window_copy_expand_exit_status(struct window_mode_entry *wme,
    struct window_copy_line *line)
{
	struct format_tree	*ft;
	const char		*value;
	char			*expanded;

	ft = format_create_defaults(NULL, NULL, NULL, NULL, wme->wp);
	if (line->exit_status != -1)
		format_add(ft, "exit_status", "%d", line->exit_status);
	else
		format_add(ft, "exit_status", "%s", "");
	value = options_get_string(wme->wp->options,
	    "copy-mode-exit-status-format");
	expanded = format_expand(ft, value);
	format_free(ft);
	return (expanded);
}

/* Size the exit status gutter. */
static void
window_copy_update_exit_status_width(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct window_copy_line		*line;
	char				*expanded;
	u_int				 width, length, y;

	data->output_status_width = 0;
	if (!data->fold_view || data->lines == NULL)
		return;
	width = 1;
	for (y = 0; y < data->line_count; y++) {
		line = &data->lines[y];
		if (~line->flags & WINDOW_COPY_LINE_CONTROL)
			continue;
		expanded = window_copy_expand_exit_status(wme, line);
		length = format_width(expanded);
		if (length > width)
			width = length;
		free(expanded);
	}
	data->output_status_width = width;
}

/* Set collapse flags; return whether they changed. */
static int
window_copy_set_fold_collapsed(struct window_copy_mode_data *data, u_int y,
    int flags, int collapsed)
{
	int	 old = data->source_flags[y];

	if (collapsed)
		data->source_flags[y] |= flags;
	else
		data->source_flags[y] &= ~flags;
	return (old != data->source_flags[y]);
}

/* Find the first primary prompt. */
static u_int
window_copy_first_prompt(struct grid *gd)
{
	u_int	 y, total = gd->hsize + gd->sy;

	for (y = 0; y < total; y++) {
		if (grid_get_line(gd, y)->flags & GRID_LINE_START_PROMPT)
			return (y);
	}
	return (UINT_MAX);
}

/* Check whether a source position precedes the first prompt. */
static int
window_copy_in_initial_output(struct grid *gd, u_int x, u_int y)
{
	struct grid_line	*gl;
	u_int		 first;

	first = window_copy_first_prompt(gd);
	if (first == 0 || first == UINT_MAX || y > first)
		return (0);
	if (y < first)
		return (1);
	gl = grid_get_line(gd, first);
	return (x < gl->osc133_data.prompt_col);
}

/* Scan markers in column order. */
static int
window_copy_scan_fold_line(struct window_copy_fold_scan *scan,
    struct grid_line *gl, u_int y, enum window_copy_fold_scan_mode mode)
{
	struct osc133_data	*od = &gl->osc133_data;
	const u_int		 marker_flags[] = {
		GRID_LINE_START_OUTPUT, GRID_LINE_END_OUTPUT,
		GRID_LINE_START_PROMPT, GRID_LINE_START_COMMAND
	};
	u_int			 columns[] = {
		od->out_start_col, od->out_end_col, od->prompt_col, od->cmd_col
	};
	u_int			 pending, flag, col, i;
	int			 anchors = 0;

	pending = gl->flags & (GRID_LINE_START_PROMPT|GRID_LINE_START_COMMAND|
	    GRID_LINE_START_OUTPUT|GRID_LINE_END_OUTPUT);
	while (pending != 0) {
		/* At equal columns, process C and D before A and B. */
		flag = 0;
		col = UINT_MAX;
		for (i = 0; i < nitems(marker_flags); i++) {
			if ((pending & marker_flags[i]) &&
			    (flag == 0 || columns[i] < col)) {
				flag = marker_flags[i];
				col = columns[i];
			}
		}
		pending &= ~flag;
		if (mode == WINDOW_COPY_FOLD_SCAN_TO_PROMPT &&
		    flag == GRID_LINE_START_PROMPT)
			break;
		switch (flag) {
		case GRID_LINE_START_PROMPT:
			scan->fold.prompt = y;
			scan->fold.line = UINT_MAX;
			scan->fold.flag = 0;
			scan->command = 0;
			scan->output = 0;
			break;
		case GRID_LINE_START_COMMAND:
			scan->command = 1;
			break;
		case GRID_LINE_START_OUTPUT:
			scan->output = 1;
			if (scan->fold.prompt != UINT_MAX) {
				scan->fold.line = y;
				scan->fold.flag = WINDOW_COPY_FOLD_OUTPUT;
				anchors |= WINDOW_COPY_FOLD_OUTPUT;
			}
			break;
		case GRID_LINE_END_OUTPUT:
			/* Use D as the anchor when there is no C. */
			if (!scan->output &&
			    scan->command &&
			    scan->fold.prompt != UINT_MAX) {
				scan->fold.line = y;
				scan->fold.flag = WINDOW_COPY_FOLD_SEPARATOR;
				anchors |= WINDOW_COPY_FOLD_SEPARATOR;
			}
			scan->command = 0;
			scan->output = 0;
			break;
		}
	}
	return (anchors);
}

/* Check whether any source fold is collapsed. */
static int
window_copy_any_fold_collapsed(struct window_copy_mode_data *data)
{
	struct grid			*gd = data->source->grid;
	struct grid_line		*gl;
	struct window_copy_fold_scan	 scan = {
		.fold = { .prompt = UINT_MAX, .line = UINT_MAX }
	};
	u_int				 y;

	y = window_copy_first_prompt(gd);

	/* Initial output uses the flag on source row zero. */
	if (y != 0 &&
	    y != UINT_MAX &&
	    (data->source_flags[0] & WINDOW_COPY_FOLD_INITIAL))
		return (1);

	/* Leading markers belong to the initial fold. */
	for (; y < gd->hsize + gd->sy; y++) {
		gl = grid_get_line(gd, y);
		if (window_copy_scan_fold_line(&scan, gl, y,
		    WINDOW_COPY_FOLD_SCAN_LINE) & data->source_flags[y])
			return (1);
	}
	return (0);
}

/* Set all collapse flags; return whether any changed. */
static int
window_copy_set_all_folds_collapsed(struct window_copy_mode_data *data,
    int collapsed)
{
	struct grid			*gd = data->source->grid;
	struct grid_line		*gl;
	struct window_copy_fold_scan	 scan = {
		.fold = { .prompt = UINT_MAX, .line = UINT_MAX }
	};
	u_int				 y;
	int				 flags, changed = 0;

	y = window_copy_first_prompt(gd);
	if (y != 0 &&
	    y != UINT_MAX &&
	    window_copy_set_fold_collapsed(data, 0, WINDOW_COPY_FOLD_INITIAL,
	    collapsed))
		changed = 1;

	/* Separate command folds start at the first primary prompt. */
	for (; y < gd->hsize + gd->sy; y++) {
		gl = grid_get_line(gd, y);
		flags = window_copy_scan_fold_line(&scan, gl, y,
		    WINDOW_COPY_FOLD_SCAN_LINE);
		if (flags == 0)
			continue;
		if (window_copy_set_fold_collapsed(data, y, flags, collapsed))
			changed = 1;
	}
	return (changed);
}

/* Record a prompt and start its fold. */
static void
window_copy_fold_start_prompt(struct window_copy_mode_data *data,
    struct window_copy_fold_ctx *fold, struct grid_line *sgl,
    struct screen_write_ctx *ctx)
{
	struct screen		*dst = ctx->s;
	struct grid_line	*dgl;
	struct window_copy_line	*line;
	struct osc133_data	*od = &sgl->osc133_data;
	u_int			 dy, flags;

	flags = sgl->flags & (GRID_LINE_START_PROMPT|GRID_LINE_SECOND_PROMPT);
	if (fold->source_x != od->prompt_col || flags == 0)
		return;

	dy = screen_hsize(dst) + dst->cy;

	/* Keep a visible command prefix separate from the next prompt. */
	if ((flags & GRID_LINE_START_PROMPT) && fold->hiding) {
		line = window_copy_get_line_info(data, dy);
		if (line != NULL &&
		    dst->cx != 0 &&
		    !window_copy_line_mapping_matches(line, fold, dst->cx)) {
			screen_write_carriagereturn(ctx);
			screen_write_linefeed(ctx, 0, 8);
			dy = screen_hsize(dst) + dst->cy;
			window_copy_grow_line_info(data,
			    screen_hsize(dst) + screen_size_y(dst));
		}
		window_copy_map_line(data, fold, dst);
	}
	dgl = grid_get_line(dst->grid, dy);

	if (flags & GRID_LINE_START_PROMPT) {
		dgl->flags |= GRID_LINE_START_PROMPT;
		dgl->osc133_data.prompt_col = dst->cx;
		fold->prompt_dy = dy;
		fold->output_line = UINT_MAX;
		fold->output_flag = 0;
		fold->collapsed = 0;
		fold->command = 0;
		fold->hiding = 0;
		fold->tree = 0;
		fold->in_output = 0;
		fold->output_empty = 0;
	}
	if (flags & GRID_LINE_SECOND_PROMPT) {
		dgl->flags |= GRID_LINE_SECOND_PROMPT;
		dgl->osc133_data.prompt_col = dst->cx;
	}
}

/* Record C and attach its fold control to the prompt. */
static void
window_copy_fold_start_output(struct window_copy_mode_data *data,
    struct window_copy_fold_ctx *fold, struct grid_line *sgl,
    struct grid_line *dgl, u_int col)
{
	struct osc133_data	*osc133 = &sgl->osc133_data;

	if ((~sgl->flags & GRID_LINE_START_OUTPUT) ||
	    fold->source_x != osc133->out_start_col)
		return;

	dgl->flags |= GRID_LINE_START_OUTPUT;
	dgl->osc133_data.out_start_col = col;
	fold->output_line = fold->source_y;
	fold->output_flag = WINDOW_COPY_FOLD_OUTPUT;
	fold->tree = 1;
	fold->in_output = 1;
	fold->output_empty = 1;

	/* C before the first prompt belongs to the initial fold. */
	if (fold->initial && fold->prompt_dy == UINT_MAX) {
		fold->collapsed = data->source_flags[0] &
		    WINDOW_COPY_FOLD_INITIAL;
	} else {
		fold->collapsed = data->source_flags[fold->source_y] &
		    fold->output_flag;
	}
	fold->hiding = fold->collapsed;
	if (fold->prompt_dy != UINT_MAX) {
		window_copy_set_line_control(data, fold->prompt_dy,
		    fold->output_line, fold->output_flag, 1);
	}
}

/* Record D and fold the following separator text. */
static void
window_copy_fold_end_output(struct window_copy_mode_data *data,
    struct window_copy_fold_ctx *fold, struct grid_line *sgl,
    struct grid_line *dgl, u_int col)
{
	struct osc133_data	*osc133 = &sgl->osc133_data;

	if ((~sgl->flags & GRID_LINE_END_OUTPUT) ||
	    fold->source_x != osc133->out_end_col)
		return;

	dgl->flags |= GRID_LINE_END_OUTPUT;
	if (sgl->flags & GRID_LINE_END_OUTPUT_STATUS)
		dgl->flags |= GRID_LINE_END_OUTPUT_STATUS;
	dgl->osc133_data.out_end_col = col;
	dgl->osc133_data.exit_status = osc133->exit_status;
	if (fold->in_output &&
	    fold->output_empty &&
	    fold->prompt_dy != UINT_MAX) {
		/* Empty output has no +/- control. */
		window_copy_set_line_control(data, fold->prompt_dy,
		    fold->output_line, fold->output_flag, 0);
	}
	fold->in_output = 0;
	if (fold->output_line == UINT_MAX && fold->command) {
		/* Use D if no C marker was received. */
		fold->output_line = fold->source_y;
		fold->output_flag = WINDOW_COPY_FOLD_SEPARATOR;
		fold->tree = 1;
		fold->collapsed = data->source_flags[fold->source_y] &
		    fold->output_flag;
		if (fold->prompt_dy != UINT_MAX) {
			window_copy_set_line_control(data, fold->prompt_dy,
			    fold->output_line, fold->output_flag, 0);
		}
	}
	if (fold->prompt_dy != UINT_MAX &&
	    (sgl->flags & GRID_LINE_END_OUTPUT_STATUS)) {
		window_copy_set_line_exit_status(data, fold->prompt_dy,
		    osc133->exit_status);
	}
	fold->hiding = fold->collapsed;
	if (fold->initial && fold->prompt_dy == UINT_MAX) {
		fold->hiding = data->source_flags[0] &
		    WINDOW_COPY_FOLD_INITIAL;
	}
	fold->command = 0;
}

/* Mark output or separator text as nonempty. */
static void
window_copy_fold_cell(struct window_copy_mode_data *data,
    struct window_copy_fold_ctx *fold)
{
	if (fold->in_output) {
		fold->output_empty = 0;
		return;
	}
	if (!fold->tree ||
	    fold->output_line == UINT_MAX ||
	    fold->prompt_dy == UINT_MAX)
		return;
	window_copy_set_line_control(data, fold->prompt_dy, fold->output_line,
	    fold->output_flag, 1);
}

/* Skip hidden rows without markers. */
static int
window_copy_fold_hidden_line(struct window_copy_mode_data *data,
    struct window_copy_fold_ctx *fold, struct grid_line *gl)
{
	struct grid		*gd;
	struct grid_cell	 gc;
	u_int			 x;

	if (!fold->hiding ||
	    (gl->flags & GRID_LINE_OSC133_FLAGS) ||
	    (fold->initial && fold->source_y == 0))
		return (0);
	if (fold->in_output && !fold->output_empty)
		return (1);

#ifdef ENABLE_IMAGES
	if (image_grid_line_has_images(gl)) {
		window_copy_fold_cell(data, fold);
		return (1);
	}
#endif
	gd = data->source->grid;
	for (x = 0; x < gl->cellused; x++) {
		grid_get_cell(gd, x, fold->source_y, &gc);
		if (~gc.flags & GRID_FLAG_PADDING) {
			window_copy_fold_cell(data, fold);
			break;
		}
	}
	return (1);
}

/* Keep breaks after visible text and the initial control row. */
static void
window_copy_fold_linefeed(struct screen_write_ctx *ctx,
    struct window_copy_fold_ctx *fold, struct grid_line *gl, u_int total)
{
	if (fold->source_y + 1 == total ||
	    ((gl->flags & GRID_LINE_WRAPPED) && !fold->keep_line))
		return;

	if (fold->hiding &&
	    ctx->s->cx == 0 &&
	    (!fold->initial || fold->source_y != 0))
		return;
	screen_write_carriagereturn(ctx);
	screen_write_linefeed(ctx, gl->flags & GRID_LINE_WRAPPED, 8);
}

/* Keep the first initial-output row as its control. */
static void
window_copy_fold_initial_control(struct window_copy_mode_data *data,
    struct window_copy_fold_ctx *fold, u_int y)
{
	if (!fold->initial || fold->source_y != 0 || fold->source_x != 0)
		return;
	window_copy_set_line_info(data, y, 0, UINT_MAX,
	    WINDOW_COPY_FOLD_INITIAL,
	    WINDOW_COPY_LINE_CONTROL|WINDOW_COPY_LINE_INITIAL);
}

/* Extend the gutter tree over empty output rows. */
static void
window_copy_fold_empty_line(struct window_copy_mode_data *data,
    struct window_copy_fold_ctx *fold, struct grid_line *gl, u_int y)
{
	if (fold->hiding ||
	    !fold->tree ||
	    gl->cellused != 0 ||
	    (gl->flags & (GRID_LINE_START_PROMPT|GRID_LINE_START_OUTPUT|
	    GRID_LINE_END_OUTPUT)))
		return;
	window_copy_set_line_info(data, y, fold->source_y, fold->output_line,
	    fold->output_flag, WINDOW_COPY_LINE_MEMBER);
}

/* Get the unfolded source, or backing when folding is off. */
static struct grid *
window_copy_source_grid(struct window_copy_mode_data *data)
{
	if (data->source != NULL)
		return (data->source->grid);
	return (data->backing->grid);
}

/* Save the source and build a fold view. */
static void
window_copy_create_fold_view(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;

	data->source = data->backing;
	data->backing = NULL;
	data->source_line_count = screen_hsize(data->source) +
	    screen_size_y(data->source);
	data->source_flags = xcalloc(data->source_line_count,
	    sizeof *data->source_flags);
	data->fold_view = 1;
	window_copy_rebuild_backing(wme);
}

/* Restore the unfolded backing. */
static void
window_copy_destroy_fold_view(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;

	screen_free(data->backing);
	free(data->backing);
	data->backing = data->source;
	data->source = NULL;

	/* The source may still have the old pane size. */
	screen_resize_cursor(data->backing, screen_size_x(&data->screen),
	    screen_size_y(&data->screen), 1, 0, 0);
	free(data->source_flags);
	data->source_flags = NULL;
	data->source_line_count = 0;
	free(data->lines);
	data->lines = NULL;
	data->line_count = 0;
	data->output_status_width = 0;
	data->fold_view = 0;
}

/* Include markers beyond stored cells. */
static u_int
window_copy_fold_line_length(struct grid_line *gl)
{
	struct osc133_data	*od = &gl->osc133_data;
	u_int			 length = gl->cellused;

	if ((gl->flags & (GRID_LINE_START_PROMPT|GRID_LINE_SECOND_PROMPT)) &&
	    od->prompt_col > length)
		length = od->prompt_col;
	if ((gl->flags & GRID_LINE_START_COMMAND) && od->cmd_col > length)
		length = od->cmd_col;
	if ((gl->flags & GRID_LINE_START_OUTPUT) && od->out_start_col > length)
		length = od->out_start_col;
	if ((gl->flags & GRID_LINE_END_OUTPUT) && od->out_end_col > length)
		length = od->out_end_col;
	return (length);
}

/* Copy a cell, preserving tabs and image row boundaries. */
static void
window_copy_write_fold_cell(struct window_copy_mode_data *data,
    struct screen_write_ctx *ctx, struct window_copy_fold_ctx *fold,
    const struct grid_cell *gc)
{
	struct screen		*dst = ctx->s;
	struct grid_line	*gl;
	struct grid_cell	 cell;
	u_int			 y;

	if (!fold->keep_line && fold->source_x >= fold->tab_end) {
		screen_write_cell(ctx, gc);

		/* Record blank cells skipped by screen_write_cell. */
		y = screen_hsize(dst) + dst->cy;
		gl = grid_get_line(dst->grid, y);
		if (gl->cellused < dst->cx)
			grid_set_cell(dst->grid, dst->cx - 1, y, gc);
		return;
	}

	if (!fold->keep_line && dst->cx == screen_size_x(dst)) {
		screen_write_linefeed(ctx, 1, 8);
		screen_write_carriagereturn(ctx);
		window_copy_grow_line_info(data,
		    screen_hsize(dst) + screen_size_y(dst));
		window_copy_map_line(data, fold, dst);
	}
	y = screen_hsize(dst) + dst->cy;
	if (fold->keep_line)
		grid_set_cell(dst->grid, dst->cx, y, gc);
	else {
		/* Keep TAB on its first column and padding on the others. */
		memcpy(&cell, gc, sizeof cell);
		cell.data.width = 1;
		grid_set_cell(dst->grid, dst->cx, y, &cell);
	}
	dst->cx++;
}

#ifdef ENABLE_IMAGES
/* Copy image runs; width zero flushes the pending run. */
static void
window_copy_fold_images(struct window_copy_image_ctx *images,
    struct window_copy_fold_ctx *fold, u_int width)
{
	struct screen	*dst = images->backing;
	u_int		 x, y;

	/* screen_write_cell may drop an overwide cell. */
	if (width > dst->cx)
		width = 0;

	if (width != 0) {
		x = dst->cx - width;
		y = screen_hsize(dst) + dst->cy;
		if (images->width != 0 &&
		    images->source_x + images->width == fold->source_x &&
		    images->backing_x + images->width == x &&
		    images->backing_y == y) {
			images->width += width;
			return;
		}
	}
	if (images->width != 0) {
		image_grid_copy_area(dst->grid, images->backing_x,
		    images->backing_y, images->source->grid, images->source_x,
		    images->source_y, images->width, 1);
	}
	images->width = width;
	if (width == 0)
		return;
	images->source_x = fold->source_x;
	images->source_y = fold->source_y;
	images->backing_x = x;
	images->backing_y = y;
}
#endif

/* Build the backing without collapsed output. */
static void
window_copy_rebuild_backing(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*src = data->source, *dst;
	struct grid			*sgd;
	struct grid_line		*sgl, *dgl;
	struct screen_write_ctx		 ctx;
	struct grid_cell		 gc;
	struct osc133_data		*osc133;
	struct window_copy_fold_ctx	 fold = {
		.prompt_dy = UINT_MAX,
		.output_line = UINT_MAX
	};
	u_int				 y, x, total, last, dy, sx, end;
	int				 was_hiding, content;
#ifdef ENABLE_IMAGES
	struct window_copy_image_ctx	 images = {0};
	u_int				 image_width;
	int				 image_tail;
#endif

	sgd = src->grid;
	total = sgd->hsize + sgd->sy;
	sx = screen_size_x(&data->screen);
	dst = xcalloc(1, sizeof *dst);

	/* Wrapping may add rows; retain them all. */
	screen_init(dst, sx, screen_size_y(&data->screen), UINT_MAX);
#ifdef ENABLE_IMAGES
	images.source = src;
	images.backing = dst;
#endif
	free(data->lines);
	data->lines = NULL;
	data->line_count = 0;
	window_copy_grow_line_info(data, total);

	/* Skip unused trailing rows to avoid scrolling the view. */
	last = total;
	while (last > 1) {
		sgl = grid_get_line(sgd, last - 1);
		if (sgl->cellused != 0 || (sgl->flags & GRID_LINE_OSC133_FLAGS))
			break;
#ifdef ENABLE_IMAGES
		if (image_grid_line_has_images(sgl))
			break;
#endif
		last--;
	}
	y = window_copy_first_prompt(sgd);

	if (y != 0 && y != UINT_MAX)
		fold.initial = 1;

	screen_write_start(&ctx, dst);

	for (y = 0; y < last; y++) {
		/* Track columns across wrapped source rows. */
		if (y != 0) {
			sgl = grid_get_line(sgd, y - 1);
			if (sgl->flags & GRID_LINE_WRAPPED)
				fold.wrapped_x += sgl->cellused;
			else {
				fold.wrapped_y = y;
				fold.wrapped_x = 0;
			}
		}
		fold.source_y = y;
		sgl = grid_get_line(sgd, y);
		fold.tab_end = 0;
#ifdef ENABLE_IMAGES
		fold.keep_line = image_grid_line_has_images(sgl);
#endif
		if (window_copy_fold_hidden_line(data, &fold, sgl)) {
			/* Keep any hard break after the visible prefix. */
			window_copy_fold_linefeed(&ctx, &fold, sgl, last);
			continue;
		}

		/* Keep image rows separate from preceding wrapped text. */
		if (!fold.hiding &&
		    dst->cx != 0 &&
		    (dst->cx == sx || fold.keep_line)) {
			screen_write_linefeed(&ctx, 1, 8);
			screen_write_carriagereturn(&ctx);
		}
		osc133 = &sgl->osc133_data;
		end = window_copy_fold_line_length(sgl);

		/* Scan markers after the last cell too. */
		for (x = 0; x <= end; x++) {
			window_copy_grow_line_info(data,
			    screen_hsize(dst) + screen_size_y(dst));
			was_hiding = fold.hiding;
			fold.source_x = x;
			if (!fold.hiding)
				window_copy_map_line(data, &fold, dst);

			/* Process markers even in hidden output. */
			dy = screen_hsize(dst) + dst->cy;
			dgl = grid_get_line(dst->grid, dy);
			window_copy_fold_initial_control(data, &fold, dy);
			window_copy_fold_start_output(data, &fold, sgl, dgl,
			    dst->cx);
			window_copy_fold_end_output(data, &fold, sgl, dgl,
			    dst->cx);

			/* Process C and D before A at the same column. */
			window_copy_fold_start_prompt(data, &fold, sgl, &ctx);
			if ((sgl->flags & GRID_LINE_START_COMMAND) &&
			    x == osc133->cmd_col) {
				dy = screen_hsize(dst) + dst->cy;
				dgl = grid_get_line(dst->grid, dy);
				dgl->flags |= GRID_LINE_START_COMMAND;
				dgl->osc133_data.cmd_col = dst->cx;
				fold.command = 1;
			}
			if (was_hiding && !fold.hiding)
				window_copy_map_line(data, &fold, dst);
			if (x == end) {
				dy = screen_hsize(dst) + dst->cy;
				break;
			}
			grid_get_cell(sgd, x, y, &gc);
			if (gc.flags & GRID_FLAG_TAB)
				fold.tab_end = x + gc.data.width;
			if ((gc.flags & GRID_FLAG_PADDING) &&
			    x >= fold.tab_end &&
			    !fold.keep_line)
				continue;

			content = x < sgl->cellused &&
			    (~gc.flags & GRID_FLAG_PADDING);
#ifdef ENABLE_IMAGES
			if (!content && fold.keep_line) {
				content = image_grid_area_has_images(sgd, x, y,
				    1, 1);
			}
#endif
			if (content)
				window_copy_fold_cell(data, &fold);

			if (fold.hiding)
				continue;
			window_copy_write_fold_cell(data, &ctx, &fold, &gc);
			dy = screen_hsize(dst) + dst->cy;
#ifdef ENABLE_IMAGES
			if (fold.keep_line)
				window_copy_fold_images(&images, &fold, 1);
#endif
			if (fold.tree) {
				window_copy_set_line_info(data, dy, y,
				    fold.output_line, fold.output_flag,
				    WINDOW_COPY_LINE_MEMBER);
			}
		}
#ifdef ENABLE_IMAGES
		if (fold.keep_line) {
			/* Images may extend beyond stored text. */
			image_tail = end < sgd->sx &&
			    image_grid_area_has_images(sgd, end, y,
			    sgd->sx - end, 1);
			if (image_tail)
				window_copy_fold_cell(data, &fold);
			window_copy_fold_images(&images, &fold, 0);

			if (image_tail && !fold.hiding && dst->cx < sx) {
				image_width = sgd->sx - end;
				if (image_width > sx - dst->cx)
					image_width = sx - dst->cx;
				image_grid_copy_area(dst->grid, dst->cx, dy,
				    sgd, end, y, image_width, 1);
			}
			if (!fold.hiding && fold.tree) {
				window_copy_set_line_info(data, dy, y,
				    fold.output_line, fold.output_flag,
				    WINDOW_COPY_LINE_MEMBER);
			}
		}
#endif
		window_copy_fold_empty_line(data, &fold, sgl, dy);
		window_copy_fold_linefeed(&ctx, &fold, sgl, last);
		if (fold.initial && y == 0) {
			fold.tree = 1;
			fold.hiding = data->source_flags[0] &
			    WINDOW_COPY_FOLD_INITIAL;
		}
	}
	screen_write_stop(&ctx);
	if (data->backing != NULL) {
		screen_free(data->backing);
		free(data->backing);
	}
	data->backing = dst;

	/* Clamp positions before expanding gutter formats. */
	if (data->oy > screen_hsize(dst))
		data->oy = screen_hsize(dst);
	if (data->cy >= screen_size_y(dst))
		data->cy = screen_size_y(dst) - 1;
	window_copy_update_exit_status_width(wme);
}

/*
 * Snapshot the source grid's monotonic scroll counters so the next incremental
 * sync can tell how much history was added or collected since this point.
 */
static void
window_copy_sync_snapshot(struct window_copy_mode_data *data, struct grid *src)
{
	data->sync_added = src->scroll_added;
	data->sync_collected = src->scroll_collected;
	data->sync_generation = src->scroll_generation;
	data->sync_resize_generation = src->resize_generation;
}

/*
 * Reconcile the backing screen with the live pane grid in place, copying only
 * the history that scrolled in or was collected since the last snapshot rather
 * than cloning the whole scrollback. The result is identical to a fresh
 * window_copy_clone_screen, so the caller repositions and redraws the same way
 * for both paths. Returns 1 on success, or 0 if the caller must fall back to a
 * full clone (different source pane, geometry or generation change, or counter
 * deltas that do not add up).
 */
static int
window_copy_sync_backing(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct window_pane		*wp = wme->swp;
	struct screen			*src = &wp->base;
	struct screen			*dst = data->backing;
	struct grid			*sg = src->grid;
	struct grid			*dg;
	u_int				 sy, old_hsize, new_hsize;
	u_int				 added, collected, kept;
	u_int				 old_count, new_count;

	/*
	 * Only a pane's own live grid is tracked incrementally. A different
	 * source pane (copy-mode -s) goes through clone_screen, which also
	 * trims trailing blank lines that this path does not.
	 */
	if (data->viewmode || wme->swp != wme->wp)
		return (0);
	if (data->fold_view)
		dst = data->source;
	dg = dst->grid;
	sy = sg->sy;
	old_hsize = dg->hsize;
	new_hsize = sg->hsize;

	/* A resize can expose history for editing. */
	if (sg->sx != dg->sx || sg->sy != dg->sy ||
	    sg->scroll_generation != data->sync_generation ||
	    sg->resize_generation != data->sync_resize_generation)
		return (0);

	added = sg->scroll_added - data->sync_added;
	collected = sg->scroll_collected - data->sync_collected;

	/*
	 * Reject anything that does not balance: counter wrap, a history-limit
	 * change that collected past the snapshot, or arithmetic that does not
	 * reproduce the new history size.
	 */
	if (added > (u_int)INT_MAX || collected > (u_int)INT_MAX ||
	    collected > old_hsize || old_hsize + added < collected ||
	    old_hsize + added - collected != new_hsize)
		return (0);

	/* Clearing the top row can unwrap the last history row. */
	kept = old_hsize - collected;
	if (kept != 0 && (~sg->linedata[kept - 1].flags & GRID_LINE_WRAPPED))
		dg->linedata[old_hsize - 1].flags &= ~GRID_LINE_WRAPPED;
	if (data->fold_view) {
		old_count = old_hsize + sy;
		new_count = new_hsize + sy;
		if (collected != 0) {
			memmove(data->source_flags,
			    data->source_flags + collected,
			    (old_count - collected) *
			    sizeof *data->source_flags);
		}
		data->source_flags = xreallocarray(data->source_flags,
		    new_count, sizeof *data->source_flags);
		if (new_count > old_count - collected) {
			memset(data->source_flags + old_count - collected, 0,
			    (new_count - (old_count - collected)) *
			    sizeof *data->source_flags);
		}
		data->source_line_count = new_count;
	}

	if (added == 0 && collected == 0)
		grid_duplicate_lines(dg, dg->hsize, sg, sg->hsize, sy);
	else {
		/* Drop the oldest lines and shift the rest down. */
		if (collected > 0) {
			grid_free_lines(dg, 0, collected);
			memmove(&dg->linedata[0], &dg->linedata[collected],
			    (old_hsize + sy - collected) *
			    sizeof *dg->linedata);
			memset(&dg->linedata[old_hsize + sy - collected], 0,
			    collected * sizeof *dg->linedata);
		}

		/* Resize linedata for the new history and visible screen. */
		if (new_hsize + sy != old_hsize + sy - collected) {
			dg->linedata = xreallocarray(dg->linedata,
			    new_hsize + sy, sizeof *dg->linedata);
			memset(&dg->linedata[old_hsize + sy - collected], 0,
			    (new_hsize - kept) * sizeof *dg->linedata);
		}

		/*
		 * Set hsize before copying so grid_duplicate_lines does not
		 * clamp the count to the old, smaller grid size.
		 */
		dg->hsize = new_hsize;

		/* Copy the newly scrolled history, then refresh the view. */
		if (added > 0)
			grid_duplicate_lines(dg, kept, sg, kept, added);
		grid_duplicate_lines(dg, new_hsize, sg, new_hsize, sy);
	}

	dg->hscrolled = sg->hscrolled;

	/* Match clone_screen's backing cursor placement. */
	if (src->cy > dg->sy - 1) {
		dst->cx = 0;
		dst->cy = dg->sy - 1;
	} else {
		dst->cx = src->cx;
		dst->cy = src->cy;
	}
	if (data->fold_view)
		window_copy_rebuild_backing(wme);

	return (1);
}

static struct window_copy_mode_data *
window_copy_common_init(struct window_mode_entry *wme)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data;
	struct options			*oo = wp->window->options;
	struct screen			*base = &wp->base;
	struct screen			*s;

	wme->data = data = xcalloc(1, sizeof *data);
	s = &data->screen;

	data->cursordrag = CURSORDRAG_NONE;
	data->lineflag = LINE_SEL_NONE;
	data->selflag = SEL_CHAR;
	data->keepflag = options_get_number(oo, "copy-mode-keep-column");

	if (wp->searchstr != NULL) {
		data->searchtype = WINDOW_COPY_SEARCHUP;
		data->searchregex = wp->searchregex;
		data->searchstr = xstrdup(wp->searchstr);
	} else {
		data->searchtype = WINDOW_COPY_OFF;
		data->searchregex = 0;
		data->searchstr = NULL;
	}
	data->searchx = -1;
	data->searchy = -1;
	data->searcho = -1;
	data->searchcount = -1;
	data->searchindex = -1;
	data->searchall = 1;

	data->jumptype = WINDOW_COPY_OFF;
	data->jumpchar = NULL;
	data->line_numbers = 1;

	screen_init(s, screen_size_x(base), screen_size_y(base), 0);
	screen_set_copy_cursor(s, oo);
	data->modekeys = options_get_number(oo, "mode-keys");

	evtimer_set(&data->dragtimer, window_copy_scroll_timer, wme);
	evtimer_set(&data->refresh_timer, window_copy_refresh_timer, wme);

	return (data);
}

static struct screen *
window_copy_init(struct window_mode_entry *wme,
    __unused struct cmdq_item *item, __unused struct cmd_find_state *fs,
    struct args *args)
{
	struct window_pane		*wp = wme->swp;
	struct window_copy_mode_data	*data;
	struct screen			*base = &wp->base;
	struct screen_write_ctx		 ctx;
	struct window_copy_fold		 fold;
	u_int				 i, cx, cy;
	int				 restored = 0;

	data = window_copy_common_init(wme);
	data->backing = window_copy_clone_screen(base, &data->screen, &cx, &cy,
	    wme->swp != wme->wp);
	if (args_has(args, 'c')) {
		window_copy_create_fold_view(wme);
		window_copy_set_all_folds_collapsed(data, 1);
		window_copy_rebuild_backing(wme);
	} else if (args_has(args, 'U')) {
		window_copy_create_fold_view(wme);
	}
	window_copy_sync_snapshot(data, base->grid);

	data->cx = cx;
	if (data->fold_view) {
		restored = window_copy_restore_cursor(wme, cx, cy);
		if (!restored && window_copy_find_fold(wme, cx, cy, &fold))
			restored = window_copy_restore_command_end(wme, &fold);
		if (!restored)
			restored = window_copy_restore_before(wme, cy);
	}
	if (!restored)
		window_copy_show_line(data, cy);

	data->scroll_exit = args_has(args, 'e');
	data->hide_position = args_has(args, 'H');

	if (base->hyperlinks != NULL) {
		hyperlinks_free(data->screen.hyperlinks);
		data->screen.hyperlinks = hyperlinks_copy(base->hyperlinks);
	}
	window_copy_update_view(wme);
	data->screen.cx = window_copy_cursor_offset(wme, data->cx);
	data->screen.cy = data->cy;
	data->mx = data->cx;
	data->my = screen_hsize(data->backing) + data->cy - data->oy;
	data->showmark = 0;

#ifdef ENABLE_IMAGES
	window_copy_update_image_refresh(data);
#endif
	screen_write_start(&ctx, &data->screen);
	for (i = 0; i < screen_size_y(&data->screen); i++)
		window_copy_write_line(wme, &ctx, i);
	screen_write_cursormove(&ctx, window_copy_cursor_offset(wme, data->cx),
	    data->cy, 0);
	screen_write_stop(&ctx);

	data->recentre_state = RECENTRE_MIDDLE;
	data->recentre_line = 0;

	return (&data->screen);
}

static struct screen *
window_copy_view_init(struct window_mode_entry *wme,
    __unused struct cmdq_item *item, __unused struct cmd_find_state *fs,
    __unused struct args *args)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data;
	struct screen			*base = &wp->base;
	u_int				 sx = screen_size_x(base);

	data = window_copy_common_init(wme);
	data->viewmode = 1;
	data->line_numbers = 0;

	data->backing = xmalloc(sizeof *data->backing);
	screen_init(data->backing, sx, screen_size_y(base), UINT_MAX);
	data->ictx = input_init(NULL, NULL);
	data->mx = data->cx;
	data->my = screen_hsize(data->backing) + data->cy - data->oy;
	data->showmark = 0;

	return (&data->screen);
}

static void
window_copy_free(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;

	evtimer_del(&data->dragtimer);
	evtimer_del(&data->refresh_timer);

	free(data->searchmark);
	free(data->searchpos);
	free(data->searchstr);
	free(data->jumpchar);

	if (data->ictx != NULL)
		input_free(data->ictx);
	if (data->source != NULL) {
		screen_free(data->source);
		free(data->source);
	}
	screen_free(data->backing);
	free(data->backing);
	free(data->source_flags);
	free(data->lines);

	screen_free(&data->screen);
	free(data);
}

void
window_copy_add(struct window_pane *wp, int parse, const char *fmt, ...)
{
	va_list	ap;

	va_start(ap, fmt);
	window_copy_vadd(wp, parse, fmt, ap);
	va_end(ap);
}

static void
window_copy_init_ctx_cb(__unused struct screen_write_ctx *ctx,
    __unused struct tty_ctx *ttyctx)
{
}

void
window_copy_vadd(struct window_pane *wp, int parse, const char *fmt, va_list ap)
{
	struct window_mode_entry	*wme = TAILQ_FIRST(&wp->modes);
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*backing = data->backing;
	struct screen_write_ctx	 	 backing_ctx, ctx;
	struct grid_cell		 gc;
	u_int				 old_hsize, old_cy;
	char				*text;

	old_hsize = screen_hsize(data->backing);
	screen_write_start(&backing_ctx, backing);
	if (data->backing_written) {
		/*
		 * On the second or later line, do a CRLF before writing
		 * (so it's on a new line).
		 */
		screen_write_carriagereturn(&backing_ctx);
		screen_write_linefeed(&backing_ctx, 0, 8);
	} else
		data->backing_written = 1;
	old_cy = backing->cy;
	if (parse) {
		xvasprintf(&text, fmt, ap);
		input_parse_screen(data->ictx, backing, window_copy_init_ctx_cb,
		    data, text, strlen(text));
		free(text);
	} else {
		memcpy(&gc, &grid_default_cell, sizeof gc);
		screen_write_vnputs(&backing_ctx, 0, &gc, fmt, ap);
	}
	screen_write_stop(&backing_ctx);

	data->oy += screen_hsize(data->backing) - old_hsize;

	screen_write_start_pane(&ctx, wp, &data->screen);

	/*
	 * If the history has changed, draw the top line.
	 * (If there's any history at all, it has changed.)
	 */
	if (screen_hsize(data->backing))
		window_copy_redraw_lines(wme, 0, 1);

	/* Write the new lines. */
	window_copy_redraw_lines(wme, old_cy, backing->cy - old_cy + 1);

	screen_write_stop(&ctx);
}

void
window_copy_scroll(struct window_pane *wp, int sl_mpos, u_int my,
    u_int tty_oy, int scroll_exit)
{
	struct window_mode_entry	*wme = TAILQ_FIRST(&wp->modes);

	if (wme != NULL) {
		window_redraw_active_switch(wp->window, wp, 1);
		window_set_active_pane(wp->window, wp, 0);
		window_copy_scroll1(wme, wp, sl_mpos, my, tty_oy, scroll_exit);
	}
}

/* Decide whether vertical movement should follow the line end. */
static int
window_copy_follow_end_of_line(struct window_mode_entry *wme, u_int px)
{
	struct window_copy_mode_data	*data = wme->data;

	if (data->keepflag || data->cx == px)
		return (0);
	return (data->cx >= data->lastsx || data->cx > px);
}

static void
window_copy_scroll1(struct window_mode_entry *wme, struct window_pane *wp,
    int sl_mpos, u_int my, u_int tty_oy, int scroll_exit)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int				 ox, oy, px, py, n, offset, size;
	u_int				 new_offset;
	u_int				 slider_height = wp->sb_slider_h;
	u_int				 sb_height = wp->sy, sb_top = wp->yoff;
	u_int				 sy = screen_size_y(data->backing);
	u_int				 my_w;
	int				 new_slider_y, delta;

	/*
	 * sl_mpos is where in the slider the user is dragging, mouse is
	 * dragging this y point relative to top of slider.
	 *
	 * my is a raw tty y coordinate; sb_top (= wp->yoff) is a window
	 * coordinate. Convert my to window coordinates by adding tty_oy (the
	 * window pan offset). sl_mpos already has the status lines adjustment
	 * baked in (see server_client_check_mouse), so no further status lines
	 * correction is needed here.
	 */
	my_w = my + tty_oy;
	if (my_w <= sb_top + (u_int)sl_mpos) {
		/* Slider banged into top. */
		new_slider_y = sb_top - wp->yoff;
	} else if (my_w - sl_mpos > sb_top + sb_height - slider_height) {
		/* Slider banged into bottom. */
		new_slider_y = sb_top - wp->yoff + (sb_height - slider_height);
	} else {
		/* Slider is somewhere in the middle. */
		new_slider_y = my_w - wp->yoff - sl_mpos;
	}

	if (TAILQ_FIRST(&wp->modes) == NULL ||
	    window_copy_get_current_offset(wp, &offset, &size) == 0)
		return;

	/*
	 * See redraw_draw_pane_scrollbar - this is the inverse of the
	 * formula used there.
	 */
	new_offset = new_slider_y * ((float)(size + sb_height) / sb_height);
	delta = (int)offset - new_offset;

	/*
	 * Move pane view around based on delta relative to the cursor,
	 * maintaining the selection.
	 */
	oy = screen_hsize(data->backing) + data->cy - data->oy;
	ox = window_copy_cursor_limit(wme, oy, 0);

	if (data->keepflag || data->cx != ox) {
		data->lastcx = data->cx;
		data->lastsx = ox;
	}
	data->cx = data->lastcx;

	if (delta >= 0) {
		n = (u_int)delta;
		if (data->oy + n > screen_hsize(data->backing)) {
			data->oy = screen_hsize(data->backing);
			if (data->cy < n)
				data->cy = 0;
			else
				data->cy -= n;
		} else
			data->oy += n;
	} else {
		n = (u_int)-delta;
		if (data->oy < n) {
			data->oy = 0;
			if (data->cy + (n - data->oy) >= sy)
				data->cy = sy - 1;
			else
				data->cy += n - data->oy;
		} else
			data->oy -= n;
	}

	/* Don't also drag tail when dragging a scrollbar, it looks weird. */
	data->cursordrag = CURSORDRAG_NONE;

	if (data->screen.sel == NULL || !data->rectflag) {
		py = screen_hsize(data->backing) + data->cy - data->oy;
		px = window_copy_cursor_limit(wme, py, 0);
		if (window_copy_follow_end_of_line(wme, px))
			window_copy_cursor_end_of_line(wme);
	}

	if (scroll_exit && data->oy == 0 && data->screen.sel == NULL) {
		window_pane_reset_mode(wp);
		return;
	}

	if (data->searchmark != NULL && !data->timeout)
		window_copy_search_marks(wme, NULL, data->searchregex, 1);
	window_copy_update_selection_view(wme, 1, 0);
	window_pane_scrollbar_show(wp, 1);
	window_copy_redraw_screen(wme);
}

void
window_copy_pageup(struct window_pane *wp, int half_page)
{
	window_copy_pageup1(TAILQ_FIRST(&wp->modes), half_page);
}

static void
window_copy_pageup1(struct window_mode_entry *wme, int half_page)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	u_int				 n, ox, oy, px, py;

	oy = screen_hsize(data->backing) + data->cy - data->oy;
	ox = window_copy_cursor_limit(wme, oy, 0);

	if (data->keepflag || data->cx != ox) {
		data->lastcx = data->cx;
		data->lastsx = ox;
	}
	data->cx = data->lastcx;

	n = 1;
	if (screen_size_y(s) > 2) {
		if (half_page)
			n = screen_size_y(s) / 2;
		else
			n = screen_size_y(s) - 2;
	}

	if (data->oy + n > screen_hsize(data->backing)) {
		data->oy = screen_hsize(data->backing);
		if (data->cy < n)
			data->cy = 0;
		else
			data->cy -= n;
	} else
		data->oy += n;

	if (data->screen.sel == NULL || !data->rectflag) {
		py = screen_hsize(data->backing) + data->cy - data->oy;
		px = window_copy_cursor_limit(wme, py, 0);
		if (window_copy_follow_end_of_line(wme, px))
			window_copy_cursor_end_of_line(wme);
	}

	if (data->searchmark != NULL && !data->timeout)
		window_copy_search_marks(wme, NULL, data->searchregex, 1);
	window_copy_update_selection(wme, 1, 0);
	window_pane_scrollbar_show(wme->wp, 1);
	window_copy_redraw_screen(wme);
}

void
window_copy_pagedown(struct window_pane *wp, int half_page, int scroll_exit)
{
	if (window_copy_pagedown1(TAILQ_FIRST(&wp->modes), half_page,
	    scroll_exit)) {
		window_pane_reset_mode(wp);
		return;
	}
}

static int
window_copy_pagedown1(struct window_mode_entry *wme, int half_page,
    int scroll_exit)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	u_int				 n, ox, oy, px, py;

	oy = screen_hsize(data->backing) + data->cy - data->oy;
	ox = window_copy_cursor_limit(wme, oy, 0);

	if (data->keepflag || data->cx != ox) {
		data->lastcx = data->cx;
		data->lastsx = ox;
	}
	data->cx = data->lastcx;

	n = 1;
	if (screen_size_y(s) > 2) {
		if (half_page)
			n = screen_size_y(s) / 2;
		else
			n = screen_size_y(s) - 2;
	}

	if (data->oy < n) {
		data->oy = 0;
		if (data->cy + (n - data->oy) >= screen_size_y(data->backing))
			data->cy = screen_size_y(data->backing) - 1;
		else
			data->cy += n - data->oy;
	} else
		data->oy -= n;

	if (data->screen.sel == NULL || !data->rectflag) {
		py = screen_hsize(data->backing) + data->cy - data->oy;
		px = window_copy_cursor_limit(wme, py, 0);
		if (window_copy_follow_end_of_line(wme, px))
			window_copy_cursor_end_of_line(wme);
	}

	if (scroll_exit && data->oy == 0 && data->screen.sel == NULL)
		return (1);
	if (data->searchmark != NULL && !data->timeout)
		window_copy_search_marks(wme, NULL, data->searchregex, 1);
	window_copy_update_selection(wme, 1, 0);
	window_pane_scrollbar_show(wme->wp, 1);
	window_copy_redraw_screen(wme);
	return (0);
}

static void
window_copy_previous_paragraph(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int				 oy;

	oy = screen_hsize(data->backing) + data->cy - data->oy;

	while (oy > 0 && window_copy_find_length(wme, oy) == 0)
		oy--;

	while (oy > 0 && window_copy_find_length(wme, oy) > 0)
		oy--;

	window_copy_scroll_to(wme, 0, oy, 0);
}

static void
window_copy_next_paragraph(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	u_int				 maxy, ox, oy;

	oy = screen_hsize(data->backing) + data->cy - data->oy;
	maxy = screen_hsize(data->backing) + screen_size_y(s) - 1;

	while (oy < maxy && window_copy_find_length(wme, oy) == 0)
		oy++;

	while (oy < maxy && window_copy_find_length(wme, oy) > 0)
		oy++;

	ox = window_copy_find_length(wme, oy);
	window_copy_scroll_to(wme, ox, oy, 0);
}

char *
window_copy_get_word(struct window_pane *wp, u_int x, u_int y)
{
	struct window_mode_entry	*wme = TAILQ_FIRST(&wp->modes);
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*gd = data->backing->grid;

	if (x < data->line_width)
		return (NULL);
	x = window_copy_cursor_unoffset(wme, x);
	return (format_grid_word(gd, x, gd->hsize + y - data->oy));
}

char *
window_copy_get_line(struct window_pane *wp, u_int y)
{
	struct window_mode_entry	*wme = TAILQ_FIRST(&wp->modes);
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*gd = data->backing->grid;

	return (format_grid_line(gd, gd->hsize + y - data->oy));
}

char *
window_copy_get_hyperlink(struct window_pane *wp, u_int x, u_int y)
{
	struct window_mode_entry	*wme = TAILQ_FIRST(&wp->modes);
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*gd = data->screen.grid;

	return (format_grid_hyperlink(gd, x, gd->hsize + y, wp->screen));
}

/* Get the hyperlink under the copy-mode cursor. */
static void *
window_copy_cursor_hyperlink_cb(struct format_tree *ft)
{
	struct window_pane		*wp = format_get_pane(ft);
	struct window_mode_entry	*wme = TAILQ_FIRST(&wp->modes);
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	struct grid			*gd = s->grid;
	u_int				 x;

	x = window_copy_cursor_offset(wme, data->cx);
	return (format_grid_hyperlink(gd, x, gd->hsize + data->cy, s));
}

static void *
window_copy_cursor_word_cb(struct format_tree *ft)
{
	struct window_pane		*wp = format_get_pane(ft);
	struct window_mode_entry	*wme = TAILQ_FIRST(&wp->modes);
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*gd = data->backing->grid;

	return (format_grid_word(gd, data->cx, gd->hsize + data->cy - data->oy));
}

static void *
window_copy_cursor_line_cb(struct format_tree *ft)
{
	struct window_pane		*wp = format_get_pane(ft);
	struct window_mode_entry	*wme = TAILQ_FIRST(&wp->modes);
	struct window_copy_mode_data	*data = wme->data;

	return (window_copy_get_line(wp, data->cy));
}

static void *
window_copy_search_match_cb(struct format_tree *ft)
{
	struct window_pane		*wp = format_get_pane(ft);
	struct window_mode_entry	*wme = TAILQ_FIRST(&wp->modes);
	struct window_copy_mode_data	*data = wme->data;

	return (window_copy_match_at_cursor(data));
}

static void
window_copy_formats(struct window_mode_entry *wme, struct format_tree *ft)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int				 hsize = screen_hsize(data->backing);
	u_int				 position, limit;
	struct grid_line		*gl;
	time_t				 t;

	gl = grid_get_line(data->backing->grid, hsize - data->oy);
	t = grid_line_time(gl);
	format_add(ft, "top_line_time", "%llu", (unsigned long long)t);

	format_add(ft, "scroll_position", "%d", data->oy);
	if (window_copy_line_number_is_absolute(wme)) {
		position = hsize - data->oy + 1;
		limit = hsize + screen_size_y(data->backing);
		if (data->fold_view) {
			position = window_copy_source_line(data,
			    hsize - data->oy) + 1;
			limit = data->source_line_count;
		}
	} else {
		position = data->oy;
		limit = hsize;
	}
	format_add(ft, "copy_position", "%u", position);
	format_add(ft, "copy_position_limit", "%u", limit);
	format_add(ft, "copy_line_numbers", "%d",
	    window_copy_line_numbers_active(wme));
	format_add(ft, "copy_fold_view", "%d", data->fold_view);
	format_add(ft, "refresh_active", "%d", data->refresh_active);
	format_add(ft, "rectangle_toggle", "%d", data->rectflag);

	format_add(ft, "copy_cursor_x", "%d", data->cx);
	format_add(ft, "copy_cursor_y", "%d", data->cy);

	if (data->screen.sel != NULL) {
		format_add(ft, "selection_start_x", "%d", data->selx);
		format_add(ft, "selection_start_y", "%d", data->sely);
		format_add(ft, "selection_end_x", "%d", data->endselx);
		format_add(ft, "selection_end_y", "%d", data->endsely);

		if (data->cursordrag != CURSORDRAG_NONE)
			format_add(ft, "selection_active", "1");
		else
			format_add(ft, "selection_active", "0");
		if (data->modekeys == MODEKEY_VI ||
		    data->endselx != data->selx ||
		    data->endsely != data->sely)
			format_add(ft, "selection_present", "1");
		else
			format_add(ft, "selection_present", "0");
	} else {
		format_add(ft, "selection_active", "0");
		format_add(ft, "selection_present", "0");
	}

	switch (data->selflag) {
	case SEL_CHAR:
		format_add(ft, "selection_mode", "char");
		break;
	case SEL_WORD:
		format_add(ft, "selection_mode", "word");
		break;
	case SEL_LINE:
		format_add(ft, "selection_mode", "line");
		break;
	}

	format_add(ft, "search_present", "%d", data->searchmark != NULL);
	format_add(ft, "search_timed_out", "%d", data->timeout);
	if (data->searchcount != -1) {
		format_add(ft, "search_count_present", "1");
		format_add(ft, "search_count", "%d", data->searchcount);
		format_add(ft, "search_count_partial", "%d", data->searchmore);
		if (data->searchindex != -1)
			format_add(ft, "search_count_current", "%d",
			    data->searchindex);
	}
	format_add_cb(ft, "search_match", window_copy_search_match_cb);

	format_add_cb(ft, "copy_cursor_word", window_copy_cursor_word_cb);
	format_add_cb(ft, "copy_cursor_line", window_copy_cursor_line_cb);
	format_add_cb(ft, "copy_cursor_hyperlink",
	    window_copy_cursor_hyperlink_cb);
}

static struct screen *
window_copy_get_screen(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;

	return (data->backing);
}

/* Keep the old cells for the caller's redraw of the visible screen. */
static void
window_copy_size_changed(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	int				 search = (data->searchmark != NULL);
	int				 searchindex = data->searchindex;

	window_copy_clear_marks(wme);
	data->searchindex = searchindex;
	window_copy_clear_selection(wme);
	window_copy_update_view(wme);

	if (search && !data->timeout)
		window_copy_search_marks(wme, NULL, data->searchregex, 0);
	data->searchx = data->cx;
	data->searchy = data->cy;
	data->searcho = data->oy;
}

static void
window_copy_resize(struct window_mode_entry *wme, u_int sx, u_int sy)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	struct grid			*gd = data->backing->grid;
	u_int				 cx, cy, wx, wy, mwx, mwy, hsize;
	u_int				 source_x, source_y;
	int				 reflow;

	if (screen_size_x(s) == sx && screen_size_y(s) == sy)
		return;

	/* Rebuild from source even when no output is collapsed. */
	if (data->fold_view) {
		window_copy_get_cursor_source(wme, &source_x, &source_y);
		screen_resize(s, sx, sy, 0);
		window_copy_rebuild_backing(wme);
		if (!window_copy_restore_cursor(wme, source_x, source_y)) {
			hsize = screen_hsize(data->backing);
			if (data->oy > hsize)
				data->oy = hsize;
			if (data->cy >= sy)
				data->cy = sy - 1;
		}
		window_copy_size_changed(wme);
		window_copy_redraw_screen(wme);
		return;
	}

	screen_resize(s, sx, sy, 0);
	cx = data->cx;
	if (data->oy > gd->hsize + data->cy)
		data->oy = gd->hsize + data->cy;
	cy = gd->hsize + data->cy - data->oy;
	reflow = (gd->sx != sx);
	if (reflow) {
		/* A refresh can shorten history. */
		if (data->my >= gd->hsize + gd->sy)
			data->my = gd->hsize + gd->sy - 1;
		grid_wrap_position(gd, cx, cy, &wx, &wy);
		grid_wrap_position(gd, data->mx, data->my, &mwx, &mwy);
	}
	screen_resize_cursor(data->backing, sx, sy, 1, 0, 0);
	if (reflow) {
		grid_unwrap_position(gd, &cx, &cy, wx, wy);
		grid_unwrap_position(gd, &data->mx, &data->my, mwx, mwy);
	}

	data->cx = cx;
	if (cy < gd->hsize) {
		data->cy = 0;
		data->oy = gd->hsize - cy;
	} else {
		data->cy = cy - gd->hsize;
		data->oy = 0;
	}

	window_copy_size_changed(wme);
	window_copy_redraw_screen(wme);
}

static const char *
window_copy_key_table(struct window_mode_entry *wme)
{
	struct window_pane	*wp = wme->wp;

	if (options_get_number(wp->window->options, "mode-keys") == MODEKEY_VI)
		return ("copy-mode-vi");
	return ("copy-mode");
}

static int
window_copy_expand_search_string(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	const char			*ss = args_string(cs->wargs, 0);
	char				*expanded;

	if (ss == NULL || *ss == '\0')
		return (0);

	if (args_has(cs->args, 'F')) {
		expanded = format_single(NULL, ss, NULL, NULL, NULL, wme->wp);
		if (*expanded == '\0') {
			free(expanded);
			return (0);
		}
		free(data->searchstr);
		data->searchstr = expanded;
	} else {
		free(data->searchstr);
		data->searchstr = xstrdup(ss);
	}
	return (1);
}

static enum window_copy_cmd_action
window_copy_cmd_append_selection(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct session			*s = cs->s;

	if (s != NULL)
		window_copy_append_selection(wme);
	window_copy_clear_selection(wme);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_append_selection_and_cancel(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct session			*s = cs->s;

	if (s != NULL)
		window_copy_append_selection(wme);
	window_copy_clear_selection(wme);
	return (WINDOW_COPY_CMD_CANCEL);
}

static enum window_copy_cmd_action
window_copy_cmd_back_to_indentation(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;

	window_copy_cursor_back_to_indentation(wme);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_begin_selection(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct client			*c = cs->c;
	struct mouse_event		*m = cs->m;
	struct window_copy_mode_data	*data = wme->data;

	if (m != NULL) {
		window_copy_start_drag(c, m);
		return (WINDOW_COPY_CMD_MOVE);
	}

	data->lineflag = LINE_SEL_NONE;
	data->selflag = SEL_CHAR;
	window_copy_start_selection(wme);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_stop_selection(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;

	data->cursordrag = CURSORDRAG_NONE;
	data->lineflag = LINE_SEL_NONE;
	data->selflag = SEL_CHAR;
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_bottom_line(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;

	data->cx = 0;
	data->cy = screen_size_y(&data->screen) - 1;

	window_copy_update_selection(wme, 1, 0);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_cancel(__unused struct window_copy_cmd_state *cs)
{
	return (WINDOW_COPY_CMD_CANCEL);
}

static enum window_copy_cmd_action
window_copy_cmd_clear_selection(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;

	window_copy_clear_selection(wme);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_do_copy_end_of_line(struct window_copy_cmd_state *cs, int pipe,
    int cancel)
{
	struct window_mode_entry	 *wme = cs->wme;
	struct client			 *c = cs->c;
	struct session			 *s = cs->s;
	struct winlink			 *wl = cs->wl;
	struct window_pane		 *wp = wme->wp;
	u_int				  count = args_count(cs->wargs);
	u_int				  np = wme->prefix, ocx, ocy, ooy;
	struct window_copy_mode_data	 *data = wme->data;
	char				 *prefix = NULL, *command = NULL;
	const char			 *arg0 = args_string(cs->wargs, 0);
	const char			 *arg1 = args_string(cs->wargs, 1);
	int				  set_paste = !args_has(cs->wargs, 'P');
	int				  set_clip = !args_has(cs->wargs, 'C');

	if (pipe) {
		if (count == 2)
			prefix = format_single(NULL, arg1, c, s, wl, wp);
		if (s != NULL && count > 0 && *arg0 != '\0')
			command = format_single(NULL, arg0, c, s, wl, wp);
	} else {
		if (count == 1)
			prefix = format_single(NULL, arg0, c, s, wl, wp);
	}

	ocx = data->cx;
	ocy = data->cy;
	ooy = data->oy;

	window_copy_start_selection(wme);
	for (; np > 1; np--)
		window_copy_cursor_down(wme, 0);
	window_copy_cursor_end_of_line(wme);

	if (s != NULL) {
		if (pipe)
			window_copy_copy_pipe(wme, s, prefix, command,
			    set_paste, set_clip);
		else
			window_copy_copy_selection(wme, prefix,
			    set_paste, set_clip);

		if (cancel) {
			free(prefix);
			free(command);
			return (WINDOW_COPY_CMD_CANCEL);
		}
	}
	window_copy_clear_selection(wme);

	data->cx = ocx;
	data->cy = ocy;
	data->oy = ooy;

	free(prefix);
	free(command);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_copy_end_of_line(struct window_copy_cmd_state *cs)
{
	return (window_copy_do_copy_end_of_line(cs, 0, 0));
}

static enum window_copy_cmd_action
window_copy_cmd_copy_end_of_line_and_cancel(struct window_copy_cmd_state *cs)
{
	return (window_copy_do_copy_end_of_line(cs, 0, 1));
}

static enum window_copy_cmd_action
window_copy_cmd_copy_pipe_end_of_line(struct window_copy_cmd_state *cs)
{
	return (window_copy_do_copy_end_of_line(cs, 1, 0));
}

static enum window_copy_cmd_action
window_copy_cmd_copy_pipe_end_of_line_and_cancel(
    struct window_copy_cmd_state *cs)
{
	return (window_copy_do_copy_end_of_line(cs, 1, 1));
}

static enum window_copy_cmd_action
window_copy_do_copy_line(struct window_copy_cmd_state *cs, int pipe, int cancel)
{
	struct window_mode_entry	 *wme = cs->wme;
	struct client			 *c = cs->c;
	struct session			 *s = cs->s;
	struct winlink			 *wl = cs->wl;
	struct window_pane		 *wp = wme->wp;
	struct window_copy_mode_data	 *data = wme->data;
	u_int				  count = args_count(cs->wargs);
	u_int				  np = wme->prefix, ocx, ocy, ooy;
	char				 *prefix = NULL, *command = NULL;
	const char			 *arg0 = args_string(cs->wargs, 0);
	const char			 *arg1 = args_string(cs->wargs, 1);
	int				  set_paste = !args_has(cs->wargs, 'P');
	int				  set_clip = !args_has(cs->wargs, 'C');

	if (pipe) {
		if (count == 2)
			prefix = format_single(NULL, arg1, c, s, wl, wp);
		if (s != NULL && count > 0 && *arg0 != '\0')
			command = format_single(NULL, arg0, c, s, wl, wp);
	} else {
		if (count == 1)
			prefix = format_single(NULL, arg0, c, s, wl, wp);
	}

	ocx = data->cx;
	ocy = data->cy;
	ooy = data->oy;

	data->selflag = SEL_CHAR;
	window_copy_cursor_start_of_line(wme);
	window_copy_start_selection(wme);
	for (; np > 1; np--)
		window_copy_cursor_down(wme, 0);
	window_copy_cursor_end_of_line(wme);

	if (s != NULL) {
		if (pipe)
			window_copy_copy_pipe(wme, s, prefix, command,
			    set_paste, set_clip);
		else
			window_copy_copy_selection(wme, prefix,
			    set_paste, set_clip);

		if (cancel) {
			free(prefix);
			free(command);
			return (WINDOW_COPY_CMD_CANCEL);
		}
	}
	window_copy_clear_selection(wme);

	data->cx = ocx;
	data->cy = ocy;
	data->oy = ooy;

	free(prefix);
	free(command);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_copy_line(struct window_copy_cmd_state *cs)
{
	return (window_copy_do_copy_line(cs, 0, 0));
}

static enum window_copy_cmd_action
window_copy_cmd_copy_line_and_cancel(struct window_copy_cmd_state *cs)
{
	return (window_copy_do_copy_line(cs, 0, 1));
}

static enum window_copy_cmd_action
window_copy_cmd_copy_pipe_line(struct window_copy_cmd_state *cs)
{
	return (window_copy_do_copy_line(cs, 1, 0));
}

static enum window_copy_cmd_action
window_copy_cmd_copy_pipe_line_and_cancel(struct window_copy_cmd_state *cs)
{
	return (window_copy_do_copy_line(cs, 1, 1));
}

static enum window_copy_cmd_action
window_copy_cmd_copy_selection_no_clear(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct client			*c = cs->c;
	struct session			*s = cs->s;
	struct winlink			*wl = cs->wl;
	struct window_pane		*wp = wme->wp;
	char				*prefix = NULL;
	const char			*arg0 = args_string(cs->wargs, 0);
	int				 set_paste = !args_has(cs->wargs, 'P');
	int				 set_clip = !args_has(cs->wargs, 'C');

	if (arg0 != NULL)
		prefix = format_single(NULL, arg0, c, s, wl, wp);

	if (s != NULL)
		window_copy_copy_selection(wme, prefix, set_paste, set_clip);

	free(prefix);
	return (WINDOW_COPY_CMD_NOTHING);
}

static enum window_copy_cmd_action
window_copy_cmd_copy_selection(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;

	window_copy_cmd_copy_selection_no_clear(cs);
	window_copy_clear_selection(wme);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_copy_selection_and_cancel(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;

	window_copy_cmd_copy_selection_no_clear(cs);
	window_copy_clear_selection(wme);
	return (WINDOW_COPY_CMD_CANCEL);
}

static enum window_copy_cmd_action
window_copy_cmd_select_output(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	struct grid_reader		 gr;
	struct grid			*gd;
	void				*buf;
	size_t				 len;
	u_int				 sx, sy, ex, ey, last;
	u_int				 bsx, bsy, bex, bey;
	int				 all = args_has(cs->wargs, 'a');
	int				 wrapped, changed;

	if (!window_copy_get_output_range(wme, all, &sx, &sy, &ex, &ey))
		return (WINDOW_COPY_CMD_NOTHING);

	/* An empty output selects nothing. */
	gd = window_copy_source_grid(data);
	buf = window_copy_get_grid_range(gd, sx, sy, ex, ey, &len);
	if (buf == NULL)
		return (WINDOW_COPY_CMD_NOTHING);
	free(buf);

	if (data->fold_view) {
		/* Expand at C, which may share a row with the next prompt. */
		if (all)
			changed = window_copy_set_all_folds_collapsed(data, 0);
		else if (window_copy_in_initial_output(gd, sx, sy)) {
			changed = window_copy_set_fold_collapsed(data, 0,
			    WINDOW_COPY_FOLD_INITIAL, 0);
		} else {
			changed = window_copy_set_fold_collapsed(data, sy,
			    WINDOW_COPY_FOLD_OUTPUT, 0);
		}
		if (changed) {
			window_copy_clear_selection(wme);
			window_copy_clear_marks(wme);
			window_copy_rebuild_backing(wme);
		}
	}
	if (!window_copy_find_backing_position(wme, sx, sy, &bsx, &bsy) ||
	    !window_copy_find_backing_position(wme, ex, ey, &bex, &bey))
		return (WINDOW_COPY_CMD_NOTHING);

	window_copy_clear_selection(wme);
	data->lineflag = LINE_SEL_NONE;
	data->rectflag = 0;
	data->selflag = SEL_CHAR;
	window_copy_scroll_to(wme, bsx, bsy, 1);
	window_copy_start_selection(wme);

	/* The end is inclusive in vi mode, so step back onto the last cell. */
	if (data->modekeys == MODEKEY_VI) {
		last = window_copy_copy_grid_line_length(data->backing->grid,
		    bey, NULL);
		if (bex > last)
			bex = last;
		if (bex == 0) {
			if (bey > 0) {
				bey--;
				bex = window_copy_copy_grid_line_length(
				    data->backing->grid, bey, &wrapped);
				if (wrapped && bex > 0)
					bex--;
			}
		} else {
			grid_reader_start(&gr, data->backing->grid, bex, bey);
			grid_reader_cursor_left(&gr, 1);
			grid_reader_get_cursor(&gr, &bex, &bey);
		}
	}
	window_copy_scroll_to(wme, bex, bey, 1);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_copy_output(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct client			*c = cs->c;
	struct session			*s = cs->s;
	struct winlink			*wl = cs->wl;
	struct window_pane		*wp = wme->wp;
	void				*buf;
	char				*prefix = NULL;
	const char			*arg0 = args_string(cs->wargs, 0);
	size_t				 len;
	int				 all = args_has(cs->wargs, 'a');
	int				 set_paste = !args_has(cs->wargs, 'P');
	int				 set_clip = !args_has(cs->wargs, 'C');

	if (arg0 != NULL)
		prefix = format_single(NULL, arg0, c, s, wl, wp);
	if (s != NULL) {
		buf = window_copy_get_output(wme, &len, all);
		if (buf != NULL) {
			window_copy_copy_buffer(wme, prefix, buf, len,
			    set_paste, set_clip);
		}
	}
	free(prefix);
	window_copy_clear_selection(wme);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_cursor_down(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--)
		window_copy_cursor_down(wme, 0);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_cursor_down_and_cancel(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix, cy;

	cy = data->cy;
	for (; np != 0; np--)
		window_copy_cursor_down(wme, 0);
	if (cy == data->cy && data->oy == 0)
		return (WINDOW_COPY_CMD_CANCEL);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_cursor_left(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--)
		window_copy_cursor_left(wme);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_cursor_right(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;

	for (; np != 0; np--) {
		window_copy_cursor_right(wme, data->screen.sel != NULL &&
		    data->rectflag);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

/* Scroll line containing the cursor to the given position. */
static enum window_copy_cmd_action
window_copy_cmd_scroll_to(struct window_copy_cmd_state *cs, u_int to)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 oy, delta;
	int				 scroll_up; /* >0 up, <0 down */

	scroll_up = data->cy - to;
	delta = abs(scroll_up);
	oy = screen_hsize(data->backing) - data->oy;

	/*
	 * oy is the maximum scroll down amount, while data->oy is the maximum
	 * scroll up amount.
	 */
	if (scroll_up > 0 && data->oy >= delta) {
		window_copy_scroll_up(wme, delta);
		data->cy -= delta;
	} else if (scroll_up < 0 && oy >= delta) {
		window_copy_scroll_down(wme, delta);
		data->cy += delta;
	}

	window_copy_update_selection_view(wme, 0, 0);
	return (WINDOW_COPY_CMD_REDRAW);
}

/* Scroll line containing the cursor to the bottom. */
static enum window_copy_cmd_action
window_copy_cmd_scroll_bottom(struct window_copy_cmd_state *cs)
{
	struct window_copy_mode_data	*data = cs->wme->data;
	u_int				 bottom;

	bottom = screen_size_y(&data->screen) - 1;
	return (window_copy_cmd_scroll_to(cs, bottom));
}

/* Scroll line containing the cursor to the middle. */
static enum window_copy_cmd_action
window_copy_cmd_scroll_middle(struct window_copy_cmd_state *cs)
{
	struct window_copy_mode_data	*data = cs->wme->data;
	u_int				 mid_value;

	mid_value = (screen_size_y(&data->screen) - 1) / 2;
	return (window_copy_cmd_scroll_to(cs, mid_value));
}

/* Scroll the pane to the mouse in the scrollbar. */
static enum window_copy_cmd_action
window_copy_cmd_scroll_to_mouse(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_pane		*wp = wme->wp;
	struct client			*c = cs->c;
	struct mouse_event		*m = cs->m;
	int				 scroll_exit = args_has(cs->wargs, 'e');
	u_int				 tty_ox, tty_oy, tty_sx, tty_sy;

	tty_window_offset(&c->tty, &tty_ox, &tty_oy, &tty_sx, &tty_sy);
	window_copy_scroll(wp, c->tty.mouse_slider_mpos, m->y, tty_oy,
	    scroll_exit);
	return (WINDOW_COPY_CMD_MOVE);
}

/* Scroll line containing the cursor to the top. */
static enum window_copy_cmd_action
window_copy_cmd_scroll_top(struct window_copy_cmd_state *cs)
{
	return (window_copy_cmd_scroll_to(cs, 0));
}

static enum window_copy_cmd_action
window_copy_cmd_cursor_up(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--)
		window_copy_cursor_up(wme, 0);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_centre_vertical(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;

	window_copy_update_cursor(wme, data->cx,  wme->wp->sy / 2, 0);
	window_copy_update_selection(wme, 1, 0);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_centre_horizontal(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;

	window_copy_update_cursor(wme, wme->wp->sx / 2, data->cy, 0);
	window_copy_update_selection(wme, 1, 0);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_end_of_line(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;

	window_copy_cursor_end_of_line(wme);

	/* Make the following vertical movement follow line ends. */
	if (data->screen.sel == NULL || !data->rectflag) {
		data->lastcx = data->cx;
		data->lastsx = data->cx;
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_halfpage_down(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;

	for (; np != 0; np--) {
		if (window_copy_pagedown1(wme, 1, data->scroll_exit))
			return (WINDOW_COPY_CMD_CANCEL);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_halfpage_down_and_cancel(struct window_copy_cmd_state *cs)
{

	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--) {
		if (window_copy_pagedown1(wme, 1, 1))
			return (WINDOW_COPY_CMD_CANCEL);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_halfpage_up(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--)
		window_copy_pageup1(wme, 1);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_toggle_position(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;

	data->hide_position = !data->hide_position;
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_history_bottom(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = data->backing;
	u_int				 oy, old_oy = data->oy;

	oy = screen_hsize(s) + data->cy - data->oy;
	if (data->lineflag == LINE_SEL_RIGHT_LEFT && oy == data->endsely)
		window_copy_other_end(wme);

	data->cy = screen_size_y(&data->screen) - 1;
	data->cx = window_copy_cursor_limit(wme, screen_hsize(s) + data->cy, 0);
	data->oy = 0;

	if (data->searchmark != NULL && !data->timeout)
		window_copy_search_marks(wme, NULL, data->searchregex, 1);
	window_copy_update_selection(wme, 1, 0);
	if (data->oy != old_oy)
		window_pane_scrollbar_show(wme->wp, 1);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_history_top(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 oy, old_oy = data->oy;

	oy = screen_hsize(data->backing) + data->cy - data->oy;
	if (data->lineflag == LINE_SEL_LEFT_RIGHT && oy == data->sely)
		window_copy_other_end(wme);

	data->cy = 0;
	data->cx = 0;
	data->oy = screen_hsize(data->backing);

	if (data->searchmark != NULL && !data->timeout)
		window_copy_search_marks(wme, NULL, data->searchregex, 1);
	window_copy_update_selection(wme, 1, 0);
	if (data->oy != old_oy)
		window_pane_scrollbar_show(wme->wp, 1);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_jump_again(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;

	switch (data->jumptype) {
	case WINDOW_COPY_JUMPFORWARD:
		for (; np != 0; np--)
			window_copy_cursor_jump(wme);
		break;
	case WINDOW_COPY_JUMPBACKWARD:
		for (; np != 0; np--)
			window_copy_cursor_jump_back(wme);
		break;
	case WINDOW_COPY_JUMPTOFORWARD:
		for (; np != 0; np--)
			window_copy_cursor_jump_to(wme);
		break;
	case WINDOW_COPY_JUMPTOBACKWARD:
		for (; np != 0; np--)
			window_copy_cursor_jump_to_back(wme);
		break;
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_jump_reverse(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;

	switch (data->jumptype) {
	case WINDOW_COPY_JUMPFORWARD:
		for (; np != 0; np--)
			window_copy_cursor_jump_back(wme);
		break;
	case WINDOW_COPY_JUMPBACKWARD:
		for (; np != 0; np--)
			window_copy_cursor_jump(wme);
		break;
	case WINDOW_COPY_JUMPTOFORWARD:
		for (; np != 0; np--)
			window_copy_cursor_jump_to_back(wme);
		break;
	case WINDOW_COPY_JUMPTOBACKWARD:
		for (; np != 0; np--)
			window_copy_cursor_jump_to(wme);
		break;
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_middle_line(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;

	data->cx = 0;
	data->cy = (screen_size_y(&data->screen) - 1) / 2;

	window_copy_update_selection(wme, 1, 0);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_previous_matching_bracket(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = data->backing;
	char				 open[] = "{[(", close[] = "}])";
	char				 tried, found, start, *cp;
	u_int				 px, py, xx, n;
	struct grid_cell		 gc;
	int				 failed;

	for (; np != 0; np--) {
		/* Get cursor position and line length. */
		px = data->cx;
		py = screen_hsize(s) + data->cy - data->oy;
		xx = window_copy_find_length(wme, py);
		if (xx == 0)
			break;

		/*
		 * Get the current character. If not on a bracket, try the
		 * previous. If still not, then behave like previous-word.
		 */
		tried = 0;
	retry:
		grid_get_cell(s->grid, px, py, &gc);
		if (gc.data.size != 1 || (gc.flags & GRID_FLAG_PADDING))
			cp = NULL;
		else {
			found = *gc.data.data;
			cp = strchr(close, found);
		}
		if (cp == NULL) {
			if (data->modekeys == MODEKEY_EMACS) {
				if (!tried && px > 0) {
					px--;
					tried = 1;
					goto retry;
				}
				window_copy_cursor_previous_word(wme, close, 1);
			}
			continue;
		}
		start = open[cp - close];

		/* Walk backward until the matching bracket is reached. */
		n = 1;
		failed = 0;
		do {
			if (px == 0) {
				if (py == 0) {
					failed = 1;
					break;
				}
				do {
					py--;
					xx = window_copy_find_length(wme, py);
				} while (xx == 0 && py > 0);
				if (xx == 0 && py == 0) {
					failed = 1;
					break;
				}
				px = xx - 1;
			} else
				px--;

			grid_get_cell(s->grid, px, py, &gc);
			if (gc.data.size == 1 &&
			    (~gc.flags & GRID_FLAG_PADDING)) {
				if (*gc.data.data == found)
					n++;
				else if (*gc.data.data == start)
					n--;
			}
		} while (n != 0);

		/* Move the cursor to the found location if any. */
		if (!failed)
			window_copy_scroll_to(wme, px, py, 0);
	}

	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_next_matching_bracket(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = data->backing;
	char				 open[] = "{[(", close[] = "}])";
	char				 tried, found, end, *cp;
	u_int				 px, py, xx, yy, sx, sy, n;
	struct grid_cell		 gc;
	int				 failed;
	struct grid_line		*gl;

	for (; np != 0; np--) {
		/* Get cursor position and line length. */
		px = data->cx;
		py = screen_hsize(s) + data->cy - data->oy;
		xx = window_copy_find_length(wme, py);
		yy = screen_hsize(s) + screen_size_y(s) - 1;
		if (xx == 0)
			break;

		/*
		 * Get the current character. If not on a bracket, try the
		 * next. If still not, then behave like next-word.
		 */
		tried = 0;
	retry:
		grid_get_cell(s->grid, px, py, &gc);
		if (gc.data.size != 1 || (gc.flags & GRID_FLAG_PADDING))
			cp = NULL;
		else {
			found = *gc.data.data;

			/*
			 * In vi mode, attempt to move to previous bracket if a
			 * closing bracket is found first. If this fails,
			 * return to the original cursor position.
			 */
			cp = strchr(close, found);
			if (cp != NULL && data->modekeys == MODEKEY_VI) {
				sx = data->cx;
				sy = screen_hsize(s) + data->cy - data->oy;

				window_copy_scroll_to(wme, px, py, 0);
				window_copy_cmd_previous_matching_bracket(cs);

				px = data->cx;
				py = screen_hsize(s) + data->cy - data->oy;
				grid_get_cell(s->grid, px, py, &gc);
				if (gc.data.size == 1 &&
				    (~gc.flags & GRID_FLAG_PADDING) &&
				    strchr(close, *gc.data.data) != NULL)
					window_copy_scroll_to(wme, sx, sy, 0);
				break;
			}

			cp = strchr(open, found);
		}
		if (cp == NULL) {
			if (data->modekeys == MODEKEY_EMACS) {
				if (!tried && px <= xx) {
					px++;
					tried = 1;
					goto retry;
				}
				window_copy_cursor_next_word_end(wme, open, 0);
				continue;
			}
			/* For vi, continue searching for bracket until EOL. */
			if (px > xx) {
				if (py == yy)
					continue;
				gl = grid_get_line(s->grid, py);
				if (~gl->flags & GRID_LINE_WRAPPED)
					continue;
				if (gl->cellsize > s->grid->sx)
					continue;
				px = 0;
				py++;
				xx = window_copy_find_length(wme, py);
			} else
				px++;
			goto retry;
		}
		end = close[cp - open];

		/* Walk forward until the matching bracket is reached. */
		n = 1;
		failed = 0;
		do {
			if (px > xx) {
				if (py == yy) {
					failed = 1;
					break;
				}
				px = 0;
				py++;
				xx = window_copy_find_length(wme, py);
			} else
				px++;

			grid_get_cell(s->grid, px, py, &gc);
			if (gc.data.size == 1 &&
			    (~gc.flags & GRID_FLAG_PADDING)) {
				if (*gc.data.data == found)
					n++;
				else if (*gc.data.data == end)
					n--;
			}
		} while (n != 0);

		/* Move the cursor to the found location if any. */
		if (!failed)
			window_copy_scroll_to(wme, px, py, 0);
	}

	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_next_paragraph(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--)
		window_copy_next_paragraph(wme);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_next_space(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--)
		window_copy_cursor_next_word(wme, "");
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_next_space_end(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--)
		window_copy_cursor_next_word_end(wme, "", 0);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_next_word(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;
	const char			*separators;

	separators = options_get_string(cs->s->options, "word-separators");

	for (; np != 0; np--)
		window_copy_cursor_next_word(wme, separators);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_next_word_end(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;
	const char			*separators;

	separators = options_get_string(cs->s->options, "word-separators");

	for (; np != 0; np--)
		window_copy_cursor_next_word_end(wme, separators, 0);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_other_end(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;
	struct window_copy_mode_data	*data = wme->data;

	data->selflag = SEL_CHAR;
	if ((np % 2) != 0)
		window_copy_other_end(wme);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_selection_mode(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct options			*so = cs->s->options;
	struct options			*oo = wme->wp->window->options;
	struct window_copy_mode_data	*data = wme->data;
	struct grid_reader		 gr;
	const char			*s = args_string(cs->wargs, 0);
	u_int				 sx, sy, ex, ey, fx, fy, x, y;

	if (s == NULL || strcasecmp(s, "char") == 0 || strcasecmp(s, "c") == 0)
		data->selflag = SEL_CHAR;
	else if (strcasecmp(s, "word") == 0 || strcasecmp(s, "w") == 0) {
		data->separators = options_get_string(so, "word-separators");
		data->selflag = SEL_WORD;
	} else if (strcasecmp(s, "line") == 0 || strcasecmp(s, "l") == 0)
		data->selflag = SEL_LINE;
	else
		return (WINDOW_COPY_CMD_MOVE);
	if (data->selflag == SEL_CHAR || data->screen.sel == NULL)
		return (WINDOW_COPY_CMD_MOVE);

	/*
	 * Set up the reset positions normally initialized by select-word or
	 * select-line, including when changing the mode of an existing
	 * selection.
	 */
	if (data->cursordrag == CURSORDRAG_SEL) {
		fx = data->endselx;
		fy = data->endsely;
	} else {
		fx = data->selx;
		fy = data->sely;
	}

	sx = data->selx;
	sy = data->sely;
	ex = data->endselx;
	ey = data->endsely;
	if (ey < sy || (ey == sy && ex < sx)) {
		x = sx; sx = ex; ex = x;
		y = sy; sy = ey; ey = y;
	}
	grid_reader_start(&gr, data->backing->grid, sx, sy);
	if (data->selflag == SEL_WORD)
		grid_reader_cursor_previous_word(&gr, data->separators, 0, 1);
	else
		grid_reader_cursor_start_of_line(&gr, 1);
	grid_reader_get_cursor(&gr, &sx, &sy);
	grid_reader_start(&gr, data->backing->grid, ex, ey);
	if (data->selflag == SEL_WORD) {
		grid_reader_cursor_next_word_end(&gr, data->separators);
		if (options_get_number(oo, "mode-keys") == MODEKEY_VI)
			grid_reader_cursor_left(&gr, 1);
	} else
		grid_reader_cursor_end_of_line(&gr, 1, 0);
	grid_reader_get_cursor(&gr, &ex, &ey);

	data->rectflag = 0;
	data->selrx = data->selx = sx;
	data->selry = data->sely = sy;
	data->endselrx = data->endselx = ex;
	data->endselry = data->endsely = ey;

	x = data->cx;
	y = screen_hsize(data->backing) + data->cy - data->oy;
	data->dx = fx;
	data->dy = fy;
	if (data->cursordrag != CURSORDRAG_NONE &&
	    (y < fy || (y == fy && x < fx))) {
		data->lineflag = LINE_SEL_RIGHT_LEFT;
		data->cursordrag = CURSORDRAG_SEL;
		window_copy_scroll_to(wme, sx, sy, 1);
	} else {
		data->lineflag = LINE_SEL_LEFT_RIGHT;
		if (data->cursordrag != CURSORDRAG_NONE) {
			data->cursordrag = CURSORDRAG_ENDSEL;
			if (data->selflag == SEL_LINE)
				x = window_copy_cursor_limit(wme, ey, 0);
			else
				x = ex;
			window_copy_scroll_to(wme, x, ey, 1);
		}
	}
	if (data->selflag == SEL_WORD)
		window_copy_set_selection(wme, 0, 1);
	else if (data->cursordrag == CURSORDRAG_NONE)
		window_copy_set_selection(wme, 0, 0);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_page_down(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;

	for (; np != 0; np--) {
		if (window_copy_pagedown1(wme, 0, data->scroll_exit))
			return (WINDOW_COPY_CMD_CANCEL);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_page_down_and_cancel(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--) {
		if (window_copy_pagedown1(wme, 0, 1))
			return (WINDOW_COPY_CMD_CANCEL);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_page_up(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--)
		window_copy_pageup1(wme, 0);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_previous_paragraph(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--)
		window_copy_previous_paragraph(wme);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_previous_space(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--)
		window_copy_cursor_previous_word(wme, "", 1);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_previous_word(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;
	const char			*separators;

	separators = options_get_string(cs->s->options, "word-separators");

	for (; np != 0; np--)
		window_copy_cursor_previous_word(wme, separators, 1);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_rectangle_on(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;

	data->lineflag = LINE_SEL_NONE;
	window_copy_rectangle_set(wme, 1);

	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_rectangle_off(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;

	data->lineflag = LINE_SEL_NONE;
	window_copy_rectangle_set(wme, 0);

	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_rectangle_toggle(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;

	data->lineflag = LINE_SEL_NONE;
	window_copy_rectangle_set(wme, !data->rectflag);

	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_scroll_exit_on(struct window_copy_cmd_state *cs)
{
	struct window_copy_mode_data	*data = cs->wme->data;

	data->scroll_exit = 1;

	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_scroll_exit_off(struct window_copy_cmd_state *cs)
{
	struct window_copy_mode_data	*data = cs->wme->data;

	data->scroll_exit = 0;

	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_scroll_exit_toggle(struct window_copy_cmd_state *cs)
{
	struct window_copy_mode_data	*data = cs->wme->data;

	data->scroll_exit = !data->scroll_exit;

	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_scroll_down(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;
	int				 dragging;

	/*
	 * If at the bottom and scroll_exit is active with no selection,
	 * cancel/exit copy-mode. Otherwise nothing can change, so return
	 * WINDOW_COPY_CMD_NOTHING.
	 */
	if (data->oy == 0) {
		if (data->scroll_exit && data->screen.sel == NULL)
			return (WINDOW_COPY_CMD_CANCEL);
		return (WINDOW_COPY_CMD_NOTHING);
	}

	/* With a selection but no active drag, only scroll the view. */
	dragging = (cs->c != NULL && cs->c->tty.mouse_drag_flag != 0);
	if (data->screen.sel != NULL && !dragging) {
		data->cursordrag = CURSORDRAG_NONE;
		data->lineflag = LINE_SEL_NONE;
		/* Move down in the history. */
		window_copy_scroll_up(wme, np);
		return (WINDOW_COPY_CMD_NOTHING);
	}

	for (; np != 0; np--)
		window_copy_cursor_down(wme, 1);
	if (data->scroll_exit && data->oy == 0 && data->screen.sel == NULL)
		return (WINDOW_COPY_CMD_CANCEL);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_scroll_down_and_cancel(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;
	int				 dragging;

	/* With a selection but no active drag, only scroll the view. */
	dragging = (cs->c != NULL && cs->c->tty.mouse_drag_flag != 0);
	if (data->screen.sel != NULL && !dragging) {
		data->cursordrag = CURSORDRAG_NONE;
		data->lineflag = LINE_SEL_NONE;
		/* Move down in the history. */
		window_copy_scroll_up(wme, np);
		return (WINDOW_COPY_CMD_NOTHING);
	}

	for (; np != 0; np--)
		window_copy_cursor_down(wme, 1);
	if (data->oy == 0)
		return (WINDOW_COPY_CMD_CANCEL);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_scroll_up(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;
	int				 dragging;

	/*
	 * If at the top, nothing can change, so return WINDOW_COPY_CMD_NOTHING
	 * and skip the redraw.
	 */
	if (data->oy == screen_hsize(data->backing))
		return (WINDOW_COPY_CMD_NOTHING);

	/* With a selection but no active drag, only scroll the view. */
	dragging = (cs->c != NULL && cs->c->tty.mouse_drag_flag != 0);
	if (data->screen.sel != NULL && !dragging) {
		data->cursordrag = CURSORDRAG_NONE;
		data->lineflag = LINE_SEL_NONE;
		/* Move up in the history. */
		window_copy_scroll_down(wme, np);
		return (WINDOW_COPY_CMD_NOTHING);
	}

	for (; np != 0; np--)
		window_copy_cursor_up(wme, 1);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_search_again(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;

	if (data->searchtype == WINDOW_COPY_SEARCHUP) {
		for (; np != 0; np--)
			window_copy_search_up(wme, data->searchregex);
	} else if (data->searchtype == WINDOW_COPY_SEARCHDOWN) {
		for (; np != 0; np--)
			window_copy_search_down(wme, data->searchregex);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_search_reverse(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;

	if (data->searchtype == WINDOW_COPY_SEARCHUP) {
		for (; np != 0; np--)
			window_copy_search_down(wme, data->searchregex);
	} else if (data->searchtype == WINDOW_COPY_SEARCHDOWN) {
		for (; np != 0; np--)
			window_copy_search_up(wme, data->searchregex);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_select_line(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;

	data->lineflag = LINE_SEL_LEFT_RIGHT;
	data->rectflag = 0;
	data->selflag = SEL_LINE;
	data->dx = data->cx;
	data->dy = screen_hsize(data->backing) + data->cy - data->oy;

	window_copy_cursor_start_of_line(wme);
	data->selrx = data->cx;
	data->selry = screen_hsize(data->backing) + data->cy - data->oy;
	data->endselry = data->selry;
	window_copy_start_selection(wme);
	window_copy_cursor_end_of_line(wme);
	data->endselry = screen_hsize(data->backing) + data->cy - data->oy;
	data->endselrx = window_copy_find_length(wme, data->endselry);
	for (; np > 1; np--) {
		window_copy_cursor_down(wme, 0);
		window_copy_cursor_end_of_line(wme);
	}

	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_select_word(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct options			*so = cs->s->options;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 px, py, nextx, nexty;

	data->lineflag = LINE_SEL_LEFT_RIGHT;
	data->rectflag = 0;
	data->selflag = SEL_WORD;
	data->dx = data->cx;
	data->dy = screen_hsize(data->backing) + data->cy - data->oy;

	data->separators = options_get_string(so, "word-separators");
	window_copy_cursor_previous_word(wme, data->separators, 0);
	px = data->cx;
	py = screen_hsize(data->backing) + data->cy - data->oy;
	data->selrx = px;
	data->selry = py;
	window_copy_start_selection(wme);

	/* Handle single character words. */
	nextx = px + 1;
	nexty = py;
	if (grid_get_line(data->backing->grid, nexty)->flags &
	    GRID_LINE_WRAPPED && nextx > screen_size_x(data->backing) - 1) {
		nextx = 0;
		nexty++;
	}
	if (px >= window_copy_find_length(wme, py) ||
	    !window_copy_in_set(wme, nextx, nexty, WHITESPACE))
		window_copy_cursor_next_word_end(wme, data->separators, 1);
	else {
		window_copy_update_cursor(wme, px, data->cy, 0);
		if (window_copy_update_selection(wme, 1, 1))
			window_copy_redraw_lines(wme, data->cy, 1);
	}
	data->endselrx = data->cx;
	data->endselry = screen_hsize(data->backing) + data->cy - data->oy;
	if (data->dy > data->endselry) {
		data->dy = data->endselry;
		data->dx = data->endselrx;
	} else if (data->dx > data->endselrx)
		data->dx = data->endselrx;

	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_set_mark(struct window_copy_cmd_state *cs)
{
	struct window_copy_mode_data	*data = cs->wme->data;

	data->mx = data->cx;
	data->my = screen_hsize(data->backing) + data->cy - data->oy;
	data->showmark = 1;
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_start_of_line(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;

	window_copy_cursor_start_of_line(wme);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_top_line(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;

	data->cx = 0;
	data->cy = 0;

	window_copy_update_selection(wme, 1, 0);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_copy_pipe_no_clear(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct client			*c = cs->c;
	struct session			*s = cs->s;
	struct winlink			*wl = cs->wl;
	struct window_pane		*wp = wme->wp;
	char				*command = NULL, *prefix = NULL;
	const char			*arg0 = args_string(cs->wargs, 0);
	const char			*arg1 = args_string(cs->wargs, 1);
	int				 set_paste = !args_has(cs->wargs, 'P');
	int				 set_clip = !args_has(cs->wargs, 'C');

	if (arg1 != NULL)
		prefix = format_single(NULL, arg1, c, s, wl, wp);

	if (s != NULL && arg0 != NULL && *arg0 != '\0')
		command = format_single(NULL, arg0, c, s, wl, wp);
	window_copy_copy_pipe(wme, s, prefix, command,
	    set_paste, set_clip);
	free(command);

	free(prefix);
	return (WINDOW_COPY_CMD_NOTHING);
}

static enum window_copy_cmd_action
window_copy_cmd_copy_pipe(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;

	window_copy_cmd_copy_pipe_no_clear(cs);
	window_copy_clear_selection(wme);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_copy_pipe_and_cancel(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;

	window_copy_cmd_copy_pipe_no_clear(cs);
	window_copy_clear_selection(wme);
	return (WINDOW_COPY_CMD_CANCEL);
}

static enum window_copy_cmd_action
window_copy_cmd_pipe_no_clear(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct client			*c = cs->c;
	struct session			*s = cs->s;
	struct winlink			*wl = cs->wl;
	struct window_pane		*wp = wme->wp;
	char				*command = NULL;
	const char			*arg0 = args_string(cs->wargs, 0);

	if (s != NULL && arg0 != NULL && *arg0 != '\0')
		command = format_single(NULL, arg0, c, s, wl, wp);
	window_copy_pipe(wme, s, command);
	free(command);

	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_pipe(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;

	window_copy_cmd_pipe_no_clear(cs);
	window_copy_clear_selection(wme);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_pipe_and_cancel(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;

	window_copy_cmd_pipe_no_clear(cs);
	window_copy_clear_selection(wme);
	return (WINDOW_COPY_CMD_CANCEL);
}

static enum window_copy_cmd_action
window_copy_cmd_copy_pipe_output(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct client			*c = cs->c;
	struct session			*s = cs->s;
	struct winlink			*wl = cs->wl;
	struct window_pane		*wp = wme->wp;
	void				*buf;
	char				*command = NULL, *prefix = NULL;
	const char			*arg0 = args_string(cs->wargs, 0);
	const char			*arg1 = args_string(cs->wargs, 1);
	size_t				 len;
	int				 all = args_has(cs->wargs, 'a');
	int				 set_paste = !args_has(cs->wargs, 'P');
	int				 set_clip = !args_has(cs->wargs, 'C');

	if (arg1 != NULL)
		prefix = format_single(NULL, arg1, c, s, wl, wp);
	if (s != NULL && arg0 != NULL && *arg0 != '\0')
		command = format_single(NULL, arg0, c, s, wl, wp);
	if (s != NULL) {
		buf = window_copy_get_output(wme, &len, all);
		if (buf != NULL) {
			window_copy_pipe_buffer(s, command, buf, len);
			window_copy_copy_buffer(wme, prefix, buf, len,
			    set_paste, set_clip);
		}
	}
	free(command);
	free(prefix);
	window_copy_clear_selection(wme);
	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_pipe_output(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct client			*c = cs->c;
	struct session			*s = cs->s;
	struct winlink			*wl = cs->wl;
	struct window_pane		*wp = wme->wp;
	void				*buf;
	char				*command = NULL;
	const char			*arg0 = args_string(cs->wargs, 0);
	size_t				 len;
	int				 all = args_has(cs->wargs, 'a');

	if (s != NULL && arg0 != NULL && *arg0 != '\0')
		command = format_single(NULL, arg0, c, s, wl, wp);
	if (s != NULL) {
		buf = window_copy_get_output(wme, &len, all);
		if (buf != NULL) {
			window_copy_pipe_buffer(s, command, buf, len);
			free(buf);
		}
	}
	free(command);
	window_copy_clear_selection(wme);
	return (WINDOW_COPY_CMD_REDRAW);
}

static void
window_copy_open_done(char *buf, __unused size_t len, __unused void *arg)
{
	free(buf);
}

static void
window_copy_open_buffer(struct window_copy_cmd_state *cs, void *buf,
    size_t len)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_pane		*wp = wme->wp;
	char				*editor = NULL;
	const char			*arg0 = args_string(cs->wargs, 0);

	if (arg0 != NULL && *arg0 != '\0')
		editor = format_single(NULL, arg0, cs->c, cs->s, cs->wl, wp);
	spawn_editor(cs->c, buf, len, editor, window_copy_open_done, NULL);
	free(editor);
}

static enum window_copy_cmd_action
window_copy_cmd_open_selection(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	void				*buf;
	size_t				 len;

	if (cs->c == NULL)
		return (WINDOW_COPY_CMD_NOTHING);
	if (data->screen.sel == NULL && data->lineflag == LINE_SEL_NONE)
		return (WINDOW_COPY_CMD_NOTHING);
	buf = window_copy_get_selection(wme, &len);
	if (buf != NULL) {
		window_copy_open_buffer(cs, buf, len);
		free(buf);
	}
	return (WINDOW_COPY_CMD_NOTHING);
}

static enum window_copy_cmd_action
window_copy_cmd_open_output(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	void				*buf;
	size_t				 len;

	if (cs->c == NULL)
		return (WINDOW_COPY_CMD_NOTHING);
	buf = window_copy_get_output(wme, &len, args_has(cs->wargs, 'a'));
	if (buf != NULL) {
		window_copy_open_buffer(cs, buf, len);
		free(buf);
	}
	return (WINDOW_COPY_CMD_NOTHING);
}

static enum window_copy_cmd_action
window_copy_cmd_goto_line(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	const char			*arg0 = args_string(cs->wargs, 0);

	if (*arg0 != '\0')
		window_copy_goto_line(wme, arg0);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_jump_backward(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;
	const char			*arg0 = args_string(cs->wargs, 0);

	if (*arg0 != '\0') {
		data->jumptype = WINDOW_COPY_JUMPBACKWARD;
		free(data->jumpchar);
		data->jumpchar = utf8_fromcstr(arg0);
		for (; np != 0; np--)
			window_copy_cursor_jump_back(wme);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_jump_forward(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;
	const char			*arg0 = args_string(cs->wargs, 0);

	if (*arg0 != '\0') {
		data->jumptype = WINDOW_COPY_JUMPFORWARD;
		free(data->jumpchar);
		data->jumpchar = utf8_fromcstr(arg0);
		for (; np != 0; np--)
			window_copy_cursor_jump(wme);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_jump_to_backward(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;
	const char			*arg0 = args_string(cs->wargs, 0);

	if (*arg0 != '\0') {
		data->jumptype = WINDOW_COPY_JUMPTOBACKWARD;
		free(data->jumpchar);
		data->jumpchar = utf8_fromcstr(arg0);
		for (; np != 0; np--)
			window_copy_cursor_jump_to_back(wme);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_jump_to_forward(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;
	const char			*arg0 = args_string(cs->wargs, 0);

	if (*arg0 != '\0') {
		data->jumptype = WINDOW_COPY_JUMPTOFORWARD;
		free(data->jumpchar);
		data->jumpchar = utf8_fromcstr(arg0);
		for (; np != 0; np--)
			window_copy_cursor_jump_to(wme);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_jump_to_mark(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;

	window_copy_jump_to_mark(wme);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_next_prompt(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--)
		window_copy_cursor_prompt(wme, 1, args_has(cs->wargs, 'o'));
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_previous_prompt(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	u_int				 np = wme->prefix;

	for (; np != 0; np--)
		window_copy_cursor_prompt(wme, 0, args_has(cs->wargs, 'o'));
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_search_backward(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;

	if (!window_copy_expand_search_string(cs))
		return (WINDOW_COPY_CMD_MOVE);

	if (data->searchstr != NULL) {
		data->searchtype = WINDOW_COPY_SEARCHUP;
		data->searchregex = 1;
		data->timeout = 0;
		for (; np != 0; np--)
			window_copy_search_up(wme, 1);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_search_backward_text(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;

	if (!window_copy_expand_search_string(cs))
		return (WINDOW_COPY_CMD_MOVE);

	if (data->searchstr != NULL) {
		data->searchtype = WINDOW_COPY_SEARCHUP;
		data->searchregex = 0;
		data->timeout = 0;
		for (; np != 0; np--)
			window_copy_search_up(wme, 0);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_search_forward(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;

	if (!window_copy_expand_search_string(cs))
		return (WINDOW_COPY_CMD_MOVE);

	if (data->searchstr != NULL) {
		data->searchtype = WINDOW_COPY_SEARCHDOWN;
		data->searchregex = 1;
		data->timeout = 0;
		for (; np != 0; np--)
			window_copy_search_down(wme, 1);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_search_forward_text(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 np = wme->prefix;

	if (!window_copy_expand_search_string(cs))
		return (WINDOW_COPY_CMD_MOVE);

	if (data->searchstr != NULL) {
		data->searchtype = WINDOW_COPY_SEARCHDOWN;
		data->searchregex = 0;
		data->timeout = 0;
		for (; np != 0; np--)
			window_copy_search_down(wme, 0);
	}
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_search_reset(struct window_copy_cmd_state *cs)
{
	struct window_copy_mode_data	*data = cs->wme->data;

	data->searchx = -1;
	data->searchy = -1;
	return (WINDOW_COPY_CMD_NOTHING);
}

static enum window_copy_cmd_action
window_copy_cmd_search_incremental(struct window_copy_cmd_state *cs,
    int direction, int regex)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	const char			*arg0 = args_string(cs->wargs, 0);
	const char			*ss = data->searchstr;
	u_int				 saved_cx, saved_cy, saved_oy, limit;
	int				 found, keys;
	char				 prefix;
	enum window_copy_cmd_action	 action = WINDOW_COPY_CMD_MOVE;

	data->timeout = 0;

	log_debug("%s: %s", __func__, arg0);

	keys = options_get_number(wme->wp->window->options, "mode-keys");
	if (keys == MODEKEY_EMACS) {
		saved_cx = data->cx;
		saved_cy = data->cy;
		saved_oy = data->oy;
	}

	prefix = *arg0++;
	if (data->searchx == -1 || data->searchy == -1) {
		data->searchx = data->cx;
		data->searchy = data->cy;
		data->searcho = data->oy;
	} else if (ss != NULL && strcmp(arg0, ss) != 0) {
		data->cx = data->searchx;
		data->cy = data->searchy;
		data->oy = data->searcho;
		limit = window_copy_cursor_limit(wme,
		    screen_hsize(data->backing) + data->cy - data->oy, 0);
		if (data->cx > limit)
			data->cx = limit;
		action = WINDOW_COPY_CMD_REDRAW;
	}
	if (*arg0 == '\0') {
		window_copy_clear_marks(wme);
		return (WINDOW_COPY_CMD_REDRAW);
	}
	switch (prefix) {
	case '=':
		data->searchtype = direction;
		break;
	case '+':
		data->searchtype = WINDOW_COPY_SEARCHDOWN;
		break;
	case '-':
		data->searchtype = WINDOW_COPY_SEARCHUP;
		break;
	default:
		return (action);
	}
	data->searchregex = regex;
	free(data->searchstr);
	data->searchstr = xstrdup(arg0);
	if (data->searchtype == WINDOW_COPY_SEARCHUP)
		found = window_copy_search_up(wme, regex);
	else
		found = window_copy_search_down(wme, regex);
	if (!found) {
		if (keys == MODEKEY_EMACS) {
			data->cx = saved_cx;
			data->cy = saved_cy;
			if (data->oy != saved_oy) {
				data->oy = saved_oy;
				window_copy_search_marks(wme, NULL, regex, 1);
			}
		}
		return (WINDOW_COPY_CMD_REDRAW);
	}
	return (action);
}

static enum window_copy_cmd_action
window_copy_cmd_search_backward_incremental(struct window_copy_cmd_state *cs)
{
	return (window_copy_cmd_search_incremental(cs,
	    WINDOW_COPY_SEARCHUP, 0));
}

static enum window_copy_cmd_action
window_copy_cmd_search_forward_incremental(struct window_copy_cmd_state *cs)
{
	return (window_copy_cmd_search_incremental(cs,
	    WINDOW_COPY_SEARCHDOWN, 0));
}

static enum window_copy_cmd_action
window_copy_cmd_search_backward_incremental_regex(
    struct window_copy_cmd_state *cs)
{
	return (window_copy_cmd_search_incremental(cs,
	    WINDOW_COPY_SEARCHUP, 1));
}

static enum window_copy_cmd_action
window_copy_cmd_search_forward_incremental_regex(
    struct window_copy_cmd_state *cs)
{
	return (window_copy_cmd_search_incremental(cs,
	    WINDOW_COPY_SEARCHDOWN, 1));
}

/* Preserve collapse flags on surviving source markers. */
static int *
window_copy_clone_fold_flags(struct window_mode_entry *wme,
    struct screen *new_source)
{
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*old = data->source->grid;
	struct grid			*gd = new_source->grid, *rgd;
	struct grid_line		*gl, *new_gl, *rgl;
	struct screen			*resized;
	const u_int			 markers[] = {
		GRID_LINE_START_OUTPUT, GRID_LINE_END_OUTPUT
	};
	const int			 fold_flags[] = {
		WINDOW_COPY_FOLD_OUTPUT, WINDOW_COPY_FOLD_SEPARATOR
	};
	int				*flags;
	u_int				 old_y, old_col, old_line = 0;
	u_int				 old_offset = 0, marker_offset, end;
	u_int				 reflow_y = 0, reflow_col = 0;
	u_int				 reflow_line = 0, reflow_offset = 0;
	u_int				 new_y, new_col, flag, collected;
	u_int				 first_prompt, i, index;
	u_int				 total = gd->hsize + gd->sy;

	flags = xcalloc(total, sizeof *flags);

	if (!window_copy_any_fold_collapsed(data))
		return (flags);
	collected = wme->swp->base.grid->scroll_collected -
	    data->sync_collected;

	/* Match logical line numbers and cell offsets across reflow. */
	resized = window_copy_clone_screen(data->source, new_source, NULL,
	    NULL, 0);
	rgd = resized->grid;
	for (old_y = 0; old_y < data->source_line_count; old_y++) {
		gl = grid_get_line(old, old_y);
		for (i = 0; i < nitems(markers); i++) {
			/* Visit C and D in column order. */
			index = i;
			if (gl->osc133_data.out_end_col <
			    gl->osc133_data.out_start_col)
				index = 1 - i;
			flag = markers[index];
			if ((~data->source_flags[old_y] & fold_flags[index]) ||
			    (~gl->flags & flag))
				continue;
			if (flag == GRID_LINE_START_OUTPUT)
				old_col = gl->osc133_data.out_start_col;
			else
				old_col = gl->osc133_data.out_end_col;
			marker_offset = old_offset + old_col;

			/* Find the marker in the reflowed copy. */
			while (reflow_y + 1 < rgd->hsize + rgd->sy) {
				rgl = grid_get_line(rgd, reflow_y);
				end = reflow_offset + rgl->cellused;
				if (reflow_line == old_line &&
				    ((~rgl->flags & GRID_LINE_WRAPPED) ||
				    marker_offset < end))
					break;
				if (rgl->flags & GRID_LINE_WRAPPED)
					reflow_offset += rgl->cellused;
				else {
					reflow_offset = 0;
					reflow_line++;
				}
				reflow_y++;
			}
			reflow_col = marker_offset - reflow_offset;

			if (reflow_y < collected ||
			    reflow_y - collected >= total)
				continue;
			new_y = reflow_y - collected;
			new_gl = grid_get_line(gd, new_y);
			if (flag == GRID_LINE_START_OUTPUT)
				new_col = new_gl->osc133_data.out_start_col;
			else
				new_col = new_gl->osc133_data.out_end_col;
			if ((new_gl->flags & flag) && new_col == reflow_col)
				flags[new_y] |= fold_flags[index];
		}

		if (gl->flags & GRID_LINE_WRAPPED)
			old_offset += gl->cellused;
		else {
			old_offset = 0;
			old_line++;
		}
	}
	screen_free(resized);
	free(resized);

	/* Keep initial folding if both snapshots retain leading output. */
	first_prompt = window_copy_first_prompt(old);
	if (collected == 0 && first_prompt != 0 && first_prompt != UINT_MAX) {
		first_prompt = window_copy_first_prompt(gd);
		if (first_prompt != 0 && first_prompt != UINT_MAX) {
			flags[0] |= data->source_flags[0] &
			    WINDOW_COPY_FOLD_INITIAL;
		}
	}
	return (flags);
}

/*
 * Reconcile the backing screen with the live pane, incrementally if possible
 * and otherwise by recloning, then reposition the view. When following, jump
 * to the bottom so new output stays visible; otherwise keep the same lines on
 * screen. Driven by the automatic refresh timer.
 */
static void
window_copy_do_refresh(struct window_mode_entry *wme, int follow)
{
	struct window_pane		*wp = wme->swp;
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*source;
	int				*flags;
	u_int				 oy_from_top;

	if (data->oy > screen_hsize(data->backing))
		data->oy = screen_hsize(data->backing);
	oy_from_top = screen_hsize(data->backing) - data->oy;

	if (!window_copy_sync_backing(wme)) {
		if (data->fold_view) {
			source = window_copy_clone_screen(&wp->base,
			    &data->screen, NULL, NULL, wme->swp != wme->wp);
			flags = window_copy_clone_fold_flags(wme, source);
			screen_free(data->source);
			free(data->source);
			free(data->source_flags);
			data->source = source;
			data->source_flags = flags;
			data->source_line_count = screen_hsize(source) +
			    screen_size_y(source);
			window_copy_rebuild_backing(wme);
		} else {
			screen_free(data->backing);
			free(data->backing);
			data->backing = window_copy_clone_screen(&wp->base,
			    &data->screen, NULL, NULL, wme->swp != wme->wp);
		}
	}

	if (follow) {
		data->cy = screen_size_y(&data->screen) - 1;
		data->cx = window_copy_cursor_limit(wme,
		    screen_hsize(data->backing) + data->cy, 0);
		data->oy = 0;
	} else if (oy_from_top <= screen_hsize(data->backing))
		data->oy = screen_hsize(data->backing) - oy_from_top;
	else {
		data->cy = 0;
		data->oy = screen_hsize(data->backing);
	}

	window_copy_sync_snapshot(data, wp->base.grid);
	window_copy_size_changed(wme);
}

static void
window_copy_refresh_arm(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct timeval			 tv = {
		.tv_sec = WINDOW_COPY_REFRESH_INTERVAL / 1000000,
		.tv_usec = WINDOW_COPY_REFRESH_INTERVAL % 1000000
	};

	if (data->refresh_active)
		evtimer_add(&data->refresh_timer, &tv);
}

static int
window_copy_refresh_allowed(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;

	/*
	 * Do not refresh a view of another pane (copy-mode -s): the source may
	 * disappear and changes are not tracked on this pane.
	 */
	if (data->viewmode || wme->swp != wme->wp)
		return (0);
	return (1);
}

static void
window_copy_refresh_timer(__unused int fd, __unused short events, void *arg)
{
	struct window_mode_entry	*wme = arg;
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	int				 follow;

	if (TAILQ_FIRST(&wp->modes) != wme || !data->refresh_active)
		return;

	/*
	 * Skip the refresh while a selection is being made, otherwise it would
	 * move; only follow new output if the cursor is still at the bottom.
	 */
	if ((wp->flags & PANE_UNSEENCHANGES) && data->screen.sel == NULL &&
	    data->cursordrag == CURSORDRAG_NONE) {
		follow = (data->oy == 0 &&
		    data->cy == screen_size_y(&data->screen) - 1);

		/* Defer terminal output to the scheduled pane redraw. */
		wp->flags |= PANE_REDRAW;
		window_copy_do_refresh(wme, follow);
		window_copy_redraw_screen(wme);
		wp->flags &= ~PANE_UNSEENCHANGES;
	}

	window_copy_refresh_arm(wme);
}

static void
window_copy_refresh_start(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;

	if (!window_copy_refresh_allowed(wme) || data->refresh_active)
		return;
	data->refresh_active = 1;
	window_copy_refresh_arm(wme);
}

static void
window_copy_refresh_stop(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;

	data->refresh_active = 0;
	evtimer_del(&data->refresh_timer);
}

static enum window_copy_cmd_action
window_copy_cmd_refresh_now(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry		*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	struct window_pane		*wp = wme->wp;
	int				 follow;

	if (!window_copy_refresh_allowed(wme))
		return (WINDOW_COPY_CMD_NOTHING);

	follow = (data->oy == 0 &&
	    data->cy == screen_size_y(&data->screen) - 1);
	window_copy_do_refresh(wme, follow);
	wp->flags &= ~PANE_UNSEENCHANGES;

	return (WINDOW_COPY_CMD_REDRAW);
}

static enum window_copy_cmd_action
window_copy_cmd_refresh_on(struct window_copy_cmd_state *cs)
{
	window_copy_refresh_start(cs->wme);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_refresh_off(struct window_copy_cmd_state *cs)
{
	window_copy_refresh_stop(cs->wme);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_refresh_toggle(struct window_copy_cmd_state *cs)
{
	struct window_copy_mode_data	*data = cs->wme->data;

	if (data->refresh_active)
		window_copy_refresh_stop(cs->wme);
	else
		window_copy_refresh_start(cs->wme);
	return (WINDOW_COPY_CMD_MOVE);
}

static enum window_copy_cmd_action
window_copy_cmd_recentre_top_bottom(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int 				 cy = data->cy, oy = data->oy;
	u_int				 sy = screen_size_y(&data->screen) - 1;
	u_int				 sm = sy / 2, backing_row;
	enum { MIDDLE, TOP, BOTTOM }	 target;

	backing_row = screen_hsize(data->backing) + cy - data->oy;
	if (data->recentre_line != backing_row) {
		data->recentre_state = RECENTRE_MIDDLE;
		data->recentre_line = backing_row;
	}

	switch (data->recentre_state) {
	case RECENTRE_MIDDLE:
		data->recentre_state = RECENTRE_TOP;
		target = MIDDLE;
		break;
	case RECENTRE_TOP:
		data->recentre_state = RECENTRE_BOTTOM;
		target = TOP;
		break;
	case RECENTRE_BOTTOM:
	default:
		data->recentre_state = RECENTRE_MIDDLE;
		target = BOTTOM;
		break;
	}

	oy = data->oy;
	switch (target) {
	case MIDDLE:
		if (cy < sm)
			window_copy_scroll_down(wme, sm - cy);
		else if (cy > sm)
			window_copy_scroll_up(wme, cy - sm);
		if (data->oy != oy)
			data->cy = cy + (data->oy - oy);
		break;
	case TOP:
		window_copy_scroll_up(wme, cy);
		data->cy = cy - (oy - data->oy);
		break;
	case BOTTOM:
		window_copy_scroll_down(wme, sy - cy);
		data->cy = cy + (data->oy - oy);
		break;
	}
	window_copy_update_selection_view(wme, 0, 0);

	return (WINDOW_COPY_CMD_REDRAW);
}

/* Enable keep column. */
static enum window_copy_cmd_action
window_copy_cmd_keep_column_on(struct window_copy_cmd_state *cs)
{
	window_copy_keep_column_set(cs->wme, 1);
	return (WINDOW_COPY_CMD_NOTHING);
}

/* Disable keep column. */
static enum window_copy_cmd_action
window_copy_cmd_keep_column_off(struct window_copy_cmd_state *cs)
{
	window_copy_keep_column_set(cs->wme, 0);
	return (WINDOW_COPY_CMD_NOTHING);
}

/* Toggle keep column. */
static enum window_copy_cmd_action
window_copy_cmd_keep_column_toggle(struct window_copy_cmd_state *cs)
{
	struct window_copy_mode_data	*data = cs->wme->data;

	window_copy_keep_column_set(cs->wme, !data->keepflag);
	return (WINDOW_COPY_CMD_NOTHING);
}

static enum window_copy_cmd_action
window_copy_cmd_line_numbers_on(struct window_copy_cmd_state *cs)
{
	window_copy_set_line_numbers1(cs->wme, 1, 1);
	return (WINDOW_COPY_CMD_NOTHING);
}

static enum window_copy_cmd_action
window_copy_cmd_line_numbers_off(struct window_copy_cmd_state *cs)
{
	window_copy_set_line_numbers1(cs->wme, 0, 0);
	return (WINDOW_COPY_CMD_NOTHING);
}

static enum window_copy_cmd_action
window_copy_cmd_line_numbers_toggle(struct window_copy_cmd_state *cs)
{
	window_copy_set_line_numbers1(cs->wme,
	    !window_copy_line_numbers_active(cs->wme), 1);
	return (WINDOW_COPY_CMD_NOTHING);
}

/* Toggle the fold view, preserving the source cursor. */
static enum window_copy_cmd_action
window_copy_cmd_fold_view_toggle(struct window_copy_cmd_state *cs)
{
	struct window_mode_entry	*wme = cs->wme;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 source_x, source_y, wx, wy;

	if (data->viewmode)
		return (WINDOW_COPY_CMD_NOTHING);
	window_copy_get_cursor_source(wme, &source_x, &source_y);
	window_copy_clear_selection(wme);
	window_copy_clear_marks(wme);
	if (data->fold_view) {
		/* Reflow changes source coordinates. */
		grid_wrap_position(data->source->grid, source_x, source_y,
		    &wx, &wy);
		window_copy_destroy_fold_view(wme);
		grid_unwrap_position(data->backing->grid, &source_x, &source_y,
		    wx, wy);
	} else
		window_copy_create_fold_view(wme);
	if (window_copy_restore_cursor(wme, source_x, source_y))
		return (WINDOW_COPY_CMD_REDRAW);
	if (window_copy_restore_before(wme, source_y))
		return (WINDOW_COPY_CMD_REDRAW);
	window_copy_show_line(data, source_y);
	return (WINDOW_COPY_CMD_REDRAW);
}

/* Find the command fold containing a source position. */
static int
window_copy_find_fold(struct window_mode_entry *wme, u_int target_x,
    u_int target_y, struct window_copy_fold *fold)
{
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*gd = window_copy_source_grid(data);
	struct grid_line		*gl;
	struct window_copy_fold_scan	 scan = {
		.fold = {
			.prompt = UINT_MAX,
			.line = UINT_MAX
		}
	};
	u_int				 y;
	enum window_copy_fold_scan_mode	 mode;

	for (y = 0; y < gd->hsize + gd->sy; y++) {
		gl = grid_get_line(gd, y);
		mode = WINDOW_COPY_FOLD_SCAN_LINE;

		/* Stop before the next prompt. */
		if ((gl->flags & GRID_LINE_START_PROMPT) &&
		    (y > target_y ||
		    (y == target_y && gl->osc133_data.prompt_col > target_x)))
			mode = WINDOW_COPY_FOLD_SCAN_TO_PROMPT;
		window_copy_scan_fold_line(&scan, gl, y, mode);
		if (mode == WINDOW_COPY_FOLD_SCAN_TO_PROMPT)
			break;
	}
	if (scan.fold.prompt == UINT_MAX || scan.fold.line == UINT_MAX)
		return (0);
	*fold = scan.fold;
	return (1);
}

/* Count source columns from the first wrapped row. */
static void
window_copy_wrap_source_position(struct window_copy_mode_data *data,
    u_int *x, u_int *y)
{
	struct grid		*gd = data->source->grid;
	struct grid_line	*gl;

	while (*y > 0) {
		gl = grid_get_line(gd, *y - 1);
		if (~gl->flags & GRID_LINE_WRAPPED)
			break;
		*x += gl->cellused;
		(*y)--;
	}
}

/* Convert wrapped source columns to a row and column. */
static void
window_copy_unwrap_source_position(struct window_copy_mode_data *data,
    u_int *x, u_int *y)
{
	struct grid		*gd = data->source->grid;
	struct grid_line	*gl;

	while (*y + 1 < gd->hsize + gd->sy) {
		gl = grid_get_line(gd, *y);
		if (~gl->flags & GRID_LINE_WRAPPED || *x < gl->cellused)
			break;
		*x -= gl->cellused;
		(*y)++;
	}
}

/* Get the source row at the left edge of a backing row. */
static u_int
window_copy_source_line(struct window_copy_mode_data *data, u_int y)
{
	struct window_copy_line	*line;
	u_int			 source_x = 0, source_y;

	line = window_copy_get_line_info(data, y);
	if (line == NULL)
		return (y);
	if (line->wrapped_line == UINT_MAX)
		return (data->source_line_count - 1);

	source_y = line->wrapped_line;
	if (line->source_col > line->backing_col)
		source_x = line->source_col - line->backing_col;
	window_copy_unwrap_source_position(data, &source_x, &source_y);
	return (source_y);
}

/* Map the cursor to the unfolded source. */
static void
window_copy_get_cursor_source(struct window_mode_entry *wme, u_int *source_x,
    u_int *source_y)
{
	struct window_copy_mode_data	*data = wme->data;
	struct window_copy_line		*line;
	u_int				 y;

	*source_x = data->cx;
	y = screen_hsize(data->backing) + data->cy - data->oy;
	line = window_copy_get_line_info(data, y);
	if (line == NULL) {
		*source_y = y;
		return;
	}

	/* Unmapped padding refers to the last source row. */
	if (line->source_line == UINT_MAX) {
		*source_x = 0;
		*source_y = data->source_line_count - 1;
		return;
	}
	*source_y = line->wrapped_line;
	if (data->cx >= line->backing_col) {
		*source_x = line->source_col + data->cx - line->backing_col;
	} else if (line->backing_col - data->cx <= line->source_col) {
		*source_x = line->source_col - (line->backing_col - data->cx);
	} else
		*source_x = 0;
	window_copy_unwrap_source_position(data, source_x, source_y);
}

/* Map a source position to the backing. */
static int
window_copy_find_backing_position(struct window_mode_entry *wme, u_int source_x,
    u_int source_y, u_int *backing_x, u_int *backing_y)
{
	struct window_copy_mode_data	*data = wme->data;
	struct window_copy_line		*line;
	struct grid_line		*gl;
	u_int				 x, y, total;

	if (!data->fold_view) {
		*backing_x = source_x;
		*backing_y = source_y;
		return (1);
	}

	window_copy_wrap_source_position(data, &source_x, &source_y);
	total = screen_hsize(data->backing) + screen_size_y(data->backing);
	for (y = 0; y < total; y++) {
		line = window_copy_get_line_info(data, y);
		if (line == NULL || line->wrapped_line != source_y)
			continue;
		if (source_x >= line->source_col) {
			x = line->backing_col + source_x - line->source_col;
		} else {
			if (line->source_col - source_x > line->backing_col)
				continue;
			x = line->backing_col - (line->source_col - source_x);
		}

		gl = grid_get_line(data->backing->grid, y);
		if (x > gl->cellused ||
		    (x == gl->cellused && (gl->flags & GRID_LINE_WRAPPED)))
			continue;
		*backing_x = x;
		*backing_y = y;
		return (1);
	}
	return (0);
}

/* Show a backing row, scrolling if necessary. */
static void
window_copy_show_line(struct window_copy_mode_data *data, u_int y)
{
	u_int	 hsize = screen_hsize(data->backing), sy;

	if (y < hsize) {
		data->cy = 0;
		data->oy = hsize - y;
		return;
	}
	sy = screen_size_y(&data->screen);
	data->cy = y - hsize;
	if (data->cy >= sy)
		data->cy = sy - 1;
	data->oy = 0;
}

/* Restore the cursor to visible source text. */
static int
window_copy_restore_cursor(struct window_mode_entry *wme, u_int source_x,
    u_int source_y)
{
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*gd = data->backing->grid;
	struct grid_line		*gl;
	u_int				 x, y;

	if (!window_copy_find_backing_position(wme, source_x, source_y, &x, &y))
		return (0);
	gl = grid_get_line(gd, y);
	if (gl->cellused == 0)
		return (0);
	data->cx = x;
	if (data->cx >= gl->cellused)
		data->cx = gl->cellused;
	window_copy_show_line(data, y);
	return (1);
}

/* Restore the command end before its C or D marker. */
static int
window_copy_restore_command_end(struct window_mode_entry *wme,
    struct window_copy_fold *fold)
{
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*gd = window_copy_source_grid(data);
	struct grid_line		*gl;
	u_int				 x, y = fold->line;
	int				 restored;

	gl = grid_get_line(gd, y);
	if (fold->flag == WINDOW_COPY_FOLD_OUTPUT)
		x = gl->osc133_data.out_start_col;
	else
		x = gl->osc133_data.out_end_col;

	/* At column zero, find the preceding command text. */
	while (x == 0 && y > fold->prompt) {
		y--;
		x = window_copy_copy_grid_line_length(gd, y, NULL);
	}
	if (x == 0)
		return (0);

	/* Map the last command cell, then advance to its boundary. */
	restored = window_copy_restore_cursor(wme, x - 1, y);
	if (restored)
		data->cx++;
	return (restored);
}

/* Use the last nonempty row at or before source_y. */
static int
window_copy_restore_before(struct window_mode_entry *wme, u_int source_y)
{
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*gd = data->backing->grid;
	struct grid_line		*gl;
	struct window_copy_line		*line;
	u_int				 length, y, last = UINT_MAX;

	for (y = 0; y < gd->hsize + gd->sy; y++) {
		line = window_copy_get_line_info(data, y);
		gl = grid_get_line(gd, y);

		if (line == NULL ||
		    line->source_line > source_y ||
		    gl->cellused == 0)
			continue;
		last = y;
	}
	if (last == UINT_MAX)
		return (0);
	length = window_copy_find_length(wme, last);
	data->cx = length;
	window_copy_show_line(data, last);
	return (1);
}

/* Change fold flags, rebuild and restore the cursor. */
static int
window_copy_apply_fold_request(struct window_mode_entry *wme,
    struct window_copy_fold_request *request)
{
	struct window_copy_mode_data	*data = wme->data;
	struct window_copy_fold		 fold;
	struct grid			*gd;
	u_int				 source_x, source_y;
	u_int				 target = request->target;
	u_int				 column = request->column;
	int				 changed = 0, enabled = 0;
	int				 found, initial;
	int				 wanted;

	if (data->viewmode)
		return (0);

	window_copy_get_cursor_source(wme, &source_x, &source_y);

	if (target == UINT_MAX) {
		target = source_y;
		column = source_x;
	}
	gd = window_copy_source_grid(data);
	initial = window_copy_in_initial_output(gd, column, target);
	if (!data->fold_view) {
		window_copy_create_fold_view(wme);
		enabled = 1;
	}
	found = window_copy_find_fold(wme, column, target, &fold);
	wanted = 0;
	if (request->action == WINDOW_COPY_FOLD_COLLAPSE)
		wanted = 1;

	if (request->all) {
		/* Expand all if any fold is collapsed. */
		if (request->action == WINDOW_COPY_FOLD_TOGGLE)
			wanted = !window_copy_any_fold_collapsed(data);
		changed = window_copy_set_all_folds_collapsed(data, wanted);
	} else if (initial) {
		if (request->action == WINDOW_COPY_FOLD_TOGGLE) {
			wanted = !(data->source_flags[0] &
			    WINDOW_COPY_FOLD_INITIAL);
		}
		changed = window_copy_set_fold_collapsed(data, 0,
		    WINDOW_COPY_FOLD_INITIAL, wanted);
	} else if (found) {
		if (request->action == WINDOW_COPY_FOLD_TOGGLE)
			wanted = !(data->source_flags[fold.line] & fold.flag);
		changed = window_copy_set_fold_collapsed(data, fold.line,
		    fold.flag, wanted);
	}

	/* Discard a new view if no fold changed. */
	if (!changed) {
		if (enabled)
			window_copy_destroy_fold_view(wme);
		return (0);
	}

	/* Rebuilding invalidates selection and search positions. */
	window_copy_clear_selection(wme);
	window_copy_clear_marks(wme);
	window_copy_rebuild_backing(wme);

	if (!request->command_end &&
	    window_copy_restore_cursor(wme, source_x, source_y))
		return (1);
	if (initial && window_copy_restore_before(wme, 0))
		return (1);
	if (found && window_copy_restore_command_end(wme, &fold))
		return (1);

	if (window_copy_restore_before(wme, source_y))
		return (1);
	data->cy = screen_size_y(&data->screen) - 1;
	data->cx = 0;
	data->oy = 0;
	return (1);
}

/* Collapse one or all output folds. */
static enum window_copy_cmd_action
window_copy_cmd_collapse_output(struct window_copy_cmd_state *cs)
{
	struct window_copy_fold_request	 request = {
		.action = WINDOW_COPY_FOLD_COLLAPSE,
		.all = args_has(cs->wargs, 'a'),
		.target = UINT_MAX
	};

	if (window_copy_apply_fold_request(cs->wme, &request))
		return (WINDOW_COPY_CMD_REDRAW);
	return (WINDOW_COPY_CMD_NOTHING);
}

/* Expand one or all output folds. */
static enum window_copy_cmd_action
window_copy_cmd_expand_output(struct window_copy_cmd_state *cs)
{
	struct window_copy_fold_request	 request = {
		.action = WINDOW_COPY_FOLD_EXPAND,
		.all = args_has(cs->wargs, 'a'),
		.target = UINT_MAX
	};

	if (window_copy_apply_fold_request(cs->wme, &request))
		return (WINDOW_COPY_CMD_REDRAW);
	return (WINDOW_COPY_CMD_NOTHING);
}

/* Toggle output at the cursor, in the gutter (-m), or everywhere (-a). */
static enum window_copy_cmd_action
window_copy_cmd_toggle_output(struct window_copy_cmd_state *cs)
{
	struct window_copy_mode_data	*data = cs->wme->data;
	struct window_copy_line		*line;
	struct grid_line		*gl;
	struct window_copy_fold		 current_fold, target_fold;
	struct window_copy_fold_request	 request = {
		.action = WINDOW_COPY_FOLD_TOGGLE,
		.all = args_has(cs->wargs, 'a'),
		.target = UINT_MAX
	};
	u_int				 current, target, first_prompt;
	u_int				 x, y;
	int				 current_found;
	int				 initial;

	if (args_has(cs->wargs, 'm')) {
		if (cs->m == NULL ||
		    cmd_mouse_at(cs->wme->wp, cs->m, &x, &y, 0) != 0 ||
		    x >= window_copy_left_margin(cs->wme))
			return (WINDOW_COPY_CMD_NOTHING);
		target = screen_hsize(data->backing) + y - data->oy;
		line = window_copy_get_line_info(data, target);

		if (line == NULL || line->source_line == UINT_MAX)
			return (WINDOW_COPY_CMD_NOTHING);
		first_prompt = window_copy_first_prompt(data->source->grid);
		initial = (first_prompt != UINT_MAX &&
		    line->source_line < first_prompt);
		request.target = line->source_line;

		request.command_end = 1;

		if (!initial) {
			if (line->output_line >= data->source_line_count ||
			    ((line->flags & WINDOW_COPY_LINE_CONTROL) &&
			    (~line->flags & WINDOW_COPY_LINE_EXPANDABLE)))
				return (WINDOW_COPY_CMD_NOTHING);

			/* Use the recorded anchor when commands share a row. */
			request.target = line->output_line;
			gl = grid_get_line(data->source->grid, request.target);
			if (line->output_flag == WINDOW_COPY_FOLD_OUTPUT)
				request.column = gl->osc133_data.out_start_col;
			else
				request.column = gl->osc133_data.out_end_col;
			if (!window_copy_find_fold(cs->wme, request.column,
			    request.target, &target_fold))
				return (WINDOW_COPY_CMD_NOTHING);
			window_copy_get_cursor_source(cs->wme, &x, &current);
			current_found = window_copy_find_fold(cs->wme,
			    x, current, &current_fold);

			/* Keep the cursor when clicking its current command. */
			if (current_found &&
			    current_fold.prompt == target_fold.prompt)
				request.command_end = 0;
		}
	}
	if (window_copy_apply_fold_request(cs->wme, &request))
		return (WINDOW_COPY_CMD_REDRAW);
	return (WINDOW_COPY_CMD_NOTHING);
}

static const struct {
	const char			 *command;
	u_int				  minargs;
	u_int				  maxargs;
	struct args_parse		  args;

#define WINDOW_COPY_CMD_FLAG_READONLY 0x1
	int				  flags;

	enum window_copy_cmd_clear	  clear;
	enum window_copy_cmd_action	(*f)(struct window_copy_cmd_state *);
} window_copy_cmd_table[] = {
	{ .command = "append-selection",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_append_selection
	},
	{ .command = "append-selection-and-cancel",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_append_selection_and_cancel
	},
	{ .command = "back-to-indentation",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_back_to_indentation
	},
	{ .command = "begin-selection",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_begin_selection
	},
	{ .command = "bottom-line",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_bottom_line
	},
	{ .command = "cancel",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_cancel
	},
	{ .command = "clear-selection",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_clear_selection
	},
	{ .command = "copy-end-of-line",
	  .args = { "CP", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_end_of_line
	},
	{ .command = "copy-end-of-line-and-cancel",
	  .args = { "CP", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_end_of_line_and_cancel
	},
	{ .command = "copy-pipe-end-of-line",
	  .args = { "CP", 0, 2, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_pipe_end_of_line
	},
	{ .command = "copy-pipe-end-of-line-and-cancel",
	  .args = { "CP", 0, 2, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_pipe_end_of_line_and_cancel
	},
	{ .command = "copy-line",
	  .args = { "CP", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_line
	},
	{ .command = "copy-line-and-cancel",
	  .args = { "CP", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_line_and_cancel
	},
	{ .command = "copy-pipe-line",
	  .args = { "CP", 0, 2, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_pipe_line
	},
	{ .command = "copy-pipe-line-and-cancel",
	  .args = { "CP", 0, 2, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_pipe_line_and_cancel
	},
	{ .command = "copy-pipe-no-clear",
	  .args = { "CP", 0, 2, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_copy_pipe_no_clear
	},
	{ .command = "copy-pipe",
	  .args = { "CP", 0, 2, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_pipe
	},
	{ .command = "copy-pipe-and-cancel",
	  .args = { "CP", 0, 2, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_pipe_and_cancel
	},
	{ .command = "copy-pipe-output",
	  .args = { "aCP", 0, 2, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_pipe_output
	},
	{ .command = "copy-output",
	  .args = { "aCP", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_output
	},
	{ .command = "copy-selection-no-clear",
	  .args = { "CP", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_copy_selection_no_clear
	},
	{ .command = "copy-selection",
	  .args = { "CP", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_selection
	},
	{ .command = "copy-selection-and-cancel",
	  .args = { "CP", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_copy_selection_and_cancel
	},
	{ .command = "cursor-down",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_cursor_down
	},
	{ .command = "cursor-down-and-cancel",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_cursor_down_and_cancel
	},
	{ .command = "cursor-left",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_cursor_left
	},
	{ .command = "cursor-right",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_cursor_right
	},
	{ .command = "cursor-up",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_cursor_up
	},
	{ .command = "cursor-centre-vertical",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_centre_vertical,
	},
	{ .command = "cursor-centre-horizontal",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_centre_horizontal,
	},
	{ .command = "end-of-line",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_end_of_line
	},
	{ .command = "goto-line",
	  .args = { "", 1, 1, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_goto_line
	},
	{ .command = "halfpage-down",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_halfpage_down
	},
	{ .command = "halfpage-down-and-cancel",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_halfpage_down_and_cancel
	},
	{ .command = "halfpage-up",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_halfpage_up
	},
	{ .command = "history-bottom",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_history_bottom
	},
	{ .command = "history-top",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_history_top
	},
	{ .command = "jump-again",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_jump_again
	},
	{ .command = "jump-backward",
	  .args = { "", 1, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_jump_backward
	},
	{ .command = "jump-forward",
	  .args = { "", 1, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_jump_forward
	},
	{ .command = "jump-reverse",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_jump_reverse
	},
	{ .command = "jump-to-backward",
	  .args = { "", 1, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_jump_to_backward
	},
	{ .command = "jump-to-forward",
	  .args = { "", 1, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_jump_to_forward
	},
	{ .command = "jump-to-mark",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_jump_to_mark
	},
	{ .command = "keep-column-on",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_keep_column_on
	},
	{ .command = "keep-column-off",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_keep_column_off
	},
	{ .command = "keep-column-toggle",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_keep_column_toggle
	},
	{ .command = "line-numbers-on",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_line_numbers_on
	},
	{ .command = "line-numbers-off",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_line_numbers_off
	},
	{ .command = "line-numbers-toggle",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_line_numbers_toggle
	},
	{ .command = "fold-view-toggle",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_fold_view_toggle
	},
	{ .command = "collapse-output",
	  .args = { "a", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_collapse_output
	},
	{ .command = "expand-output",
	  .args = { "a", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_expand_output
	},
	{ .command = "toggle-output",
	  .args = { "am", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_toggle_output
	},
	{ .command = "next-prompt",
	  .args = { "o", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_next_prompt
	},
	{ .command = "previous-prompt",
	  .args = { "o", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_previous_prompt
	},
	{ .command = "middle-line",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_middle_line
	},
	{ .command = "next-matching-bracket",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_next_matching_bracket
	},
	{ .command = "next-paragraph",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_next_paragraph
	},
	{ .command = "next-space",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_next_space
	},
	{ .command = "next-space-end",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_next_space_end
	},
	{ .command = "next-word",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_next_word
	},
	{ .command = "next-word-end",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_next_word_end
	},
	{ .command = "other-end",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_other_end
	},
	{ .command = "open-output",
	  .args = { "a", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_open_output
	},
	{ .command = "open-selection",
	  .args = { "", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_open_selection
	},
	{ .command = "page-down",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_page_down
	},
	{ .command = "page-down-and-cancel",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_page_down_and_cancel
	},
	{ .command = "page-up",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_page_up
	},
	{ .command = "pipe-no-clear",
	  .args = { "", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_pipe_no_clear
	},
	{ .command = "pipe",
	  .args = { "", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_pipe
	},
	{ .command = "pipe-and-cancel",
	  .args = { "", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_pipe_and_cancel
	},
	{ .command = "pipe-output",
	  .args = { "a", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_pipe_output
	},
	{ .command = "pipe-selection",
	  .args = { "", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_pipe
	},
	{ .command = "previous-matching-bracket",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_previous_matching_bracket
	},
	{ .command = "previous-paragraph",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_previous_paragraph
	},
	{ .command = "previous-space",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_previous_space
	},
	{ .command = "previous-word",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_previous_word
	},
	{ .command = "recentre-top-bottom",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_recentre_top_bottom
	},
	{ .command = "rectangle-on",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_rectangle_on
	},
	{ .command = "rectangle-off",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_rectangle_off
	},
	{ .command = "rectangle-toggle",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_rectangle_toggle
	},
	{ .command = "refresh-on",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_refresh_on
	},
	{ .command = "refresh-off",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_refresh_off
	},
	{ .command = "refresh-now",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_refresh_now
	},
	{ .command = "refresh-toggle",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_refresh_toggle
	},
	{ .command = "scroll-bottom",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_scroll_bottom
	},
	{ .command = "scroll-down",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_scroll_down
	},
	{ .command = "scroll-down-and-cancel",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_scroll_down_and_cancel
	},
	{ .command = "scroll-exit-on",
	  .args = { "", 0, 0, NULL },
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_scroll_exit_on
	},
	{ .command = "scroll-exit-off",
	  .args = { "", 0, 0, NULL },
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_scroll_exit_off
	},
	{ .command = "scroll-exit-toggle",
	  .args = { "", 0, 0, NULL },
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_scroll_exit_toggle
	},
	{ .command = "scroll-middle",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_scroll_middle
	},
	{ .command = "scroll-to-mouse",
	  .args = { "e", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_scroll_to_mouse
	},
	{ .command = "scroll-top",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_scroll_top
	},
	{ .command = "scroll-up",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_scroll_up
	},
	{ .command = "search-again",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_search_again
	},
	{ .command = "search-backward",
	  .args = { "", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_search_backward
	},
	{ .command = "search-backward-text",
	  .args = { "", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_search_backward_text
	},
	{ .command = "search-backward-incremental",
	  .args = { "", 1, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_search_backward_incremental
	},
	{ .command = "search-backward-incremental-regex",
	  .args = { "", 1, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_search_backward_incremental_regex
	},
	{ .command = "search-forward",
	  .args = { "", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_search_forward
	},
	{ .command = "search-forward-text",
	  .args = { "", 0, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_search_forward_text
	},
	{ .command = "search-forward-incremental",
	  .args = { "", 1, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_search_forward_incremental
	},
	{ .command = "search-forward-incremental-regex",
	  .args = { "", 1, 1, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_search_forward_incremental_regex
	},
	{ .command = "search-reset",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_search_reset
	},
	{ .command = "search-reverse",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_search_reverse
	},
	{ .command = "select-output",
	  .args = { "a", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_select_output
	},
	{ .command = "select-line",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_select_line
	},
	{ .command = "select-word",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_select_word
	},
	{ .command = "selection-mode",
	  .args = { "", 0, 1, NULL },
	  .flags = 0,
	  .clear = 0,
	  .f = window_copy_cmd_selection_mode
	},
	{ .command = "set-mark",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_set_mark
	},
	{ .command = "start-of-line",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_start_of_line
	},
	{ .command = "stop-selection",
	  .args = { "", 0, 0, NULL },
	  .flags = 0,
	  .clear = WINDOW_COPY_CMD_CLEAR_ALWAYS,
	  .f = window_copy_cmd_stop_selection
	},
	{ .command = "toggle-position",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_NEVER,
	  .f = window_copy_cmd_toggle_position
	},
	{ .command = "top-line",
	  .args = { "", 0, 0, NULL },
	  .flags = WINDOW_COPY_CMD_FLAG_READONLY,
	  .clear = WINDOW_COPY_CMD_CLEAR_EMACS_ONLY,
	  .f = window_copy_cmd_top_line
	}
};

/* Keep gutter clicks from moving the cursor before toggling output. */
static int
window_copy_mouse_in_gutter(struct window_mode_entry *wme,
    struct mouse_event *m, const char *command)
{
	u_int	 x, y;

	if (m == NULL ||
	    !m->valid ||
	    MOUSE_WHEEL(m->b) ||
	    strcmp(command, "toggle-output") != 0)
		return (0);
	if (cmd_mouse_at(wme->wp, m, &x, &y, 0) != 0 ||
	    x >= window_copy_left_margin(wme))
		return (0);
	return (1);
}

static void
window_copy_command(struct window_mode_entry *wme, struct client *c,
    struct session *s, struct winlink *wl, struct args *args,
    struct mouse_event *m)
{
	struct window_copy_mode_data	*data = wme->data;
	struct window_pane		*wp = wme->wp;
	struct window_copy_cmd_state	 cs;
	enum window_copy_cmd_action	 action;
	enum window_copy_cmd_clear	 clear = WINDOW_COPY_CMD_CLEAR_NEVER;
	const char			*command;
	u_int				 i, count = args_count(args);
	int				 keys, flags;
	char				*error = NULL;

	if (count == 0)
		return;
	command = args_string(args, 0);

	if (m != NULL &&
	    m->valid &&
	    !MOUSE_WHEEL(m->b) &&
	    !window_copy_mouse_in_gutter(wme, m, command))
		window_copy_move_mouse(m);

	cs.wme = wme;
	cs.args = args;
	cs.wargs = NULL;
	cs.m = m;

	cs.c = c;
	cs.s = s;
	cs.wl = wl;

	action = WINDOW_COPY_CMD_MOVE;
	for (i = 0; i < nitems(window_copy_cmd_table); i++) {
		if (strcmp(window_copy_cmd_table[i].command, command) == 0) {
			flags = window_copy_cmd_table[i].flags;
			if (c != NULL &&
			    c->flags & CLIENT_READONLY &&
			    (~flags & WINDOW_COPY_CMD_FLAG_READONLY)) {
				status_message_set(c, -1, 1, 0, 0,
				    "client is read-only");
				return;
			}

			cs.wargs = args_parse(&window_copy_cmd_table[i].args,
			    args_values(args), count, &error);

			if (error != NULL) {
				free(error);
				error = NULL;
			}
			if (cs.wargs == NULL)
				break;

			clear = window_copy_cmd_table[i].clear;
			action = window_copy_cmd_table[i].f(&cs);
			args_free(cs.wargs);
			cs.wargs = NULL;
			break;
		}
	}

	if (strncmp(command, "search-", 7) != 0 && data->searchmark != NULL) {
		keys = options_get_number(wp->window->options, "mode-keys");
		if (clear == WINDOW_COPY_CMD_CLEAR_EMACS_ONLY &&
		    keys == MODEKEY_VI)
			clear = WINDOW_COPY_CMD_CLEAR_NEVER;
		if (clear != WINDOW_COPY_CMD_CLEAR_NEVER) {
			window_copy_clear_marks(wme);
			data->searchx = -1;
			data->searchy = -1;
		}
		if (action == WINDOW_COPY_CMD_MOVE)
			action = WINDOW_COPY_CMD_REDRAW;
	}
	wme->prefix = 1;

	if (action == WINDOW_COPY_CMD_CANCEL)
		window_pane_reset_mode(wp);
	else if (action == WINDOW_COPY_CMD_REDRAW)
		window_copy_redraw_screen(wme);
	else if (action == WINDOW_COPY_CMD_MOVE) {
		/*
		 * If the cursor moves or a similar trivial change is made,
		 * only redraw the first line to update the indicator.
		 */
		window_copy_redraw_lines(wme, 0, 1);
	}
}

static void
window_copy_scroll_to(struct window_mode_entry *wme, u_int px, u_int py,
    int no_redraw)
{
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*gd = data->backing->grid;
	u_int				 offset, gap, old_oy = data->oy;

	data->cx = px;

	if (py >= gd->hsize - data->oy && py < gd->hsize - data->oy + gd->sy)
		data->cy = py - (gd->hsize - data->oy);
	else {
		gap = gd->sy / 4;
		if (gap == 0)
			gap = 1;
		if (py < gd->sy) {
			offset = 0;
			data->cy = py;
		} else if (py > gd->hsize + gd->sy - gap) {
			offset = gd->hsize;
			data->cy = py - gd->hsize;
		} else {
			offset = py + gap - gd->sy;
			data->cy = py - offset;
		}
		data->oy = gd->hsize - offset;
	}

	if (!no_redraw && data->searchmark != NULL && !data->timeout)
		window_copy_search_marks(wme, NULL, data->searchregex, 1);
	window_copy_update_selection(wme, 1, 0);
	if (data->oy != old_oy)
		window_pane_scrollbar_show(wme->wp, 1);
	if (!no_redraw)
		window_copy_redraw_screen(wme);
}

static int
window_copy_search_compare(struct grid *gd, u_int px, u_int py,
    struct grid *sgd, u_int spx, int cis)
{
	struct grid_cell	 gc, sgc;
	const struct utf8_data	*ud, *sud;

	grid_get_cell(gd, px, py, &gc);
	ud = &gc.data;
	grid_get_cell(sgd, spx, 0, &sgc);
	sud = &sgc.data;

	if (*sud->data == '\t' && sud->size == 1 && gc.flags & GRID_FLAG_TAB)
		return (1);

	if (ud->size != sud->size || ud->width != sud->width)
		return (0);

	if (cis && ud->size == 1)
		return (tolower(ud->data[0]) == sud->data[0]);

	return (memcmp(ud->data, sud->data, ud->size) == 0);
}

static int
window_copy_search_lr(struct grid *gd, struct grid *sgd, u_int *ppx, u_int py,
    u_int first, u_int last, int cis)
{
	u_int			 ax, bx, px, pywrap, endline, padding;
	int			 matched;
	struct grid_line	*gl;
	struct grid_cell	 gc;

	endline = gd->hsize + gd->sy - 1;
	for (ax = first; ax < last; ax++) {
		padding = 0;
		for (bx = 0; bx < sgd->sx; bx++) {
			px = ax + bx + padding;
			pywrap = py;
			/* Wrap line. */
			while (px >= gd->sx && pywrap < endline) {
				gl = grid_get_line(gd, pywrap);
				if (~gl->flags & GRID_LINE_WRAPPED)
					break;
				px -= gd->sx;
				pywrap++;
			}
			/* We have run off the end of the grid. */
			if (px - padding >= gd->sx)
				break;

			grid_get_cell(gd, px, pywrap, &gc);
			if (gc.flags & GRID_FLAG_TAB)
				padding += gc.data.width - 1;

			matched = window_copy_search_compare(gd, px, pywrap,
			    sgd, bx, cis);
			if (!matched)
				break;
		}
		if (bx == sgd->sx) {
			*ppx = ax;
			return (1);
		}
	}
	return (0);
}

static int
window_copy_search_rl(struct grid *gd,
    struct grid *sgd, u_int *ppx, u_int py, u_int first, u_int last, int cis)
{
	u_int			 ax, bx, px, pywrap, endline, padding;
	int			 matched;
	struct grid_line	*gl;
	struct grid_cell	 gc;

	endline = gd->hsize + gd->sy - 1;
	for (ax = last; ax > first; ax--) {
		padding = 0;
		for (bx = 0; bx < sgd->sx; bx++) {
			px = ax - 1 + bx + padding;
			pywrap = py;
			/* Wrap line. */
			while (px >= gd->sx && pywrap < endline) {
				gl = grid_get_line(gd, pywrap);
				if (~gl->flags & GRID_LINE_WRAPPED)
					break;
				px -= gd->sx;
				pywrap++;
			}
			/* We have run off the end of the grid. */
			if (px - padding >= gd->sx)
				break;

			grid_get_cell(gd, px, pywrap, &gc);
			if (gc.flags & GRID_FLAG_TAB)
				padding += gc.data.width - 1;

			matched = window_copy_search_compare(gd, px, pywrap,
			    sgd, bx, cis);
			if (!matched)
				break;
		}
		if (bx == sgd->sx) {
			*ppx = ax - 1;
			return (1);
		}
	}
	return (0);
}

static int
window_copy_search_lr_regex(struct grid *gd, u_int *ppx, u_int *psx, u_int py,
    u_int first, u_int last, regex_t *reg)
{
	int			eflags = 0;
	u_int			endline, foundx, foundy, len, pywrap, size = 1;
	char		       *buf;
	regmatch_t		regmatch;
	struct grid_line       *gl;

	/*
	 * This can happen during search if the last match was the last
	 * character on a line.
	 */
	if (first >= last)
		return (0);

	/* Set flags for regex search. */
	if (first != 0)
		eflags |= REG_NOTBOL;

	/* Need to look at the entire string. */
	buf = xmalloc(size);
	buf[0] = '\0';
	buf = window_copy_stringify(gd, py, first, gd->sx, buf, &size);
	len = gd->sx - first;
	endline = gd->hsize + gd->sy - 1;
	pywrap = py;
	while (buf != NULL &&
	    pywrap < endline &&
	    len < WINDOW_COPY_SEARCH_MAX_LINE) {
		gl = grid_get_line(gd, pywrap);
		if (~gl->flags & GRID_LINE_WRAPPED)
			break;
		pywrap++;
		buf = window_copy_stringify(gd, pywrap, 0, gd->sx, buf, &size);
		len += gd->sx;
	}

	if (regexec(reg, buf, 1, &regmatch, eflags) == 0 &&
	    regmatch.rm_so != regmatch.rm_eo) {
		foundx = first;
		foundy = py;
		window_copy_cstrtocellpos(gd, len, &foundx, &foundy,
		    buf + regmatch.rm_so);
		if (foundy == py && foundx < last) {
			*ppx = foundx;
			len -= foundx - first;
			window_copy_cstrtocellpos(gd, len, &foundx, &foundy,
			    buf + regmatch.rm_eo);
			*psx = foundx;
			while (foundy > py) {
				*psx += gd->sx;
				foundy--;
			}
			*psx -= *ppx;
			free(buf);
			return (1);
		}
	}

	free(buf);
	*ppx = 0;
	*psx = 0;
	return (0);
}

static int
window_copy_search_rl_regex(struct grid *gd, u_int *ppx, u_int *psx, u_int py,
    u_int first, u_int last, regex_t *reg)
{
	int			eflags = 0;
	u_int			endline, len, pywrap, size = 1;
	char		       *buf;
	struct grid_line       *gl;

	/* Set flags for regex search. */
	if (first != 0)
		eflags |= REG_NOTBOL;

	/* Need to look at the entire string. */
	buf = xmalloc(size);
	buf[0] = '\0';
	buf = window_copy_stringify(gd, py, first, gd->sx, buf, &size);
	len = gd->sx - first;
	endline = gd->hsize + gd->sy - 1;
	pywrap = py;
	while (buf != NULL &&
	    pywrap < endline &&
	    len < WINDOW_COPY_SEARCH_MAX_LINE) {
		gl = grid_get_line(gd, pywrap);
		if (~gl->flags & GRID_LINE_WRAPPED)
			break;
		pywrap++;
		buf = window_copy_stringify(gd, pywrap, 0, gd->sx, buf, &size);
		len += gd->sx;
	}

	if (window_copy_last_regex(gd, py, first, last, len, ppx, psx, buf,
	    reg, eflags))
	{
		free(buf);
		return (1);
	}

	free(buf);
	*ppx = 0;
	*psx = 0;
	return (0);
}

static const char *
window_copy_cellstring(const struct grid_line *gl, u_int px, size_t *size,
    int *allocated)
{
	static struct utf8_data	 ud;
	struct grid_cell_entry	*gce;
	char			*copy;

	if (px >= gl->cellsize) {
		*size = 1;
		*allocated = 0;
		return (" ");
	}

	gce = &gl->celldata[px];
	if (gce->flags & GRID_FLAG_PADDING) {
		*size = 0;
		*allocated = 0;
		return (NULL);
	}
	if (~gce->flags & GRID_FLAG_EXTENDED) {
		*size = 1;
		*allocated = 0;
		return (&gce->data.data);
	}
	if (gce->flags & GRID_FLAG_TAB) {
		*size = 1;
		*allocated = 0;
		return ("\t");
	}

	utf8_to_data(gl->extddata[gce->offset].data, &ud);
	if (ud.size == 0) {
		*size = 0;
		*allocated = 0;
		return (NULL);
	}
	*size = ud.size;
	*allocated = 1;

	copy = xmalloc(ud.size);
	memcpy(copy, ud.data, ud.size);
	return (copy);
}

/* Find last match in given range. */
static int
window_copy_last_regex(struct grid *gd, u_int py, u_int first, u_int last,
    u_int len, u_int *ppx, u_int *psx, const char *buf, const regex_t *preg,
    int eflags)
{
	u_int		foundx, foundy, oldx, px = 0, savepx, savesx = 0;
	regmatch_t	regmatch;

	foundx = first;
	foundy = py;
	oldx = first;
	while (regexec(preg, buf + px, 1, &regmatch, eflags) == 0) {
		if (regmatch.rm_so == regmatch.rm_eo)
			break;
		window_copy_cstrtocellpos(gd, len, &foundx, &foundy,
		    buf + px + regmatch.rm_so);
		if (foundy > py || foundx >= last)
			break;
		len -= foundx - oldx;
		savepx = foundx;
		window_copy_cstrtocellpos(gd, len, &foundx, &foundy,
		    buf + px + regmatch.rm_eo);
		if (foundy > py || foundx >= last) {
			*ppx = savepx;
			*psx = foundx;
			while (foundy > py) {
				*psx += gd->sx;
				foundy--;
			}
			*psx -= *ppx;
			return (1);
		} else {
			savesx = foundx - savepx;
			len -= savesx;
			oldx = foundx;
		}
		px += regmatch.rm_eo;
	}

	if (savesx > 0) {
		*ppx = savepx;
		*psx = savesx;
		return (1);
	} else {
		*ppx = 0;
		*psx = 0;
		return (0);
	}
}

/* Stringify line and append to input buffer. Caller frees. */
static char *
window_copy_stringify(struct grid *gd, u_int py, u_int first, u_int last,
    char *buf, u_int *size)
{
	u_int			 ax, bx, newsize = *size;
	const struct grid_line	*gl;
	const char		*d;
	size_t			 bufsize = 1024, dlen;
	int			 allocated;

	while (bufsize < newsize)
		bufsize *= 2;
	buf = xrealloc(buf, bufsize);

	gl = grid_peek_line(gd, py);
	if (gl == NULL) {
		buf[*size - 1] = '\0';
		return (buf);
	}
	bx = *size - 1;
	for (ax = first; ax < last; ax++) {
		d = window_copy_cellstring(gl, ax, &dlen, &allocated);
		newsize += dlen;
		while (bufsize < newsize) {
			bufsize *= 2;
			buf = xrealloc(buf, bufsize);
		}
		if (dlen == 1)
			buf[bx++] = *d;
		else if (dlen != 0) {
			memcpy(buf + bx, d, dlen);
			bx += dlen;
		}
		if (allocated)
			free((void *)d);
	}
	buf[newsize - 1] = '\0';

	*size = newsize;
	return (buf);
}

/* Map start of C string containing UTF-8 data to grid cell position. */
static void
window_copy_cstrtocellpos(struct grid *gd, u_int ncells, u_int *ppx, u_int *ppy,
    const char *str)
{
	u_int			 cell, ccell, px, pywrap, pos, len;
	int			 match;
	const struct grid_line	*gl;
	const char		*d;
	size_t			 dlen;
	struct {
		const char	*d;
		size_t		 dlen;
		int		 allocated;
	} *cells;

	/* Populate the array of cell data. */
	cells = xreallocarray(NULL, ncells, sizeof cells[0]);
	cell = 0;
	px = *ppx;
	pywrap = *ppy;
	gl = grid_peek_line(gd, pywrap);
	if (gl == NULL) {
		free(cells);
		return;
	}
	while (cell < ncells) {
		cells[cell].d = window_copy_cellstring(gl, px,
		    &cells[cell].dlen, &cells[cell].allocated);
		cell++;
		px++;
		if (px == gd->sx) {
			px = 0;
			pywrap++;
			gl = grid_peek_line(gd, pywrap);
			if (gl == NULL)
				break;
		}
	}
	ncells = cell;

	/* Locate starting cell. */
	cell = 0;
	len = strlen(str);
	while (cell < ncells) {
		ccell = cell;
		pos = 0;
		match = 1;
		while (ccell < ncells) {
			if (str[pos] == '\0') {
				match = 0;
				break;
			}
			d = cells[ccell].d;
			dlen = cells[ccell].dlen;
			if (dlen == 1) {
				if (str[pos] != *d) {
					match = 0;
					break;
				}
				pos++;
			} else {
				if (dlen > len - pos)
					dlen = len - pos;
				if (memcmp(str + pos, d, dlen) != 0) {
					match = 0;
					break;
				}
				pos += dlen;
			}
			ccell++;
		}
		if (match)
			break;
		cell++;
	}

	/* If not found this will be one past the end. */
	px = *ppx + cell;
	pywrap = *ppy;
	while (px >= gd->sx) {
		px -= gd->sx;
		pywrap++;
	}

	*ppx = px;
	*ppy = pywrap;

	/* Free cell data. */
	for (cell = 0; cell < ncells; cell++) {
		if (cells[cell].allocated)
			free((void *)cells[cell].d);
	}
	free(cells);
}

static void
window_copy_move_left(struct screen *s, u_int *fx, u_int *fy, int wrapflag)
{
	if (*fx == 0) {	/* left */
		if (*fy == 0) { /* top */
			if (wrapflag) {
				*fx = screen_size_x(s) - 1;
				*fy = screen_hsize(s) + screen_size_y(s) - 1;
			}
			return;
		}
		*fx = screen_size_x(s) - 1;
		*fy = *fy - 1;
	} else
		*fx = *fx - 1;
}

static void
window_copy_move_right(struct screen *s, u_int *fx, u_int *fy, int wrapflag)
{
	if (*fx == screen_size_x(s) - 1) { /* right */
		if (*fy == screen_hsize(s) + screen_size_y(s) - 1) { /* bottom */
			if (wrapflag) {
				*fx = 0;
				*fy = 0;
			}
			return;
		}
		*fx = 0;
		*fy = *fy + 1;
	} else
		*fx = *fx + 1;
}

static int
window_copy_is_lowercase(const char *ptr)
{
	while (*ptr != '\0') {
		if (*ptr != tolower((u_char)*ptr))
			return (0);
		++ptr;
	}
	return (1);
}

/*
 * Handle backward wrapped regex searches with overlapping matches. In this case
 * find the longest overlapping match from previous wrapped lines.
 */
static void
window_copy_search_back_overlap(struct grid *gd, regex_t *preg, u_int *ppx,
    u_int *psx, u_int *ppy, u_int endline)
{
	u_int	endx, endy, oldendx, oldendy, px, py, sx;
	int	found = 1;

	oldendx = *ppx + *psx;
	oldendy = *ppy - 1;
	while (oldendx > gd->sx - 1) {
		oldendx -= gd->sx;
		oldendy++;
	}
	endx = oldendx;
	endy = oldendy;
	px = *ppx;
	py = *ppy;
	while (found && px == 0 && py - 1 > endline &&
	       grid_get_line(gd, py - 2)->flags & GRID_LINE_WRAPPED &&
	       endx == oldendx && endy == oldendy) {
		py--;
		found = window_copy_search_rl_regex(gd, &px, &sx, py - 1, 0,
		    gd->sx, preg);
		if (found) {
			endx = px + sx;
			endy = py - 1;
			while (endx > gd->sx - 1) {
				endx -= gd->sx;
				endy++;
			}
			if (endx == oldendx && endy == oldendy) {
				*ppx = px;
				*ppy = py;
			}
		}
	}
}

/*
 * Search for text stored in sgd starting from position fx,fy up to endline. If
 * found, jump to it. If cis then ignore case. The direction is 0 for searching
 * up, down otherwise. If wrap then go to begin/end of grid and try again if
 * not found.
 */
static int
window_copy_search_jump(struct window_mode_entry *wme, struct grid *gd,
    struct grid *sgd, u_int fx, u_int fy, u_int endline, int cis, int wrap,
    int direction, int regex)
{
	u_int	 i, px, sx, ssize = 1;
	int	 found = 0, cflags = REG_EXTENDED;
	char	*sbuf;
	regex_t	 reg;

	if (regex) {
		sbuf = xmalloc(ssize);
		sbuf[0] = '\0';
		sbuf = window_copy_stringify(sgd, 0, 0, sgd->sx, sbuf, &ssize);
		if (cis)
			cflags |= REG_ICASE;
		if (regcomp(&reg, sbuf, cflags) != 0) {
			free(sbuf);
			return (0);
		}
		free(sbuf);
	}

	if (direction) {
		for (i = fy; i <= endline; i++) {
			if (regex) {
				found = window_copy_search_lr_regex(gd,
				    &px, &sx, i, fx, gd->sx, &reg);
			} else {
				found = window_copy_search_lr(gd, sgd,
				    &px, i, fx, gd->sx, cis);
			}
			if (found)
				break;
			fx = 0;
		}
	} else {
		for (i = fy + 1; endline < i; i--) {
			if (regex) {
				found = window_copy_search_rl_regex(gd,
				    &px, &sx, i - 1, 0, fx + 1, &reg);
				if (found) {
					window_copy_search_back_overlap(gd,
					    &reg, &px, &sx, &i, endline);
				}
			} else {
				found = window_copy_search_rl(gd, sgd,
				    &px, i - 1, 0, fx + 1, cis);
			}
			if (found) {
				i--;
				break;
			}
			fx = gd->sx - 1;
		}
	}
	if (regex)
		regfree(&reg);

	if (found) {
		window_copy_scroll_to(wme, px, i, 1);
		return (1);
	}
	if (wrap) {
		return (window_copy_search_jump(wme, gd, sgd,
		    direction ? 0 : gd->sx - 1,
		    direction ? 0 : gd->hsize + gd->sy - 1, fy, cis, 0,
		    direction, regex));
	}
	return (0);
}

static void
window_copy_move_after_search_mark(struct window_copy_mode_data *data,
    u_int *fx, u_int *fy, int wrapflag)
{
	struct screen	*s = data->backing;
	u_int		 at, start;

	if (data->searchmark == NULL)
		return;

	if (window_copy_search_mark_at(data, *fx, *fy, &start) == 0 &&
	    data->searchmark[start] != 0) {
		while (window_copy_search_mark_at(data, *fx, *fy, &at) == 0) {
			if (data->searchmark[at] != data->searchmark[start])
				break;
			/* A match cannot continue past the end of the grid. */
			if (*fx == screen_size_x(s) - 1 &&
			    *fy == screen_hsize(s) + screen_size_y(s) - 1) {
				window_copy_move_right(s, fx, fy, wrapflag);
				break;
			}

			window_copy_move_right(s, fx, fy, wrapflag);
		}
	}
}

/*
 * Search in for text searchstr. If direction is 0 then search up, otherwise
 * down.
 */
static int
window_copy_search(struct window_mode_entry *wme, int direction, int regex)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = data->backing, ss;
	struct screen_write_ctx		 ctx;
	struct grid			*gd = s->grid;
	const char			*str = data->searchstr;
	u_int				 at, endline, fx, fy, start, ssx;
	int				 cis, found, keys, visible_only;
	int				 wrapflag;

	if (regex && str[strcspn(str, "^$*+()?[].\\")] == '\0')
		regex = 0;

	data->searchdirection = direction;

	if (data->timeout)
		return (0);

	if (data->searchall || wp->searchstr == NULL ||
	    data->searchpos == NULL ||
	    wp->searchregex != regex) {
		visible_only = 0;
		data->searchall = 0;
	} else
		visible_only = (strcmp(wp->searchstr, str) == 0);
	if (visible_only == 0 && data->searchmark != NULL)
		window_copy_clear_marks(wme);
	free(wp->searchstr);
	wp->searchstr = xstrdup(str);
	wp->searchregex = regex;

	fx = data->cx;
	fy = screen_hsize(data->backing) - data->oy + data->cy;

	if ((ssx = screen_write_strlen("%s", str)) == 0)
		return (0);
	screen_init(&ss, ssx, 1, 0);
	screen_write_start(&ctx, &ss);
	screen_write_nputs(&ctx, -1, &grid_default_cell, "%s", str);
	screen_write_stop(&ctx);

	wrapflag = options_get_number(wp->window->options, "wrap-search");
	cis = window_copy_is_lowercase(str);

	keys = options_get_number(wp->window->options, "mode-keys");

	if (direction) {
		/*
		 * Behave according to mode-keys. If it is emacs, search forward
		 * leaves the cursor after the match. If it is vi, the cursor
		 * remains at the beginning of the match, regardless of
		 * direction, which means that we need to start the next search
		 * after the term the cursor is currently on when searching
		 * forward.
		 */
		if (keys == MODEKEY_VI) {
			if (data->searchmark != NULL)
				window_copy_move_after_search_mark(data, &fx,
				    &fy, wrapflag);
			else {
				/*
				 * When there are no search marks, start the
				 * search after the current cursor position.
				 */
				window_copy_move_right(s, &fx, &fy, wrapflag);
			}
		}
		endline = gd->hsize + gd->sy - 1;
	} else {
		window_copy_move_left(s, &fx, &fy, wrapflag);
		endline = 0;
	}

	found = window_copy_search_jump(wme, gd, ss.grid, fx, fy, endline, cis,
	    wrapflag, direction, regex);
	if (found) {
		window_copy_search_marks(wme, &ss, regex, visible_only);
		fx = data->cx;
		fy = screen_hsize(data->backing) - data->oy + data->cy;

		/*
		 * When searching forward, if the cursor is not at the beginning
		 * of the mark, search again.
		 */
		if (direction &&
		    window_copy_search_mark_at(data, fx, fy, &at) == 0 &&
		    at > 0 &&
		    data->searchmark != NULL &&
		    data->searchmark[at] == data->searchmark[at - 1]) {
			window_copy_move_after_search_mark(data, &fx, &fy,
			    wrapflag);
			window_copy_search_jump(wme, gd, ss.grid, fx,
			    fy, endline, cis, wrapflag, direction,
			    regex);
			fx = data->cx;
			fy = screen_hsize(data->backing) - data->oy + data->cy;
		}
		if (direction) {
			window_copy_search_set_index(data, fx, fy);
			/*
			 * When in Emacs mode, position the cursor just after
			 * the mark.
			 */
			if (keys == MODEKEY_EMACS) {
				window_copy_move_after_search_mark(data, &fx,
				    &fy, wrapflag);
				data->cx = fx;
				data->cy = fy - screen_hsize(data->backing) +
				    data-> oy;
			}
		} else {
			/*
			 * When searching backward, position the cursor at the
			 * beginning of the mark.
			 */
			if (window_copy_search_mark_at(data, fx, fy,
			        &start) == 0) {
				while (window_copy_search_mark_at(data, fx, fy,
				           &at) == 0 &&
				       data->searchmark != NULL &&
				       data->searchmark[at] ==
				           data->searchmark[start]) {
					data->cx = fx;
					data->cy = fy -
					    screen_hsize(data->backing) +
					    data-> oy;
					if (at == 0)
						break;

					window_copy_move_left(s, &fx, &fy, 0);
				}
			}
			fx = data->cx;
			fy = screen_hsize(data->backing) - data->oy + data->cy;
			window_copy_search_set_index(data, fx, fy);
		}
	} else if (!visible_only)
		window_copy_search_marks(wme, &ss, regex, 0);
	window_copy_redraw_screen(wme);

	screen_free(&ss);
	return (found);
}

static void
window_copy_visible_lines(struct window_copy_mode_data *data, u_int *start,
    u_int *end)
{
	struct grid		*gd = data->backing->grid;
	const struct grid_line	*gl;

	for (*start = gd->hsize - data->oy; *start > 0; (*start)--) {
		gl = grid_peek_line(gd, (*start) - 1);
		if (gl == NULL || ~gl->flags & GRID_LINE_WRAPPED)
			break;
	}
	*end = gd->hsize - data->oy + gd->sy;
}

static int
window_copy_search_mark_at(struct window_copy_mode_data *data, u_int px,
    u_int py, u_int *at)
{
	struct screen	*s = data->backing;
	struct grid	*gd = s->grid;

	if (px >= gd->sx)
		return (-1);
	if (py < gd->hsize - data->oy)
		return (-1);
	if (py > gd->hsize - data->oy + gd->sy - 1)
		return (-1);
	*at = ((py - (gd->hsize - data->oy)) * gd->sx) + px;
	return (0);
}

/*
 * Get the search mark position of the cursor. If the cursor is after the last
 * column, use the last cell and set after.
 */
static int
window_copy_search_mark_at_cursor(struct window_copy_mode_data *data,
    u_int *at, int *after)
{
	u_int	cx = data->cx, cy, sx = screen_size_x(data->backing);

	cy = screen_hsize(data->backing) - data->oy + data->cy;
	*after = (cx >= sx);
	if (*after)
		cx = sx - 1;
	return (window_copy_search_mark_at(data, cx, cy, at));
}

static u_int
window_copy_clip_width(u_int width, u_int b, u_int sx, u_int sy)
{
	return ((b + width > sx * sy) ? (sx * sy) - b : width);
}

static int
window_copy_grow_searchpos(struct window_copy_mode_data *data, u_int px,
    u_int py, u_int sx)
{
	u_int	 pos;

	if (py > (UINT_MAX - px) / sx) {
		free(data->searchpos);
		data->searchpos = NULL;
		data->searchposcount = 0;
		data->searchpossize = 0;
		return (0);
	}
	if (data->searchposcount == data->searchpossize) {
		data->searchpossize *= 2;
		data->searchpos = xreallocarray(data->searchpos,
		    data->searchpossize, sizeof *data->searchpos);
	}
	pos = py * sx + px;
	data->searchpos[data->searchposcount++] = pos;
	return (1);
}

static void
window_copy_search_set_index(struct window_copy_mode_data *data, u_int px,
    u_int py)
{
	u_int	 position, left = 0, right = data->searchposcount, middle;
	u_int	 sx = data->backing->grid->sx;

	data->searchindex = -1;
	if (py > (UINT_MAX - px) / sx)
		return;
	position = py * sx + px;
	while (left < right) {
		middle = left + ((right - left) / 2);
		if (data->searchpos[middle] < position)
			left = middle + 1;
		else
			right = middle;
	}
	if (left < data->searchposcount && data->searchpos[left] == position)
		data->searchindex = left + 1;
}

static u_int
window_copy_search_mark_match(struct window_copy_mode_data *data, u_int px,
    u_int py, u_int width, int regex)
{
	struct grid		*gd = data->backing->grid;
	struct grid_cell	 gc;
	u_int			 i, b, w = width, sx = gd->sx, sy = gd->sy;

	if (window_copy_search_mark_at(data, px, py, &b) == 0) {
		width = window_copy_clip_width(width, b, sx, sy);
		w = width;
		for (i = b; i < b + w; i++) {
			if (!regex) {
				grid_get_cell(gd, px + (i - b), py, &gc);
				if (gc.flags & GRID_FLAG_TAB)
					w += gc.data.width - 1;
				w = window_copy_clip_width(w, b, sx, sy);
			}
			if (data->searchmark[i] != 0)
				continue;
			data->searchmark[i] = data->searchgen;
		}
		if (data->searchgen == UCHAR_MAX)
			data->searchgen = 1;
		else
			data->searchgen++;
	}

	return (w);
}

static int
window_copy_search_marks(struct window_mode_entry *wme, struct screen *ssp,
    int regex, int visible_only)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = data->backing, ss;
	struct screen_write_ctx		 ctx;
	struct grid			*gd = s->grid;
	struct grid_cell		 gc;
	int				 found, cis, stopped = 0, oldindex;
	int				 trackpos = 0;
	int				 cflags = REG_EXTENDED;
	u_int				 px, py, nfound = 0, width;
	u_int				 ssize = 1, start, end, sx = gd->sx;
	u_int				 sy = gd->sy;
	char				*sbuf;
	regex_t				 reg;
	uint64_t			 stop = 0, tstart, t;

	if (ssp == NULL) {
		width = screen_write_strlen("%s", data->searchstr);
		screen_init(&ss, width, 1, 0);
		screen_write_start(&ctx, &ss);
		screen_write_nputs(&ctx, -1, &grid_default_cell, "%s",
		    data->searchstr);
		screen_write_stop(&ctx);
		ssp = &ss;
	} else
		width = screen_size_x(ssp);

	cis = window_copy_is_lowercase(data->searchstr);

	if (regex) {
		sbuf = xmalloc(ssize);
		sbuf[0] = '\0';
		sbuf = window_copy_stringify(ssp->grid, 0, 0, ssp->grid->sx,
		    sbuf, &ssize);
		if (cis)
			cflags |= REG_ICASE;
		if (regcomp(&reg, sbuf, cflags) != 0) {
			free(sbuf);
			free(data->searchmark);
			data->searchmark = NULL;
			return (0);
		}
		free(sbuf);
	}
	tstart = get_timer();

	if (visible_only)
		window_copy_visible_lines(data, &start, &end);
	else {
		start = 0;
		end = gd->hsize + sy;
		stop = get_timer() + WINDOW_COPY_SEARCH_ALL_TIMEOUT;
		oldindex = data->searchindex;
		data->searchindex = -1;
		free(data->searchpos);
		data->searchpos = xreallocarray(NULL, 64,
		    sizeof *data->searchpos);
		data->searchposcount = 0;
		data->searchpossize = 64;
		trackpos = 1;
	}

again:
	free(data->searchmark);
	data->searchmark = xcalloc(sx, sy);
	data->searchgen = 1;

	for (py = start; py < end; py++) {
		px = 0;
		for (;;) {
			if (regex) {
				found = window_copy_search_lr_regex(gd,
				    &px, &width, py, px, sx, &reg);
				grid_get_cell(gd, px + width - 1, py, &gc);
				if (gc.data.width > 2)
					width += gc.data.width - 1;
				if (!found)
					break;
			} else {
				found = window_copy_search_lr(gd, ssp->grid,
				    &px, py, px, sx, cis);
				if (!found)
					break;
			}
			nfound++;
			if (!visible_only && trackpos)
				trackpos = window_copy_grow_searchpos(data, px, py,
				    sx);
			px += window_copy_search_mark_match(data, px, py, width,
			    regex);
		}

		t = get_timer();
		if (t - tstart > WINDOW_COPY_SEARCH_TIMEOUT) {
			data->timeout = 1;
			break;
		}
		if (stop != 0 && t > stop) {
			stopped = 1;
			break;
		}
	}
	if (data->timeout) {
		window_copy_clear_marks(wme);
		goto out;
	}

	if (stopped && stop != 0) {
		/* Try again but just the visible context. */
		window_copy_visible_lines(data, &start, &end);
		stop = 0;
		goto again;
	}

	if (!visible_only) {
		if (stopped) {
			data->searchindex = -1;
			if (trackpos) {
				/* Keep this non-NULL to avoid another full search. */
				data->searchpos = xreallocarray(data->searchpos, 1,
				    sizeof *data->searchpos);
				data->searchpossize = 1;
			}
			data->searchposcount = 0;
			if (nfound > 1000)
				data->searchcount = 1000;
			else if (nfound > 100)
				data->searchcount = 100;
			else if (nfound > 10)
				data->searchcount = 10;
			else
				data->searchcount = -1;
			data->searchmore = 1;
		} else {
			data->searchcount = nfound;
			data->searchmore = 0;
			if (data->searchindex == -1 && oldindex > 0 &&
			    oldindex <= data->searchcount)
				data->searchindex = oldindex;
		}
	}

out:
	if (ssp == &ss)
		screen_free(&ss);
	if (regex)
		regfree(&reg);
	return (1);
}

static void
window_copy_clear_marks(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;

	data->searchcount = -1;
	data->searchindex = -1;
	data->searchmore = 0;
	free(data->searchpos);
	data->searchpos = NULL;
	data->searchposcount = 0;
	data->searchpossize = 0;

	free(data->searchmark);
	data->searchmark = NULL;
}

static int
window_copy_search_up(struct window_mode_entry *wme, int regex)
{
	return (window_copy_search(wme, 0, regex));
}

static int
window_copy_search_down(struct window_mode_entry *wme, int regex)
{
	return (window_copy_search(wme, 1, regex));
}

static void
window_copy_goto_line(struct window_mode_entry *wme, const char *linestr)
{
	struct window_copy_mode_data	*data = wme->data;
	const char			*errstr;
	u_int				 hsize = screen_hsize(data->backing);
	u_int				 line, y, target;
	int				 lineno;

	lineno = strtonum(linestr, -1, INT_MAX, &errstr);
	if (errstr != NULL)
		return;

	if (window_copy_line_number_is_absolute(wme)) {
		if (data->fold_view) {
			/* Hidden source rows use the preceding visible row. */
			target = 0;
			if (lineno > 0)
				target = lineno - 1;
			line = 1;
			for (y = 0; y <= hsize; y++) {
				if (window_copy_source_line(data, y) > target)
					break;
				line = y + 1;
			}
		} else if (lineno <= 0)
			line = 1;
		else if ((u_int)lineno > hsize + 1)
			line = hsize + 1;
		else
			line = lineno;
		data->oy = hsize - (line - 1);
	} else {
		if (lineno < 0 || (u_int)lineno > hsize)
			lineno = hsize;
		data->oy = lineno;
	}

	window_copy_update_selection(wme, 1, 0);
	window_copy_redraw_screen(wme);
}

static void
window_copy_match_start_end(struct window_copy_mode_data *data, u_int at,
    u_int *start, u_int *end)
{
	struct grid	*gd = data->backing->grid;
	u_int		 last = (gd->sy * gd->sx) - 1;
	u_char		 mark = data->searchmark[at];

	*start = *end = at;
	while (*start != 0 && data->searchmark[*start] == mark)
		(*start)--;
	if (data->searchmark[*start] != mark)
		(*start)++;
	while (*end != last && data->searchmark[*end] == mark)
		(*end)++;
	if (data->searchmark[*end] != mark)
		(*end)--;
}

static char *
window_copy_match_at_cursor(struct window_copy_mode_data *data)
{
	struct grid	*gd = data->backing->grid;
	struct grid_cell gc;
	u_int		 at, start, end, px, py;
	u_int		 sx = screen_size_x(data->backing);
	char		*buf = NULL;
	size_t		 len = 0;
	int		 after;

	if (data->searchmark == NULL)
		return (NULL);

	if (window_copy_search_mark_at_cursor(data, &at, &after) != 0)
		return (NULL);
	if (data->searchmark[at] == 0) {
		/* Allow one position after the match. */
		if (after || at == 0 || data->searchmark[--at] == 0)
			return (NULL);
	}
	window_copy_match_start_end(data, at, &start, &end);

	/*
	 * Cells will not be set in the marked array unless they are valid text
	 * and wrapping will be taken care of, so we can just copy.
 	 */
	for (at = start; at <= end; at++) {
		py = at / sx;
		px = at - (py * sx);

		grid_get_cell(gd, px, gd->hsize + py - data->oy, &gc);
		if (gc.flags & GRID_FLAG_TAB) {
			buf = xrealloc(buf, len + 2);
			buf[len] = '\t';
			len++;
		} else if (gc.flags & GRID_FLAG_PADDING) {
			/* nothing to do */
		} else {
			buf = xrealloc(buf, len + gc.data.size + 1);
			memcpy(buf + len, gc.data.data, gc.data.size);
			len += gc.data.size;
		}
	}
	if (len != 0)
		buf[len] = '\0';
	return (buf);
}

static void
window_copy_update_style(struct window_mode_entry *wme, u_int fx, u_int fy,
    struct grid_cell *gc, const struct grid_cell *mgc,
    const struct grid_cell *cgc, const struct grid_cell *mkgc,
    const struct grid_cell *clgc)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	u_int				 mark, start, end, cy, cursor, current;
	int				 inv = 0, found = 0, after;
	int				 keys;

	cy = screen_hsize(data->backing) - data->oy + data->cy;
	if (fy == cy) {
		if (clgc->fg != 8)
			gc->fg = clgc->fg;
		if (clgc->bg != 8)
			gc->bg = clgc->bg;
		gc->attr |= clgc->attr;
	}

	if (data->showmark && fy == data->my) {
		gc->attr = mkgc->attr;
		if (fx == data->mx)
			inv = 1;
		if (inv) {
			gc->fg = mkgc->bg;
			gc->bg = mkgc->fg;
		}
		else {
			gc->fg = mkgc->fg;
			gc->bg = mkgc->bg;
		}
	}

	if (data->searchmark == NULL)
		return;

	if (window_copy_search_mark_at(data, fx, fy, &current) != 0)
		return;
	mark = data->searchmark[current];
	if (mark == 0)
		return;

	if (window_copy_search_mark_at_cursor(data, &cursor, &after) == 0) {
		keys = options_get_number(wp->window->options, "mode-keys");
		if ((after || cursor != 0) &&
		    keys == MODEKEY_EMACS &&
		    data->searchdirection) {
			if (!after)
				cursor--;
			if (data->searchmark[cursor] == mark)
				found = 1;
		} else if (!after && data->searchmark[cursor] == mark)
			found = 1;
		if (found) {
			window_copy_match_start_end(data, cursor, &start, &end);
			if (current >= start && current <= end) {
				gc->attr = cgc->attr;
				if (inv) {
					gc->fg = cgc->bg;
					gc->bg = cgc->fg;
				}
				else {
					gc->fg = cgc->fg;
					gc->bg = cgc->bg;
				}
				return;
			}
		}
	}

	gc->attr = mgc->attr;
	if (inv) {
		gc->fg = mgc->bg;
		gc->bg = mgc->fg;
	}
	else {
		gc->fg = mgc->fg;
		gc->bg = mgc->bg;
	}
}

static void
window_copy_write_one(struct window_mode_entry *wme,
    struct screen_write_ctx *ctx, u_int px, u_int py, u_int fy, u_int nx,
    const struct grid_cell *mgc, const struct grid_cell *cgc,
    const struct grid_cell *mkgc, const struct grid_cell *clgc)
{
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*gd = data->backing->grid;
	struct grid_cell		 gc;
	u_int				 fx, end = data->ox + nx, x, i, width;

	screen_write_cursormove(ctx, px, py, 0);
	for (fx = data->ox; fx < end; fx++) {
		x = px + fx - data->ox;
		grid_get_cell(gd, fx, fy, &gc);
		if (fx + gc.data.width <= end) {
#ifdef ENABLE_IMAGES
			if (image_grid_area_has_images(gd, fx, fy,
			    gc.data.width, 1)) {
				grid_view_set_cell(ctx->s->grid, x, py, &gc);
				screen_write_cursormove(ctx, x + gc.data.width,
				    py, 0);
				continue;
			}
#endif
			window_copy_update_style(wme, fx, fy, &gc, mgc, cgc,
			    mkgc, clgc);
			if (gc.flags & GRID_FLAG_PADDING) {
				if (ctx->s->cy == py && ctx->s->cx <= x) {
					gc.flags &= ~GRID_FLAG_PADDING;
					screen_write_cursormove(ctx, x, py, 0);
					screen_write_putc(ctx, &gc, ' ');
				}
			} else if (gc.flags & GRID_FLAG_TAB) {
				width = gc.data.width;
				gc.flags &= ~GRID_FLAG_TAB;
				for (i = 0; i < width; i++)
					screen_write_putc(ctx, &gc, ' ');
			} else
				screen_write_cell(ctx, &gc);
		} else
			screen_write_putc(ctx, &grid_default_cell, ' ');
	}
}

static int
window_copy_line_number_mode(struct window_mode_entry *wme)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	struct options			*oo = wp->window->options;
	int				 mode;

	if (!data->line_numbers)
		return (WINDOW_COPY_LINE_NUMBERS_OFF);
	mode = options_get_number(oo, "copy-mode-line-numbers");
	if (data->line_numbers == 2 && mode == WINDOW_COPY_LINE_NUMBERS_OFF)
		return (WINDOW_COPY_LINE_NUMBERS_DEFAULT);
	return (mode);
}

static int
window_copy_line_number_is_absolute(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	int				 mode;

	mode = window_copy_line_number_mode(wme);
	if (data->fold_view && mode == WINDOW_COPY_LINE_NUMBERS_DEFAULT)
		return (1);
	switch (mode) {
	case WINDOW_COPY_LINE_NUMBERS_ABSOLUTE:
	case WINDOW_COPY_LINE_NUMBERS_RELATIVE:
	case WINDOW_COPY_LINE_NUMBERS_HYBRID:
		return (1);
	case WINDOW_COPY_LINE_NUMBERS_OFF:
	case WINDOW_COPY_LINE_NUMBERS_DEFAULT:
		return (0);
	}
	fatalx("bad line number mode");
}

static int
window_copy_line_numbers_active(struct window_mode_entry *wme)
{
	return (window_copy_line_number_mode(wme) !=
	    WINDOW_COPY_LINE_NUMBERS_OFF);
}

static int
window_copy_cursor_line_active(struct window_mode_entry *wme)
{
	struct options	*oo = wme->wp->window->options;
	const char	*s;

	s = options_get_string(oo, "copy-mode-current-line-style");
	return (strcmp(s, "default") != 0);
}

/* Size the number column for the largest displayed row index. */
static u_int
window_copy_line_number_width(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int				 lines, digits;
	int				 mode;

	mode = window_copy_line_number_mode(wme);
	if (mode == WINDOW_COPY_LINE_NUMBERS_OFF)
		return (0);

	lines = screen_hsize(data->backing) + screen_size_y(data->backing) + 1;
	if (data->fold_view &&
	    mode != WINDOW_COPY_LINE_NUMBERS_RELATIVE &&
	    lines < data->source_line_count)
		lines = data->source_line_count;
	digits = 1;
	while (lines >= 10) {
		lines /= 10;
		digits++;
	}
	if (digits < 3)
		digits = 3;
	if (screen_size_x(&data->screen) < digits + 3)
		return (0);
	return (digits + 1);
}

/* Get the combined width of line numbers and the fold gutter. */
static u_int
window_copy_left_margin(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int				 width, sx;

	sx = screen_size_x(&data->screen);
	width = window_copy_line_number_width(wme);
	if (data->fold_view)
		width += data->output_status_width + 2;

	/* Leave at least one column for text in a narrow pane. */
	if (data->fold_view && width >= sx)
		width = sx - 1;
	return (width);
}

/* Pan the view to keep the cursor and its search match visible. */
static int
window_copy_update_view(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*gd = data->backing->grid;
	struct grid_cell		 gc;
	u_int				 sx = screen_size_x(&data->screen);
	u_int				 width, ox, cx, py, right, at, first, last;

	width = window_copy_left_margin(wme);
	ox = 0;
	if (width != 0) {
		cx = data->cx;
		py = gd->hsize - data->oy + data->cy;
		grid_get_cell(gd, cx, py, &gc);
		while (cx > 0 && (gc.flags & GRID_FLAG_PADDING))
			grid_get_cell(gd, --cx, py, &gc);
		right = cx + gc.data.width;
		if (right == cx)
			right++;
		if (data->searchmark != NULL &&
		    window_copy_search_mark_at(data, data->cx, py, &at) == 0 &&
		    data->searchmark[at] != 0) {
			window_copy_match_start_end(data, at, &first, &last);
			last = data->cx + last - at + 1;
			if (last > gd->sx)
				last = gd->sx;
			if (right < last)
				right = last;
		}

		/* Show the right edge until the cursor moves off the left. */
		ox = data->ox;
		if (ox > width)
			ox = width;
		if (cx < ox)
			ox = 0;
		if (right > ox + sx - width) {
			ox = width;
			if (ox > cx)
				ox = cx;
		}
	}
	if (ox == data->ox && width == data->line_width)
		return (0);

	data->ox = ox;
	data->line_width = width;
	screen_set_selection_offset(&data->screen, width, ox);
#ifdef ENABLE_IMAGES
	data->image_base_set = 0;
#endif
	return (1);
}

static u_int
window_copy_cursor_offset(struct window_mode_entry *wme, u_int cx)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int				 sx = screen_size_x(&data->screen);

	if (data->line_width == 0)
		return (cx);
	if (cx < data->ox)
		return (data->line_width);
	cx += data->line_width - data->ox;
	if (cx >= sx)
		return (sx - 1);
	return (cx);
}

static u_int
window_copy_cursor_unoffset(struct window_mode_entry *wme, u_int vx)
{
	struct window_copy_mode_data	*data = wme->data;

	if (vx < data->line_width)
		return (data->ox);
	return (data->ox + vx - data->line_width);
}

void
window_copy_set_line_numbers(struct window_pane *wp, int enabled)
{
	struct window_mode_entry	*wme = TAILQ_FIRST(&wp->modes);

	if (wme == NULL || wme->mode != &window_copy_mode)
		return;
	window_copy_set_line_numbers1(wme, enabled, 0);
}

static void
window_copy_set_line_numbers1(struct window_mode_entry *wme, int enabled,
    int force)
{
	struct window_copy_mode_data	*data = wme->data;
	struct options			*oo = wme->wp->window->options;
	int				 active, line_numbers;

	if (data == NULL)
		return;
	active = window_copy_line_numbers_active(wme);
	if (!enabled)
		line_numbers = 0;
	else if (force && options_get_number(oo, "copy-mode-line-numbers") ==
	    WINDOW_COPY_LINE_NUMBERS_OFF)
		line_numbers = 2;
	else
		line_numbers = 1;
	if (data->line_numbers == line_numbers && active == enabled)
		return;
	data->line_numbers = line_numbers;
	window_copy_redraw_screen(wme);
}

int
window_copy_get_current_offset(struct window_pane *wp, u_int *offset,
    u_int *size)
{
	struct window_mode_entry	*wme = TAILQ_FIRST(&wp->modes);
	struct window_copy_mode_data	*data = wme->data;
	u_int				 hsize;

	if (data == NULL)
		return (0);
	hsize = screen_hsize(data->backing);

	*offset = hsize - data->oy;
	*size = hsize;
	return (1);
}

/* Choose the fold control or tree character. */
static char
window_copy_gutter_control(struct window_copy_mode_data *data,
    struct window_copy_line *line, u_int y)
{
	struct window_copy_line	*next;
	u_int			 output = UINT_MAX;
	int			 flag;

	if (line == NULL)
		return (' ');
	flag = line->output_flag;

	if (line->flags & WINDOW_COPY_LINE_CONTROL) {
		/* Initial output uses the flag on source row zero. */
		if (line->flags & WINDOW_COPY_LINE_INITIAL) {
			output = 0;
			flag = WINDOW_COPY_FOLD_INITIAL;
		}
		else if ((line->flags & WINDOW_COPY_LINE_EXPANDABLE) &&
		    line->output_line < data->source_line_count) {
			output = line->output_line;
		}
		if (output == UINT_MAX)
			return (' ');

		if (data->source_flags[output] & flag)
			return ('+');
		return ('-');
	}
	if (~line->flags & WINDOW_COPY_LINE_MEMBER)
		return (' ');
	next = window_copy_get_line_info(data, y + 1);

	if (next == NULL ||
	    (~next->flags & WINDOW_COPY_LINE_MEMBER) ||
	    next->output_line != line->output_line ||
	    next->output_flag != line->output_flag)
		return ('m'); /* ACS lower-left corner */
	return ('x'); /* ACS vertical line */
}

/* Draw fold controls and exit status. */
static void
window_copy_write_gutter(struct window_mode_entry *wme,
    struct screen_write_ctx *ctx, u_int py, u_int line_width,
    const struct grid_cell *gc)
{
	struct window_copy_mode_data	*data = wme->data;
	struct window_copy_line		*line;
	struct grid_cell		 control_gc;
	u_int				 backing_y, i, width, status_width, sx;
	char				 control, *status;

	/* Leave one text column to avoid wrapping. */
	sx = screen_size_x(ctx->s);
	if (line_width >= sx - 1)
		return;
	width = data->line_width - line_width;
	status_width = 0;
	if (width > 2)
		status_width = width - 2;

	backing_y = screen_hsize(data->backing) - data->oy + py;
	line = window_copy_get_line_info(data, backing_y);
	control = window_copy_gutter_control(data, line, backing_y);

	screen_write_cursormove(ctx, line_width, py, 0);
	for (i = 0; i < width; i++)
		screen_write_putc(ctx, gc, ' ');

	if (control != ' ') {
		screen_write_cursormove(ctx,
		    line_width + status_width, py, 0);
		memcpy(&control_gc, gc, sizeof control_gc);

		/* Use ACS for tree branches. */
		switch (control) {
		case 'x':
		case 'm':
			control_gc.attr |= GRID_ATTR_CHARSET;
			break;
		}
		screen_write_putc(ctx, &control_gc, control);
	}
	if (line == NULL ||
	    (~line->flags & WINDOW_COPY_LINE_CONTROL) ||
	    status_width == 0)
		return;
	status = window_copy_expand_exit_status(wme, line);
	screen_write_cursormove(ctx, line_width, py, 0);
	format_draw(ctx, gc, status_width, status, NULL, 0);
	free(status);
}

static void
window_copy_write_line(struct window_mode_entry *wme,
    struct screen_write_ctx *ctx, u_int py)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	struct options			*oo = wp->window->options;
	struct grid_cell		 gc, mgc, cgc, mkgc, clgc, ln_gc;
	struct grid_cell		 cur_ln_gc;
	const struct grid_cell		*line_gc;
	u_int				 sx = screen_size_x(s);
	u_int				 hsize = screen_hsize(data->backing);
	u_int				 width = data->line_width;
	u_int				 line_width, backing_y;
	u_int				 absolute, line_number, content_sx = sx - width;
	const char			*value;
	char				*expanded;
	struct format_tree		*ft;
	int				 current, mode;
#ifdef ENABLE_IMAGES
	int				 flags;
#endif

	line_width = window_copy_line_number_width(wme);
	if (line_width > width)
		line_width = width;
	screen_write_cursormove(ctx, 0, py, 0);

	ft = format_create_defaults(NULL, NULL, NULL, NULL, wp);

	style_apply(&gc, oo, "copy-mode-position-style", ft);
	gc.flags |= GRID_FLAG_NOPALETTE;
	style_apply(&mgc, oo, "copy-mode-match-style", ft);
	mgc.flags |= GRID_FLAG_NOPALETTE;
	style_apply(&cgc, oo, "copy-mode-current-match-style", ft);
	cgc.flags |= GRID_FLAG_NOPALETTE;
	style_apply(&mkgc, oo, "copy-mode-mark-style", ft);
	mkgc.flags |= GRID_FLAG_NOPALETTE;
	style_apply(&clgc, oo, "copy-mode-current-line-style", ft);
	clgc.flags |= GRID_FLAG_NOPALETTE;
	if (width != 0) {
		style_apply(&ln_gc, oo, "copy-mode-line-number-style", ft);
		ln_gc.flags |= GRID_FLAG_NOPALETTE;
		style_apply(&cur_ln_gc, oo,
		    "copy-mode-current-line-number-style", ft);
		cur_ln_gc.flags |= GRID_FLAG_NOPALETTE;
		current = (py == data->cy);

		line_gc = &ln_gc;
		if (current)
			line_gc = &cur_ln_gc;
		backing_y = hsize - data->oy + py;

		absolute = window_copy_source_line(data, backing_y) + 1;
		mode = window_copy_line_number_mode(wme);
		if (mode == WINDOW_COPY_LINE_NUMBERS_DEFAULT) {
			if (data->fold_view)
				line_number = absolute;
			else if (py < data->oy)
				line_number = data->oy - py;
			else
				line_number = py - data->oy;
		} else if (mode == WINDOW_COPY_LINE_NUMBERS_ABSOLUTE)
			line_number = absolute;
		else if (mode == WINDOW_COPY_LINE_NUMBERS_HYBRID && current)
			line_number = absolute;
		else if (py > data->cy)
			line_number = py - data->cy;
		else
			line_number = data->cy - py;

		/* The gutter can remain when line numbers are disabled. */
		if (line_width != 0) {
			screen_write_cursormove(ctx, 0, py, 0);
			screen_write_nputs(ctx, line_width, line_gc, "%*u ",
			    (int)line_width - 1, line_number);
		}
		if (data->fold_view) {
			window_copy_write_gutter(wme, ctx, py, line_width,
			    line_gc);
		}
	}

	window_copy_write_one(wme, ctx, width, py, hsize - data->oy + py,
	    content_sx, &mgc, &cgc, &mkgc, &clgc);

#ifdef ENABLE_IMAGES
	image_grid_free_line(s->grid, &s->grid->linedata[s->grid->hsize + py]);
	image_grid_copy_area(s->grid, width, s->grid->hsize + py,
	    data->backing->grid, data->ox, hsize - data->oy + py, content_sx, 1);
	if (data->image_refresh)
		image_redraw_area(ctx, width, py, content_sx, 1);
	flags = ctx->flags;
	ctx->flags |= SCREEN_WRITE_INPUT;
#endif

	if (py == 0 && s->rupper < s->rlower && !data->hide_position) {
		value = options_get_string(oo, "copy-mode-position-format");
		if (*value != '\0') {
			expanded = format_expand(ft, value);
			if (*expanded != '\0') {
				screen_write_cursormove(ctx, width, 0, 0);
				format_draw(ctx, &gc, content_sx, expanded,
				    NULL, 0);
			}
			free(expanded);
		}
	}

	if (width == 0 && py == data->cy && data->cx >= sx) {
		screen_write_cursormove(ctx, sx - 1, py, 0);
		screen_write_putc(ctx, &grid_default_cell, '$');
	}

#ifdef ENABLE_IMAGES
	ctx->flags = flags;
#endif
	format_free(ft);
}

static void
window_copy_write_lines(struct window_mode_entry *wme,
    struct screen_write_ctx *ctx, u_int py, u_int ny)
{
	u_int	yy;

	for (yy = py; yy < py + ny; yy++)
		window_copy_write_line(wme, ctx, yy);
}

static void
window_copy_redraw_selection(struct window_mode_entry *wme, u_int old_y)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int				 new_y, start, end;

	new_y = data->cy;
	if (old_y <= new_y) {
		start = old_y;
		end = new_y;
	} else {
		start = new_y;
		end = old_y;
	}

	window_copy_redraw_lines(wme, start, end - start + 1);
}

#ifdef ENABLE_IMAGES
/* Refresh images when the visible range of history changes. */
static void
window_copy_update_image_refresh(struct window_copy_mode_data *data)
{
	u_int	base = screen_hsize(data->backing) - data->oy;

	if (!data->image_base_set || base != data->image_base)
		data->image_refresh = 1;
	else
		data->image_refresh = 0;
	data->image_base = base;
	data->image_base_set = 1;
}

/* Check whether visible history contains images. */
static int
window_copy_visible_has_images(struct window_copy_mode_data *data)
{
	struct grid	*gd = data->backing->grid;
	struct screen	*s = &data->screen;
	u_int		 sx = screen_size_x(s), sy = screen_size_y(s);
	u_int		 hsize = screen_hsize(data->backing);

	return (image_grid_area_has_images(gd, 0, hsize - data->oy, sx, sy));
}
#endif

static void
window_copy_redraw_lines(struct window_mode_entry *wme, u_int py, u_int ny)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	struct screen_write_ctx 	 ctx;

	if (window_copy_update_view(wme)) {
		py = 0;
		ny = screen_size_y(s);
	}
#ifdef ENABLE_IMAGES
	window_copy_update_image_refresh(data);
#endif

	if (data->line_width != 0 || window_pane_scrollbar_overlay_visible(wp))
		screen_write_start(&ctx, s);
	else
		screen_write_start_pane(&ctx, wp, NULL);
	window_copy_write_lines(wme, &ctx, py, ny);
	screen_write_cursormove(&ctx, window_copy_cursor_offset(wme, data->cx),
	    data->cy, 0);
	screen_write_stop(&ctx);

	if (data->line_width != 0)
		wp->flags |= (PANE_REDRAW|PANE_REDRAWSCROLLBAR);
	else
		window_pane_scrollbar_redraw(wp);
}

static void
window_copy_redraw_screen(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;

	window_copy_redraw_lines(wme, 0, screen_size_y(&data->screen));
}

static void
window_copy_style_changed(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;

	window_copy_update_exit_status_width(wme);
	if (data->screen.sel != NULL)
		window_copy_set_selection(wme, 0, 1);
	window_copy_redraw_screen(wme);
}

static void
window_copy_synchronize_cursor_end(struct window_mode_entry *wme, int begin,
    int no_reset)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int				 xx, yy;

	xx = data->cx;
	yy = screen_hsize(data->backing) + data->cy - data->oy;
	switch (data->selflag) {
	case SEL_WORD:
		if (no_reset)
			break;
		begin = 0;
		if (data->dy > yy || (data->dy == yy && data->dx > xx)) {
			/* Right to left selection. */
			window_copy_cursor_previous_word_pos(wme,
			    data->separators, &xx, &yy);
			begin = 1;

			/* Reset the end. */
			data->endselx = data->endselrx;
			data->endsely = data->endselry;
		} else {
			/* Left to right selection. */
			if (xx >= window_copy_find_length(wme, yy) ||
			    !window_copy_in_set(wme, xx + 1, yy, WHITESPACE)) {
				window_copy_cursor_next_word_end_pos(wme,
				    data->separators, &xx, &yy);
			}

			/* Reset the start. */
			data->selx = data->selrx;
			data->sely = data->selry;
		}
		break;
	case SEL_LINE:
		if (no_reset)
			break;
		begin = 0;
		if (data->dy > yy) {
			/* Right to left selection. */
			xx = 0;
			begin = 1;

			/* Reset the end. */
			data->endselx = data->endselrx;
			data->endsely = data->endselry;
		} else {
			/* Left to right selection. */
			if (yy < data->endselry)
				yy = data->endselry;
			xx = window_copy_find_length(wme, yy);

			/* Reset the start. */
			data->selx = data->selrx;
			data->sely = data->selry;
		}
		break;
	case SEL_CHAR:
		break;
	}
	if (begin) {
		data->selx = xx;
		data->sely = yy;
	} else {
		data->endselx = xx;
		data->endsely = yy;
	}
}

static void
window_copy_synchronize_cursor(struct window_mode_entry *wme, int no_reset)
{
	struct window_copy_mode_data	*data = wme->data;

	switch (data->cursordrag) {
	case CURSORDRAG_ENDSEL:
		window_copy_synchronize_cursor_end(wme, 0, no_reset);
		break;
	case CURSORDRAG_SEL:
		window_copy_synchronize_cursor_end(wme, 1, no_reset);
		break;
	case CURSORDRAG_NONE:
		break;
	}
}

/* Update and draw the cursor, optionally keeping its column on short lines. */
static void
window_copy_update_cursor(struct window_mode_entry *wme, u_int cx, u_int cy,
    int keep_column)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	struct screen_write_ctx		 ctx;
	u_int				 old_cx, old_cy, py, maxx;
	int				 allow_onemore;

	/*
	 * Allow column preservation and rectangle selection to extend past
	 * the end of the current line.
	 */
	if (!keep_column && !data->rectflag && cy < screen_size_y(s)) {
		allow_onemore = (data->screen.sel != NULL && data->rectflag);
		py = screen_hsize(data->backing) + cy - data->oy;
		maxx = window_copy_cursor_limit(wme, py, allow_onemore);
		if (cx > maxx)
			cx = maxx;
	}

	old_cx = data->cx; old_cy = data->cy;
	data->cx = cx; data->cy = cy;
	if (window_copy_update_view(wme)) {
		window_copy_redraw_screen(wme);
		return;
	}
	if (data->line_width != 0) {
		if (s->sel != NULL ||
		    data->lineflag != LINE_SEL_NONE ||
		    old_cy != data->cy) {
			window_copy_redraw_screen(wme);
			return;
		}
	} else {
		if (old_cy != data->cy && window_copy_cursor_line_active(wme)) {
			window_copy_redraw_lines(wme, old_cy, 1);
			window_copy_redraw_lines(wme, data->cy, 1);
			return;
		}
		if (old_cx == screen_size_x(s))
			window_copy_redraw_lines(wme, old_cy, 1);
		if (data->cx == screen_size_x(s)) {
			window_copy_redraw_lines(wme, data->cy, 1);
			return;
		}
	}
	screen_write_start_pane(&ctx, wp, NULL);
	screen_write_cursormove(&ctx, window_copy_cursor_offset(wme, data->cx),
	    data->cy, 0);
	screen_write_stop(&ctx);
}

static void
window_copy_start_selection(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;

	data->selx = data->cx;
	data->sely = screen_hsize(data->backing) + data->cy - data->oy;

	data->endselx = data->selx;
	data->endsely = data->sely;

	data->cursordrag = CURSORDRAG_ENDSEL;

	window_copy_set_selection(wme, 1, 0);
}

/*
 * Return whether x,y is inside the selection and optionally identify the
 * endpoint.
 */
static int
window_copy_mouse_in_selection(struct window_mode_entry *wme, u_int x, u_int y,
    int *on_start, int *on_end)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int				 sx = screen_size_x(&data->screen);
	u_int				 sy = screen_size_y(&data->screen);
	u_int				 hsize, screeny;
	u_int				 mx, my, sely, endsely;
	u_int				 cursorx, cursory;
	long long			 mpos, spos, epos, dstart, dend;

	if (on_start != NULL)
		*on_start = 0;
	if (on_end != NULL)
		*on_end = 0;
	if (data->screen.sel == NULL)
		return (0);

	hsize = screen_hsize(data->backing);
	screeny = hsize - data->oy;
	mx = window_copy_cursor_unoffset(wme, x);

	sely = data->sely - screeny;
	if (data->sely >= screeny &&
	    sely < sy &&
	    x >= data->line_width &&
	    mx == data->selx && y == sely) {
		if (on_start != NULL)
			*on_start = 1;
		return (1);
	}

	endsely = data->endsely - screeny;
	if (data->endsely >= screeny &&
	    endsely < sy &&
	    x >= data->line_width &&
	    mx == data->endselx && y == endsely) {
		if (on_end != NULL)
			*on_end = 1;
		return (1);
	}

	cursorx = window_copy_cursor_offset(wme, data->cx);
	cursory = data->cy;
	if (x != cursorx || y != cursory) {
		if (!screen_check_selection(&data->screen, x, y))
			return (0);
	}

	if (on_start != NULL || on_end != NULL) {
		my = screeny + y;
		mpos = (long long)my * (sx + 1) + mx;
		spos = (long long)data->sely * (sx + 1) + data->selx;
		epos = (long long)data->endsely * (sx + 1) + data->endselx;
		dstart = llabs(mpos - spos);
		dend = llabs(mpos - epos);
		if (dstart <= dend) {
			if (on_start != NULL)
				*on_start = 1;
		} else {
			if (on_end != NULL)
				*on_end = 1;
		}
	}
	return (1);
}

static int
window_copy_adjust_selection(struct window_mode_entry *wme, u_int *selx,
    u_int *sely)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	u_int 				 sx, sy, ty;
	int				 relpos;

	sx = *selx;
	sy = *sely;

	ty = screen_hsize(data->backing) - data->oy;
	if (sy < ty) {
		relpos = WINDOW_COPY_REL_POS_ABOVE;
		if (!data->rectflag)
			sx = 0;
		sy = 0;
	} else if (sy > ty + screen_size_y(s) - 1) {
		relpos = WINDOW_COPY_REL_POS_BELOW;
		if (!data->rectflag)
			sx = screen_size_x(s) - 1;
		sy = screen_size_y(s) - 1;
	} else {
		relpos = WINDOW_COPY_REL_POS_ON_SCREEN;
		sy -= ty;
	}

	*selx = sx;
	*sely = sy;
	return (relpos);
}

static int
window_copy_update_selection(struct window_mode_entry *wme, int may_redraw,
    int no_reset)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	int				 changed;

	if (s->sel == NULL && data->lineflag == LINE_SEL_NONE)
		return (0);
	changed = window_copy_set_selection(wme, may_redraw, no_reset);
	if (data->selflag == SEL_WORD && may_redraw)
		window_copy_redraw_screen(wme);
	return (changed);
}

/*
 * Update the visible selection after the view has changed. If the mouse is
 * not dragging, keep the selection endpoints anchored to the same text.
 */
static int
window_copy_update_selection_view(struct window_mode_entry *wme, int may_redraw,
    int no_reset)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int				 selx, sely, endselx, endsely;
	int				 changed;

	if (data->cursordrag != CURSORDRAG_NONE)
		return (window_copy_update_selection(wme, may_redraw, no_reset));

	selx = data->selx;
	sely = data->sely;
	endselx = data->endselx;
	endsely = data->endsely;

	changed = window_copy_update_selection(wme, may_redraw, 1);

	data->selx = selx;
	data->sely = sely;
	data->endselx = endselx;
	data->endsely = endsely;
	return (changed);
}

static int
window_copy_set_selection(struct window_mode_entry *wme, int may_redraw,
    int no_reset)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	struct options			*oo = wp->window->options;
	struct grid_cell		 gc;
	u_int				 sx, sy, cy, endsx, endsy;
	int				 startrelpos, endrelpos;
	struct format_tree		*ft;

	window_copy_synchronize_cursor(wme, no_reset);

	/* Adjust the selection. */
	sx = data->selx;
	sy = data->sely;
	startrelpos = window_copy_adjust_selection(wme, &sx, &sy);

	/* Adjust the end of selection. */
	endsx = data->endselx;
	endsy = data->endsely;
	endrelpos = window_copy_adjust_selection(wme, &endsx, &endsy);

	/* Selection is outside of the current screen */
	if (startrelpos == endrelpos &&
	    startrelpos != WINDOW_COPY_REL_POS_ON_SCREEN) {
		screen_hide_selection(s);
		return (0);
	}

	/* Set colours and selection. */
	ft = format_create_defaults(NULL, NULL, NULL, NULL, wp);
	style_apply(&gc, oo, "copy-mode-selection-style", ft);
	gc.flags |= GRID_FLAG_NOPALETTE;
	format_free(ft);
	screen_set_selection(s, sx, sy, endsx, endsy, data->rectflag,
	    data->modekeys, &gc);
	screen_set_selection_offset(s, data->line_width, data->ox);

	if (data->rectflag && may_redraw) {
		/*
		 * Can't rely on the caller to redraw the right lines for
		 * rectangle selection - find the highest line and the number
		 * of lines, and redraw just past that in both directions
		 */
		cy = data->cy;
		if (data->cursordrag == CURSORDRAG_ENDSEL) {
			if (sy < cy)
				window_copy_redraw_lines(wme, sy, cy - sy + 1);
			else
				window_copy_redraw_lines(wme, cy, sy - cy + 1);
		} else {
			if (endsy < cy) {
				window_copy_redraw_lines(wme, endsy,
				    cy - endsy + 1);
			} else {
				window_copy_redraw_lines(wme, cy,
				    endsy - cy + 1);
			}
		}
	}

	return (1);
}

/* Get the range of the current output, or the whole buffer with all. */
static int
window_copy_get_output_range(struct window_mode_entry *wme, int all,
    u_int *sx, u_int *sy, u_int *ex, u_int *ey)
{
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*gd = window_copy_source_grid(data);
	struct grid_line		*gl;
	struct grid_reader		 gr;
	u_int				 total, cursor_x, cursor_y;
	int				 found;

	if (!all) {
		window_copy_get_cursor_source(wme, &cursor_x, &cursor_y);
		grid_reader_start(&gr, gd, cursor_x, cursor_y);
		found = grid_reader_output_range(&gr, sx, sy, ex, ey);
		return (found);
	}
	total = gd->hsize + gd->sy;
	*sx = *sy = 0;
	*ey = total - 1;

	/* Match the folded view's trimmed trailing rows. */
	while (data->fold_view && *ey > 0) {
		gl = grid_get_line(gd, *ey);
		if (gl->cellused != 0 || (gl->flags & GRID_LINE_OSC133_FLAGS))
			break;
		(*ey)--;
	}
	*ex = grid_get_line(gd, *ey)->cellused;
	return (1);
}

/* Get current output. */
static void *
window_copy_get_output(struct window_mode_entry *wme, size_t *len, int all)
{
	struct window_copy_mode_data	*data = wme->data;
	struct grid			*gd = window_copy_source_grid(data);
	void				*buf;
	u_int				 sx, sy, ex, ey;

	if (!window_copy_get_output_range(wme, all, &sx, &sy, &ex, &ey)) {
		*len = 0;
		return (NULL);
	}
	buf = window_copy_get_grid_range(gd, sx, sy, ex, ey, len);
	return (buf);
}

/* Get the text from sx,sy up to ex,ey, or NULL if there is none. */
static void *
window_copy_get_grid_range(struct grid *gd, u_int sx, u_int sy,
    u_int ex, u_int ey, size_t *len)
{
	char				*buf;
	size_t				 off;
	u_int				 i, first, last;

	buf = xmalloc(1);
	off = 0;
	for (i = sy; i <= ey; i++) {
		first = 0;
		last = gd->sx;
		if (i == sy)
			first = sx;
		if (i == ey)
			last = ex;
		window_copy_copy_grid_line(gd, &buf, &off, i, first, last);
	}
	if (off != 0 && buf[off - 1] == '\n')
		off--;
	if (off == 0) {
		free(buf);
		*len = 0;
		return (NULL);
	}
	*len = off;
	return (buf);
}

static void *
window_copy_get_selection(struct window_mode_entry *wme, size_t *len)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	char				*buf;
	size_t				 off;
	u_int				 i, xx, yy, sx, sy, ex, ey, ey_last;
	u_int				 firstsx, lastex, restex, restsx, selx;
	int				 keys, wrapped;

	if (data->screen.sel == NULL && data->lineflag == LINE_SEL_NONE) {
		buf = window_copy_match_at_cursor(data);
		if (buf != NULL)
			*len = strlen(buf);
		else
			*len = 0;
		return (buf);
	}

	buf = xmalloc(1);
	off = 0;

	*buf = '\0';

	/*
	 * The selection extends from selx,sely to (adjusted) cx,cy on
	 * the base screen.
	 */

	/* Find start and end. */
	xx = data->endselx;
	yy = data->endsely;
	if (yy < data->sely || (yy == data->sely && xx < data->selx)) {
		sx = xx; sy = yy;
		ex = data->selx; ey = data->sely;
	} else {
		sx = data->selx; sy = data->sely;
		ex = xx; ey = yy;
	}

	/* Trim ex to end of line. */
	ey_last = window_copy_copy_grid_line_length(data->backing->grid, ey,
	    &wrapped);
	if (ex > ey_last)
		ex = ey_last;

	/*
	 * Deal with rectangle-copy if necessary; four situations: start of
	 * first line (firstsx), end of last line (lastex), start (restsx) and
	 * end (restex) of all other lines.
	 */
	xx = screen_size_x(s);

	/*
	 * Behave according to mode-keys. If it is emacs, copy like emacs,
	 * keeping the top-left-most character, and dropping the
	 * bottom-right-most, regardless of copy direction. If it is vi, also
	 * keep bottom-right-most character.
	 */
	keys = options_get_number(wp->window->options, "mode-keys");
	if (data->rectflag) {
		/*
		 * Need to ignore the column with the cursor in it, which for
		 * rectangular copy means knowing which side the cursor is on.
		 */
		if (data->cursordrag == CURSORDRAG_ENDSEL)
			selx = data->selx;
		else
			selx = data->endselx;
		if (selx < data->cx) {
			/* Selection start is on the left. */
			if (keys == MODEKEY_EMACS) {
				lastex = data->cx;
				restex = data->cx;
			}
			else {
				lastex = data->cx + 1;
				restex = data->cx + 1;
			}
			firstsx = selx;
			restsx = selx;
		} else {
			/* Cursor is on the left. */
			lastex = selx + 1;
			restex = selx + 1;
			firstsx = data->cx;
			restsx = data->cx;
		}
	} else {
		if (keys == MODEKEY_EMACS)
			lastex = ex;
		else
			lastex = ex + 1;
		restex = xx;
		firstsx = sx;
		restsx = 0;
	}

	/* Copy the lines. */
	for (i = sy; i <= ey; i++) {
		window_copy_copy_line(wme, &buf, &off, i,
		    (i == sy ? firstsx : restsx),
		    (i == ey ? lastex : restex));
	}

	/* Don't bother if no data. */
	if (off == 0) {
		free(buf);
		*len = 0;
		return (NULL);
	}
	 /* Remove final \n (unless at end in vi mode). */
	if (keys == MODEKEY_EMACS || lastex <= ey_last) {
		if (!wrapped || lastex != ey_last)
			off -= 1;
	}
	*len = off;
	return (buf);
}

static void
window_copy_copy_buffer(struct window_mode_entry *wme, const char *prefix,
    void *buf, size_t len, int set_paste, int set_clip)
{
	struct window_pane	*wp = wme->wp;
	struct screen_write_ctx	 ctx;
	int			 redraw = 0;

	if (set_clip &&
	    options_get_number(global_options, "set-clipboard") != 0) {
		if (window_copy_line_numbers_active(wme) &&
		    (wp->flags & PANE_REDRAW)) {
			/* Clear PANE_REDRAW so clipboard write not skipped. */
			redraw = PANE_REDRAW;
			wp->flags &= ~PANE_REDRAW;
		}
		screen_write_start_pane(&ctx, wp, NULL);
		screen_write_setselection(&ctx, "", buf, len);
		screen_write_stop(&ctx);
		wp->flags |= redraw;
		events_fire_pane("pane-set-clipboard", wp);
	}

	if (set_paste)
		paste_add(prefix, buf, len);
	else
		free(buf);
}

static void *
window_copy_pipe_run(struct window_mode_entry *wme, struct session *s,
    const char *cmd, size_t *len)
{
	void		*buf;

	buf = window_copy_get_selection(wme, len);
	window_copy_pipe_buffer(s, cmd, buf, *len);
	return (buf);
}

static void
window_copy_pipe_buffer(struct session *s, const char *cmd, void *buf,
    size_t len)
{
	struct job	*job;

	if (buf == NULL)
		return;
	if (cmd == NULL || *cmd == '\0')
		cmd = options_get_string(global_options, "copy-command");
	if (cmd != NULL && *cmd != '\0') {
		job = job_run(cmd, 0, NULL, NULL, s, NULL, NULL, NULL, NULL,
		    NULL, JOB_NOWAIT, -1, -1);
		if (job != NULL)
			bufferevent_write(job_get_event(job), buf, len);
	}
}

static void
window_copy_pipe(struct window_mode_entry *wme, struct session *s,
    const char *cmd)
{
	void	*buf;
	size_t	len;

	buf = window_copy_pipe_run(wme, s, cmd, &len);
	free (buf);
}

static void
window_copy_copy_pipe(struct window_mode_entry *wme, struct session *s,
    const char *prefix, const char *cmd, int set_paste, int set_clip)
{
	void	*buf;
	size_t	 len;

	buf = window_copy_pipe_run(wme, s, cmd, &len);
	if (buf != NULL) {
		window_copy_copy_buffer(wme, prefix, buf, len, set_paste,
		    set_clip);
	}
}

static void
window_copy_copy_selection(struct window_mode_entry *wme, const char *prefix,
    int set_paste, int set_clip)
{
	char	*buf;
	size_t	 len;

	buf = window_copy_get_selection(wme, &len);
	if (buf != NULL) {
		window_copy_copy_buffer(wme, prefix, buf, len, set_paste,
		    set_clip);
	}
}

static void
window_copy_append_selection(struct window_mode_entry *wme)
{
	struct window_pane		*wp = wme->wp;
	char				*buf, *bufname = NULL;
	struct paste_buffer		*pb;
	const char			*bufdata;
	size_t				 len, bufsize;
	struct screen_write_ctx		 ctx;

	buf = window_copy_get_selection(wme, &len);
	if (buf == NULL)
		return;

	if (options_get_number(global_options, "set-clipboard") != 0) {
		screen_write_start_pane(&ctx, wp, NULL);
		screen_write_setselection(&ctx, "", buf, len);
		screen_write_stop(&ctx);
		events_fire_pane("pane-set-clipboard", wp);
	}

	pb = paste_get_top(&bufname);
	if (pb != NULL) {
		bufdata = paste_buffer_data(pb, &bufsize);
		buf = xrealloc(buf, len + bufsize);
		memmove(buf + bufsize, buf, len);
		memcpy(buf, bufdata, bufsize);
		len += bufsize;
	}
	if (paste_set(buf, len, bufname, NULL) != 0)
		free(buf);
	free(bufname);
}

/* Get the length for copying, preserving spaces on wrapped lines. */
static u_int
window_copy_copy_grid_line_length(struct grid *gd, u_int sy,
    int *wrapped)
{
	struct grid_line		*gl = grid_get_line(gd, sy);
	u_int				 length;
	int				 line_wrapped;

	line_wrapped = 0;
	if ((gl->flags & GRID_LINE_WRAPPED) && gl->cellsize <= gd->sx)
		line_wrapped = 1;
	if (wrapped != NULL)
		*wrapped = line_wrapped;

	/* cellsize may include unused cells after a wide-character wrap. */
	if (line_wrapped)
		length = gl->cellused;
	else
		length = grid_line_length(gd, sy);
	return (length);
}

static void
window_copy_copy_line(struct window_mode_entry *wme, char **buf, size_t *off,
    u_int sy, u_int sx, u_int ex)
{
	struct window_copy_mode_data	*data = wme->data;

	window_copy_copy_grid_line(data->backing->grid, buf, off, sy, sx, ex);
}

/* Append a grid text range to the copy buffer. */
static void
window_copy_copy_grid_line(struct grid *gd, char **buf, size_t *off, u_int sy,
    u_int sx, u_int ex)
{
	struct grid_cell		 gc;
	struct utf8_data		 ud;
	u_int				 i, xx;
	const char			*s;
	int				 wrapped;

	if (sx > ex)
		return;

	xx = window_copy_copy_grid_line_length(gd, sy, &wrapped);
	if (ex > xx)
		ex = xx;
	if (sx > xx)
		sx = xx;

	if (sx < ex) {
		for (i = sx; i < ex; i++) {
			grid_get_cell(gd, i, sy, &gc);
			if (gc.flags & GRID_FLAG_PADDING)
				continue;
			if (gc.flags & GRID_FLAG_TAB)
				utf8_set(&ud, '\t');
			else
				utf8_copy(&ud, &gc.data);
			if (ud.size == 1 && (gc.attr & GRID_ATTR_CHARSET)) {
				s = tty_acs_get(NULL, ud.data[0]);
				if (s != NULL && strlen(s) <= sizeof ud.data) {
					ud.size = strlen(s);
					memcpy(ud.data, s, ud.size);
				}
			}

			*buf = xrealloc(*buf, (*off) + ud.size);
			memcpy(*buf + *off, ud.data, ud.size);
			*off += ud.size;
		}
	}

	/* Only add a newline if the line wasn't wrapped. */
	if (!wrapped || ex != xx) {
		*buf = xrealloc(*buf, (*off) + 1);
		(*buf)[(*off)++] = '\n';
	}
}

static void
window_copy_clear_selection(struct window_mode_entry *wme)
{
	struct window_copy_mode_data   *data = wme->data;
	u_int				px, py;

	screen_clear_selection(&data->screen);

	data->cursordrag = CURSORDRAG_NONE;
	data->lineflag = LINE_SEL_NONE;
	data->selflag = SEL_CHAR;

	py = screen_hsize(data->backing) + data->cy - data->oy;
	px = window_copy_cursor_limit(wme, py, data->rectflag);
	if (data->cx > px)
		window_copy_update_cursor(wme, px, data->cy, 0);
}

static int
window_copy_in_set(struct window_mode_entry *wme, u_int px, u_int py,
    const char *set)
{
	struct window_copy_mode_data	*data = wme->data;

	return (grid_in_set(data->backing->grid, px, py, set));
}

static u_int
window_copy_find_length(struct window_mode_entry *wme, u_int py)
{
	struct window_copy_mode_data	*data = wme->data;

	return (grid_line_length(data->backing->grid, py));
}

static u_int
window_copy_cursor_limit(struct window_mode_entry *wme, u_int py,
    int allow_onemore)
{
	struct window_copy_mode_data	*data = wme->data;
	struct options			*oo = wme->wp->window->options;

	if (allow_onemore ||
	    options_get_number(oo, "mode-keys") != MODEKEY_VI)
		return (window_copy_find_length(wme, py));
	return (grid_line_limit(data->backing->grid, py));
}

static void
window_copy_cursor_start_of_line(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, oldy, hsize;

	px = data->cx;
	hsize = screen_hsize(back_s);
	py = hsize + data->cy - data->oy;
	oldy = data->cy;

	grid_reader_start(&gr, back_s->grid, px, py);
	grid_reader_cursor_start_of_line(&gr, 1);
	grid_reader_get_cursor(&gr, &px, &py);
	window_copy_acquire_cursor_up(wme, hsize, data->oy, oldy, px, py);
}

static void
window_copy_cursor_back_to_indentation(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, oldy, hsize;

	px = data->cx;
	hsize = screen_hsize(back_s);
	py = hsize + data->cy - data->oy;
	oldy = data->cy;

	grid_reader_start(&gr, back_s->grid, px, py);
	grid_reader_cursor_back_to_indentation(&gr);
	grid_reader_get_cursor(&gr, &px, &py);
	window_copy_acquire_cursor_up(wme, hsize, data->oy, oldy, px, py);
}

static void
window_copy_cursor_end_of_line(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, oldy, hsize;

	px = data->cx;
	hsize = screen_hsize(back_s);
	py =  hsize + data->cy - data->oy;
	oldy = data->cy;

	grid_reader_start(&gr, back_s->grid, px, py);
	if (data->screen.sel != NULL && data->rectflag)
		grid_reader_cursor_end_of_line(&gr, 1, 1);
	else
		grid_reader_cursor_end_of_line(&gr, 1, 0);
	grid_reader_get_cursor(&gr, &px, &py);
	if (data->screen.sel == NULL || !data->rectflag)
		px = window_copy_cursor_limit(wme, py, 0);
	window_copy_acquire_cursor_down(wme, hsize, screen_size_y(back_s),
	    data->oy, oldy, px, py, 0);
}

static void
window_copy_other_end(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	u_int				 selx, sely, cy, yy, hsize;

	if (s->sel == NULL && data->lineflag == LINE_SEL_NONE)
		return;

	if (data->lineflag == LINE_SEL_LEFT_RIGHT)
		data->lineflag = LINE_SEL_RIGHT_LEFT;
	else if (data->lineflag == LINE_SEL_RIGHT_LEFT)
		data->lineflag = LINE_SEL_LEFT_RIGHT;

	switch (data->cursordrag) {
		case CURSORDRAG_NONE:
		case CURSORDRAG_SEL:
			data->cursordrag = CURSORDRAG_ENDSEL;
			break;
		case CURSORDRAG_ENDSEL:
			data->cursordrag = CURSORDRAG_SEL;
			break;
	}

	selx = data->endselx;
	sely = data->endsely;
	if (data->cursordrag == CURSORDRAG_SEL) {
		selx = data->selx;
		sely = data->sely;
	}

	cy = data->cy;
	yy = screen_hsize(data->backing) + data->cy - data->oy;

	data->cx = selx;

	hsize = screen_hsize(data->backing);
	if (sely < hsize - data->oy) { /* above */
		data->oy = hsize - sely;
		data->cy = 0;
	} else if (sely > hsize - data->oy + screen_size_y(s)) { /* below */
		data->oy = hsize - sely + screen_size_y(s) - 1;
		data->cy = screen_size_y(s) - 1;
	} else
		data->cy = cy + sely - yy;
	yy = screen_hsize(data->backing) + data->cy - data->oy;
	hsize = window_copy_cursor_limit(wme, yy, data->rectflag);
	if (!data->keepflag && data->cx > hsize)
		data->cx = hsize;

	window_copy_update_selection(wme, 1, 1);
	window_copy_redraw_screen(wme);
}

static void
window_copy_cursor_left(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, oldy, hsize;

	px = data->cx;
	hsize = screen_hsize(back_s);
	py = hsize + data->cy - data->oy;
	oldy = data->cy;

	grid_reader_start(&gr, back_s->grid, px, py);
	grid_reader_cursor_left(&gr, 1);
	grid_reader_get_cursor(&gr, &px, &py);
	window_copy_acquire_cursor_up(wme, hsize, data->oy, oldy, px, py);
}

static void
window_copy_cursor_right(struct window_mode_entry *wme, int all)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	struct options			*oo = wp->window->options;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, oldy, hsize;
	int				 onemore;

	px = data->cx;
	hsize = screen_hsize(back_s);
	py = hsize + data->cy - data->oy;
	oldy = data->cy;
	onemore = (options_get_number(oo, "mode-keys") != MODEKEY_VI);

	grid_reader_start(&gr, back_s->grid, px, py);
	grid_reader_cursor_right(&gr, 1, all, onemore);
	grid_reader_get_cursor(&gr, &px, &py);
	window_copy_acquire_cursor_down(wme, hsize, screen_size_y(back_s),
	    data->oy, oldy, px, py, 0);
}

static void
window_copy_cursor_up(struct window_mode_entry *wme, int scroll_only)
{
	struct window_copy_mode_data	*data = wme->data;
	struct options			*oo = wme->wp->window->options;
	struct screen			*s = &data->screen;
	u_int				 ox, oy, px, py;
	int				 norectsel;

	norectsel = data->screen.sel == NULL || !data->rectflag;
	oy = screen_hsize(data->backing) + data->cy - data->oy;
	ox = window_copy_cursor_limit(wme, oy, 0);
	if (norectsel && (data->keepflag || data->cx != ox)) {
		data->lastcx = data->cx;
		data->lastsx = ox;
	}

	if (data->lineflag == LINE_SEL_LEFT_RIGHT && oy == data->sely)
		window_copy_other_end(wme);

	/* In vi mode, keep cursor on the same line unless dragging. */
	if (scroll_only && data->cursordrag == CURSORDRAG_NONE &&
	    options_get_number(oo, "mode-keys") == MODEKEY_VI) {
		if (data->cy < screen_size_y(s) - 1) {
			window_copy_update_cursor(wme, data->cx, data->cy + 1,
			    data->keepflag);
		}
	}

	if (scroll_only || data->cy == 0) {
		if (norectsel)
			data->cx = data->lastcx;
		window_copy_scroll_down(wme, 1);
		if (scroll_only) {
			if (data->cy == screen_size_y(s) - 1)
				window_copy_redraw_lines(wme, data->cy, 1);
			else
				window_copy_redraw_lines(wme, data->cy, 2);
		}
	} else {
		if (norectsel) {
			window_copy_update_cursor(wme, data->lastcx,
			    data->cy - 1, data->keepflag);
		} else
			window_copy_update_cursor(wme, data->cx, data->cy - 1, 0);
		if (window_copy_update_selection(wme, 1, 0)) {
			if (data->cy == screen_size_y(s) - 1)
				window_copy_redraw_lines(wme, data->cy, 1);
			else
				window_copy_redraw_lines(wme, data->cy, 2);
		}
	}

	if (norectsel) {
		py = screen_hsize(data->backing) + data->cy - data->oy;
		px = window_copy_cursor_limit(wme, py, 0);
		if (window_copy_follow_end_of_line(wme, px)) {
			window_copy_update_cursor(wme, px, data->cy, 0);
			if (window_copy_update_selection(wme, 1, 0))
				window_copy_redraw_lines(wme, data->cy, 1);
		}
	}

	if (data->lineflag == LINE_SEL_LEFT_RIGHT)
	{
		py = screen_hsize(data->backing) + data->cy - data->oy;
		if (data->rectflag)
			px = screen_size_x(data->backing);
		else
			px = window_copy_find_length(wme, py);
		window_copy_update_cursor(wme, px, data->cy, 0);
		if (window_copy_update_selection(wme, 1, 0))
			window_copy_redraw_lines(wme, data->cy, 1);
	}
	else if (data->lineflag == LINE_SEL_RIGHT_LEFT)
	{
		window_copy_update_cursor(wme, 0, data->cy, 0);
		if (window_copy_update_selection(wme, 1, 0))
			window_copy_redraw_lines(wme, data->cy, 1);
	}
}

static void
window_copy_cursor_down(struct window_mode_entry *wme, int scroll_only)
{
	struct window_copy_mode_data	*data = wme->data;
	struct options			*oo = wme->wp->window->options;
	struct screen			*s = &data->screen;
	u_int				 ox, oy, px, py;
	int				 norectsel;

	norectsel = data->screen.sel == NULL || !data->rectflag;
	oy = screen_hsize(data->backing) + data->cy - data->oy;
	ox = window_copy_cursor_limit(wme, oy, 0);
	if (norectsel && (data->keepflag || data->cx != ox)) {
		data->lastcx = data->cx;
		data->lastsx = ox;
	}

	if (data->lineflag == LINE_SEL_RIGHT_LEFT && oy == data->endsely)
		window_copy_other_end(wme);

	/* In vi mode, keep cursor on the same line unless dragging. */
	if (scroll_only && data->cursordrag == CURSORDRAG_NONE &&
	    options_get_number(oo, "mode-keys") == MODEKEY_VI) {
		if (data->cy > 0) {
			window_copy_update_cursor(wme, data->cx, data->cy - 1,
			    data->keepflag);
		}
	}

	if (scroll_only || data->cy == screen_size_y(s) - 1) {
		if (norectsel)
			data->cx = data->lastcx;
		window_copy_scroll_up(wme, 1);
		if (scroll_only && data->cy > 0)
			window_copy_redraw_lines(wme, data->cy - 1, 2);
	} else {
		if (norectsel) {
			window_copy_update_cursor(wme, data->lastcx,
			    data->cy + 1, data->keepflag);
		} else
			window_copy_update_cursor(wme, data->cx, data->cy + 1, 0);
		if (window_copy_update_selection(wme, 1, 0))
			window_copy_redraw_lines(wme, data->cy - 1, 2);
	}

	if (norectsel) {
		py = screen_hsize(data->backing) + data->cy - data->oy;
		px = window_copy_cursor_limit(wme, py, 0);
		if (window_copy_follow_end_of_line(wme, px)) {
			window_copy_update_cursor(wme, px, data->cy, 0);
			if (window_copy_update_selection(wme, 1, 0))
				window_copy_redraw_lines(wme, data->cy, 1);
		}
	}

	if (data->lineflag == LINE_SEL_LEFT_RIGHT)
	{
		py = screen_hsize(data->backing) + data->cy - data->oy;
		if (data->rectflag)
			px = screen_size_x(data->backing);
		else
			px = window_copy_find_length(wme, py);
		window_copy_update_cursor(wme, px, data->cy, 0);
		if (window_copy_update_selection(wme, 1, 0))
			window_copy_redraw_lines(wme, data->cy, 1);
	}
	else if (data->lineflag == LINE_SEL_RIGHT_LEFT)
	{
		window_copy_update_cursor(wme, 0, data->cy, 0);
		if (window_copy_update_selection(wme, 1, 0))
			window_copy_redraw_lines(wme, data->cy, 1);
	}
}

static void
window_copy_cursor_jump(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, oldy, hsize;

	px = data->cx + 1;
	hsize = screen_hsize(back_s);
	py = hsize + data->cy - data->oy;
	oldy = data->cy;

	grid_reader_start(&gr, back_s->grid, px, py);
	if (grid_reader_cursor_jump(&gr, data->jumpchar)) {
		grid_reader_get_cursor(&gr, &px, &py);
		window_copy_acquire_cursor_down(wme, hsize,
		    screen_size_y(back_s), data->oy, oldy, px, py, 0);
	}
}

static void
window_copy_cursor_jump_back(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, oldy, hsize;

	px = data->cx;
	hsize = screen_hsize(back_s);
	py = hsize + data->cy - data->oy;
	oldy = data->cy;

	grid_reader_start(&gr, back_s->grid, px, py);
	grid_reader_cursor_left(&gr, 0);
	if (grid_reader_cursor_jump_back(&gr, data->jumpchar)) {
		grid_reader_get_cursor(&gr, &px, &py);
		window_copy_acquire_cursor_up(wme, hsize, data->oy, oldy, px,
		    py);
	}
}

static void
window_copy_cursor_jump_to(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, oldy, hsize;

	px = data->cx + 2;
	hsize = screen_hsize(back_s);
	py = hsize + data->cy - data->oy;
	oldy = data->cy;

	grid_reader_start(&gr, back_s->grid, px, py);
	if (grid_reader_cursor_jump(&gr, data->jumpchar)) {
		grid_reader_cursor_left(&gr, 1);
		grid_reader_get_cursor(&gr, &px, &py);
		window_copy_acquire_cursor_down(wme, hsize,
		    screen_size_y(back_s), data->oy, oldy, px, py, 0);
	}
}

static void
window_copy_cursor_jump_to_back(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	struct options			*oo = wme->wp->window->options;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, oldy, hsize;
	int				 onemore;

	px = data->cx;
	hsize = screen_hsize(back_s);
	py = hsize + data->cy - data->oy;
	oldy = data->cy;
	onemore = (options_get_number(oo, "mode-keys") != MODEKEY_VI);

	grid_reader_start(&gr, back_s->grid, px, py);
	grid_reader_cursor_left(&gr, 0);
	grid_reader_cursor_left(&gr, 0);
	if (grid_reader_cursor_jump_back(&gr, data->jumpchar)) {
		grid_reader_cursor_right(&gr, 1, 0, onemore);
		grid_reader_get_cursor(&gr, &px, &py);
		window_copy_acquire_cursor_up(wme, hsize, data->oy, oldy, px,
		    py);
	}
}

static void
window_copy_cursor_next_word(struct window_mode_entry *wme,
    const char *separators)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, oldy, hsize;

	px = data->cx;
	hsize = screen_hsize(back_s);
	py =  hsize + data->cy - data->oy;
	oldy = data->cy;

	grid_reader_start(&gr, back_s->grid, px, py);
	grid_reader_cursor_next_word(&gr, separators);
	grid_reader_get_cursor(&gr, &px, &py);
	window_copy_acquire_cursor_down(wme, hsize, screen_size_y(back_s),
	    data->oy, oldy, px, py, 0);
}

/* Compute the next place where a word ends. */
static void
window_copy_cursor_next_word_end_pos(struct window_mode_entry *wme,
    const char *separators, u_int *ppx, u_int *ppy)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	struct options			*oo = wp->window->options;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, hsize;

	px = data->cx;
	hsize = screen_hsize(back_s);
	py =  hsize + data->cy - data->oy;

	grid_reader_start(&gr, back_s->grid, px, py);
	if (options_get_number(oo, "mode-keys") == MODEKEY_VI) {
		if (!grid_reader_in_set(&gr, WHITESPACE))
			grid_reader_cursor_right(&gr, 0, 0, 0);
		grid_reader_cursor_next_word_end(&gr, separators);
		grid_reader_cursor_left(&gr, 1);
	} else
		grid_reader_cursor_next_word_end(&gr, separators);
	grid_reader_get_cursor(&gr, &px, &py);
	*ppx = px;
	*ppy = py;
}

/* Move to the next place where a word ends. */
static void
window_copy_cursor_next_word_end(struct window_mode_entry *wme,
    const char *separators, int no_reset)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	struct options			*oo = wp->window->options;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, oldy, hsize;

	px = data->cx;
	hsize = screen_hsize(back_s);
	py =  hsize + data->cy - data->oy;
	oldy = data->cy;

	grid_reader_start(&gr, back_s->grid, px, py);
	if (options_get_number(oo, "mode-keys") == MODEKEY_VI) {
		if (!grid_reader_in_set(&gr, WHITESPACE))
			grid_reader_cursor_right(&gr, 0, 0, 0);
		grid_reader_cursor_next_word_end(&gr, separators);
		grid_reader_cursor_left(&gr, 1);
	} else
		grid_reader_cursor_next_word_end(&gr, separators);
	grid_reader_get_cursor(&gr, &px, &py);
	window_copy_acquire_cursor_down(wme, hsize, screen_size_y(back_s),
	    data->oy, oldy, px, py, no_reset);
}

/* Compute the previous place where a word begins. */
static void
window_copy_cursor_previous_word_pos(struct window_mode_entry *wme,
    const char *separators, u_int *ppx, u_int *ppy)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, hsize;

	px = data->cx;
	hsize = screen_hsize(back_s);
	py = hsize + data->cy - data->oy;

	grid_reader_start(&gr, back_s->grid, px, py);
	grid_reader_cursor_previous_word(&gr, separators, 0, 1);
	grid_reader_get_cursor(&gr, &px, &py);
	*ppx = px;
	*ppy = py;
}

/* Move to the previous place where a word begins. */
static void
window_copy_cursor_previous_word(struct window_mode_entry *wme,
    const char *separators, int already)
{
	struct window_copy_mode_data	*data = wme->data;
	struct window			*w = wme->wp->window;
	struct screen			*back_s = data->backing;
	struct grid_reader		 gr;
	u_int				 px, py, oldy, hsize;
	int				 stop_at_eol;

	if (options_get_number(w->options, "mode-keys") == MODEKEY_EMACS)
		stop_at_eol = 1;
	else
		stop_at_eol = 0;

	px = data->cx;
	hsize = screen_hsize(back_s);
	py = hsize + data->cy - data->oy;
	oldy = data->cy;

	grid_reader_start(&gr, back_s->grid, px, py);
	grid_reader_cursor_previous_word(&gr, separators, already, stop_at_eol);
	grid_reader_get_cursor(&gr, &px, &py);
	window_copy_acquire_cursor_up(wme, hsize, data->oy, oldy, px, py);
}

static void
window_copy_cursor_prompt(struct window_mode_entry *wme, int direction,
    int start_output)
{
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = data->backing;
	struct grid			*gd = s->grid;
	u_int				 end_line;
	u_int				 line = gd->hsize - data->oy + data->cy;
	int				 add, line_flag;

	if (start_output)
		line_flag = GRID_LINE_START_OUTPUT;
	else
		line_flag = GRID_LINE_START_PROMPT;

	if (direction == 0) { /* up */
		add = -1;
		end_line = 0;
	} else { /* down */
		add = 1;
		end_line = gd->hsize + gd->sy - 1;
	}

	if (line == end_line)
		return;
	for (;;) {
		if (line == end_line)
			return;
		line += add;

		if (grid_get_line(gd, line)->flags & line_flag)
			break;
	}

	window_copy_scroll_to(wme, 0, line, 0);
}

static void
window_copy_scroll_up(struct window_mode_entry *wme, u_int ny)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	struct screen_write_ctx		 ctx;

	if (data->oy < ny)
		ny = data->oy;
	if (ny == 0)
		return;
	data->oy -= ny;
	window_pane_scrollbar_show(wp, 1);

	if (data->searchmark != NULL && !data->timeout)
		window_copy_search_marks(wme, NULL, data->searchregex, 1);
	window_copy_update_selection_view(wme, 0, 0);
	if (window_copy_update_view(wme) || window_copy_cursor_line_active(wme)) {
		window_copy_redraw_screen(wme);
		return;
	}
#ifdef ENABLE_IMAGES
	if (window_copy_visible_has_images(data)) {
		window_copy_redraw_screen(wme);
		return;
	}
	window_copy_update_image_refresh(data);
#endif
	if (data->line_width != 0) {
		if (!window_copy_line_number_is_absolute(wme)) {
			window_copy_redraw_screen(wme);
			return;
		}
		screen_write_start(&ctx, &data->screen);
		screen_write_cursormove(&ctx, 0, 0, 0);
		screen_write_deleteline(&ctx, ny, 8);
		window_copy_write_lines(wme, &ctx, screen_size_y(s) - ny, ny);
		window_copy_write_line(wme, &ctx, 0);
		if (screen_size_y(s) > 1)
			window_copy_write_line(wme, &ctx, 1);
		if (screen_size_y(s) > 3)
			window_copy_write_line(wme, &ctx, screen_size_y(s) - 2);
		if (s->sel != NULL && screen_size_y(s) > ny)
			window_copy_write_line(wme, &ctx, screen_size_y(s) - ny - 1);
		screen_write_cursormove(&ctx,
		    window_copy_cursor_offset(wme, data->cx),
		    data->cy, 0);
		screen_write_stop(&ctx);
		wp->flags |= (PANE_REDRAW|PANE_REDRAWSCROLLBAR);
		return;
	}

	if (window_pane_scrollbar_overlay_visible(wp))
		screen_write_start(&ctx, &data->screen);
	else
		screen_write_start_pane(&ctx, wp, NULL);
	screen_write_cursormove(&ctx, 0, 0, 0);
	screen_write_deleteline(&ctx, ny, 8);
	window_copy_write_lines(wme, &ctx, screen_size_y(s) - ny, ny);
	window_copy_write_line(wme, &ctx, 0);
	if (screen_size_y(s) > 1)
		window_copy_write_line(wme, &ctx, 1);
	if (screen_size_y(s) > 3)
		window_copy_write_line(wme, &ctx, screen_size_y(s) - 2);
	if (s->sel != NULL && screen_size_y(s) > ny)
		window_copy_write_line(wme, &ctx, screen_size_y(s) - ny - 1);
	screen_write_cursormove(&ctx,
	    window_copy_cursor_offset(wme, data->cx), data->cy, 0);
	screen_write_stop(&ctx);
	window_pane_scrollbar_redraw(wp);
}

static void
window_copy_scroll_down(struct window_mode_entry *wme, u_int ny)
{
	struct window_pane		*wp = wme->wp;
	struct window_copy_mode_data	*data = wme->data;
	struct screen			*s = &data->screen;
	struct screen_write_ctx		 ctx;

	if (ny > screen_hsize(data->backing))
		return;

	if (data->oy > screen_hsize(data->backing) - ny)
		ny = screen_hsize(data->backing) - data->oy;
	if (ny == 0)
		return;
	data->oy += ny;
	window_pane_scrollbar_show(wp, 1);

	if (data->searchmark != NULL && !data->timeout)
		window_copy_search_marks(wme, NULL, data->searchregex, 1);
	window_copy_update_selection_view(wme, 0, 0);
	if (window_copy_update_view(wme) || window_copy_cursor_line_active(wme)) {
		window_copy_redraw_screen(wme);
		return;
	}
#ifdef ENABLE_IMAGES
	if (window_copy_visible_has_images(data)) {
		window_copy_redraw_screen(wme);
		return;
	}
	window_copy_update_image_refresh(data);
#endif
	if (data->line_width != 0) {
		if (!window_copy_line_number_is_absolute(wme)) {
			window_copy_redraw_screen(wme);
			return;
		}
		screen_write_start(&ctx, &data->screen);
		screen_write_cursormove(&ctx, 0, 0, 0);
		screen_write_insertline(&ctx, ny, 8);
		window_copy_write_lines(wme, &ctx, 0, ny);
		if (s->sel != NULL && screen_size_y(s) > ny)
			window_copy_write_line(wme, &ctx, ny);
		else if (ny == 1)
			window_copy_write_line(wme, &ctx, 1);
		screen_write_cursormove(&ctx,
		    window_copy_cursor_offset(wme, data->cx),
		    data->cy, 0);
		screen_write_stop(&ctx);
		wp->flags |= (PANE_REDRAW|PANE_REDRAWSCROLLBAR);
		return;
	}

	if (window_pane_scrollbar_overlay_visible(wp))
		screen_write_start(&ctx, &data->screen);
	else
		screen_write_start_pane(&ctx, wp, NULL);
	screen_write_cursormove(&ctx, 0, 0, 0);
	screen_write_insertline(&ctx, ny, 8);
	window_copy_write_lines(wme, &ctx, 0, ny);
	if (s->sel != NULL && screen_size_y(s) > ny)
		window_copy_write_line(wme, &ctx, ny);
	else if (ny == 1) /* nuke position */
		window_copy_write_line(wme, &ctx, 1);
	screen_write_cursormove(&ctx, window_copy_cursor_offset(wme, data->cx),
	    data->cy, 0);
	screen_write_stop(&ctx);
	window_pane_scrollbar_redraw(wp);
}

static void
window_copy_keep_column_set(struct window_mode_entry *wme, int keepflag)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int				 py;

	if (data->keepflag == keepflag)
		return;
	data->keepflag = keepflag;

	data->lastcx = data->cx;
	py = screen_hsize(data->backing) + data->cy - data->oy;
	data->lastsx = window_copy_cursor_limit(wme, py, 0);
}

static void
window_copy_rectangle_set(struct window_mode_entry *wme, int rectflag)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int				 px, py;

	data->rectflag = rectflag;

	py = screen_hsize(data->backing) + data->cy - data->oy;
	px = window_copy_cursor_limit(wme, py, data->rectflag);
	if (data->cx > px)
		window_copy_update_cursor(wme, px, data->cy, 0);

	window_copy_update_selection(wme, 1, 0);
	window_copy_redraw_screen(wme);
}

static void
window_copy_move_mouse(struct mouse_event *m)
{
	struct window_pane		*wp;
	struct window_mode_entry	*wme;
	u_int				 x, y;

	wp = cmd_mouse_pane(m, NULL, NULL);
	if (wp == NULL)
		return;
	wme = TAILQ_FIRST(&wp->modes);
	if (wme == NULL)
		return;
	if (wme->mode != &window_copy_mode && wme->mode != &window_view_mode)
		return;

	if (cmd_mouse_at(wp, m, &x, &y, 0) != 0)
		return;

	x = window_copy_cursor_unoffset(wme, x);
	window_copy_update_cursor(wme, x, y, 0);
}

void
window_copy_start_drag(struct client *c, struct mouse_event *m)
{
	struct window_pane		*wp;
	struct window_mode_entry	*wme;
	struct window_copy_mode_data	*data;
	u_int				 x, y, yg;
	int				 inside_selection, on_start, on_end;

	if (c == NULL)
		return;

	wp = cmd_mouse_pane(m, NULL, NULL);
	if (wp == NULL)
		return;
	wme = TAILQ_FIRST(&wp->modes);
	if (wme == NULL)
		return;
	if (wme->mode != &window_copy_mode && wme->mode != &window_view_mode)
		return;

	if (cmd_mouse_at(wp, m, &x, &y, 1) != 0)
		return;

	c->tty.mouse_drag_update = window_copy_drag_update;
	c->tty.mouse_drag_release = window_copy_drag_release;

	data = wme->data;
	inside_selection = window_copy_mouse_in_selection(wme, x, y,
	    &on_start, &on_end);
	x = window_copy_cursor_unoffset(wme, x);
	yg = screen_hsize(data->backing) + y - data->oy;

	/* Keep word or line selection when dragging from its original range. */
	if (data->selflag == SEL_CHAR ||
	    !inside_selection ||
	    x < data->selrx ||
	    x > data->endselrx ||
	    yg != data->selry) {
		data->lineflag = LINE_SEL_NONE;
		data->selflag = SEL_CHAR;
	} else if (data->cursordrag == CURSORDRAG_NONE)
		data->cursordrag = CURSORDRAG_ENDSEL;

	switch (data->selflag) {
	case SEL_WORD:
		if (data->separators != NULL) {
			window_copy_update_cursor(wme, x, y, 0);
			window_copy_cursor_previous_word_pos(wme,
			    data->separators, &x, &y);
			y -= screen_hsize(data->backing) - data->oy;
		}
		window_copy_update_cursor(wme, x, y, 0);
		break;
	case SEL_LINE:
		window_copy_update_cursor(wme, 0, y, 0);
		break;
	case SEL_CHAR:
		window_copy_update_cursor(wme, x, y, 0);
		if (!inside_selection)
			window_copy_start_selection(wme);
		else {
			if (on_start)
				data->cursordrag = CURSORDRAG_SEL;
			else if (on_end)
				data->cursordrag = CURSORDRAG_ENDSEL;
			window_copy_update_selection(wme, 1, 0);
		}
		break;
	}

	window_copy_redraw_screen(wme);
	window_copy_drag_update(c, m);
}

static void
window_copy_drag_update(struct client *c, struct mouse_event *m)
{
	struct window_pane		*wp;
	struct window_mode_entry	*wme;
	struct window_copy_mode_data	*data;
	u_int				 x, y, old_cx, old_cy;
	struct timeval			 tv = {
		.tv_usec = WINDOW_COPY_DRAG_REPEAT_TIME
	};

	if (c == NULL)
		return;

	wp = cmd_mouse_pane(m, NULL, NULL);
	if (wp == NULL)
		return;
	wme = TAILQ_FIRST(&wp->modes);
	if (wme == NULL)
		return;
	if (wme->mode != &window_copy_mode && wme->mode != &window_view_mode)
		return;

	data = wme->data;
	if (cmd_mouse_at(wp, m, &x, &y, 0) != 0) {
		evtimer_del(&data->dragtimer);
		return;
	}
	x = window_copy_cursor_unoffset(wme, x);
	old_cx = data->cx;
	old_cy = data->cy;

	window_copy_update_cursor(wme, x, y, 0);
	if (window_copy_update_selection(wme, 1, 0))
		window_copy_redraw_selection(wme, old_cy);

	if (old_cy == data->cy &&
	    old_cx != data->cx &&
	    (y == 0 || y == screen_size_y(&data->screen) - 1))
		return;
	evtimer_del(&data->dragtimer);
	if (old_cy != data->cy || old_cx == data->cx) {
		if (y == 0) {
			evtimer_add(&data->dragtimer, &tv);
			window_copy_cursor_up(wme, 1);
		} else if (y == screen_size_y(&data->screen) - 1) {
			evtimer_add(&data->dragtimer, &tv);
			window_copy_cursor_down(wme, 1);
		}
	}
}

static void
window_copy_drag_release(struct client *c, struct mouse_event *m)
{
	struct window_pane		*wp;
	struct window_mode_entry	*wme;
	struct window_copy_mode_data	*data;

	if (c == NULL)
		return;

	wp = cmd_mouse_pane(m, NULL, NULL);
	if (wp == NULL)
		return;
	wme = TAILQ_FIRST(&wp->modes);
	if (wme == NULL)
		return;
	if (wme->mode != &window_copy_mode && wme->mode != &window_view_mode)
		return;

	data = wme->data;
	if (window_copy_line_numbers_active(wme))
		window_copy_drag_update(c, m);
	data->cursordrag = CURSORDRAG_NONE;
	evtimer_del(&data->dragtimer);
}

static void
window_copy_jump_to_mark(struct window_mode_entry *wme)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int				 tmx, tmy, mx, my;

	mx = data->mx;
	my = data->my;
	tmx = data->cx;
	tmy = screen_hsize(data->backing) + data->cy - data->oy;
	data->mx = tmx;
	data->my = tmy;
	data->showmark = 1;
	window_copy_scroll_to(wme, mx, my, 0);
}

/* Scroll up if the cursor went off the visible screen. */
static void
window_copy_acquire_cursor_up(struct window_mode_entry *wme, u_int hsize,
    u_int oy, u_int oldy, u_int px, u_int py)
{
	struct window_copy_mode_data	*data = wme->data;
	u_int	cy, yy, ny, nd;

	yy = hsize - oy;
	if (py < yy) {
		ny = yy - py;
		cy = 0;
		nd = oldy + ny + 1;
		if (nd > screen_size_y(&data->screen))
			nd = screen_size_y(&data->screen);
	} else {
		ny = 0;
		cy = py - yy;
		nd = oldy - cy + 1;
	}
	while (ny > 0) {
		window_copy_cursor_up(wme, 1);
		ny--;
	}
	window_copy_update_cursor(wme, px, cy, 0);
	if (window_copy_update_selection(wme, 1, 0))
		window_copy_redraw_lines(wme, cy, nd);
}

/* Scroll down if the cursor went off the visible screen. */
static void
window_copy_acquire_cursor_down(struct window_mode_entry *wme, u_int hsize,
    u_int sy, u_int oy, u_int oldy, u_int px, u_int py, int no_reset)
{
	u_int	cy, yy, ny, nd;

	cy = py - hsize + oy;
	yy = sy - 1;
	if (cy > yy) {
		ny = cy - yy;
		oldy = oldy > ny ? oldy - ny : 0;
		nd = sy - oldy;
	} else {
		ny = 0;
		nd = cy - oldy + 1;
	}
	while (ny > 0) {
	  window_copy_cursor_down(wme, 1);
	  ny--;
	}
	if (cy > yy)
		window_copy_update_cursor(wme, px, yy, 0);
	else
		window_copy_update_cursor(wme, px, cy, 0);
	if (window_copy_update_selection(wme, 1, no_reset))
		window_copy_redraw_lines(wme, oldy, nd);
}
