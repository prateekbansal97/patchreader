#ifndef PR_RENDER_H
#define PR_RENDER_H

#include <stdbool.h>
#include <stddef.h>

#include "model.h"
#include "util.h"

 /* Text the mouse has selected in one panel (0 = left or the only one, 1 =
  * right). Positions are a screen row of the layout (a view row) and a text
  * column; the anchor is where the drag began, the cursor where it is now. */
typedef struct {
    bool active;
    int panel;
    size_t av, ac; /* anchor: view row, text column */
    size_t cv, cc; /* cursor */
} Selection;

/* Where the text panels sit on a screen `cols` wide. */
typedef struct {
    size_t x, w; /* first column (0-based) and width */
} Panel;

typedef struct {
    size_t n;        /* number of panels: 0 when the screen is too narrow for text */
    Panel p[2];
    size_t gx, gw;   /* the line numbers */
} Layout;

typedef struct {
    const Model *model;
    size_t file_idx;   /* 0-based index of the file shown */
    size_t file_count;
    size_t top;        /* first visible model row */
    size_t left;       /* first visible content column */
    int rows, cols;    /* screen size in character cells */
    bool truecolor;    /* 24-bit colors, otherwise the 256-color palette */
    bool mono;         /* no colors at all: signs, bold and reverse video only */

    const Patch *patch; /* needed for the file list */
    bool picker;        /* show the file list instead of the diff */
    size_t pick;        /* selected entry */
    size_t pick_top;    /* first visible entry */
    bool help;          /* show the help page instead of the diff */
    const char *query;  /* active search, highlighted in the rows (may be NULL) */
    size_t query_len;
    bool typing;        /* the bottom bar shows the query being typed */
    bool typing_all;    /* ... and it searches all files */
    const char *input;
    size_t input_len;
    const char *status; /* message for the bottom bar (may be NULL or "") */
    const Selection *sel; /* mouse selection to highlight (may be NULL) */
    bool title_sel;       /* the file path in the header is selected */
} RenderView;

void render_layout(const Model *m, bool split, int cols, Layout *out);

/* Text columns of one panel: the width lines are wrapped at. */
size_t render_wrap_cols(const Model *m, bool split, int cols);

/* The text under screen column x (1-based) in view row `view`: panel (or the
 * one given, clamping x into it, when panel_hint >= 0) and text column.
 * Returns false when there is no text there. */
bool render_hit(const Model *m, int cols, size_t left, size_t view, int x, int panel_hint,
                int *panel, size_t *col);

/* The unit of text around text column col of view row `view` in `panel`, as
 * a selection: 2 a word (letters, digits and '_'; any other character is a
 * unit of its own), 3 everything between two blanks, 4 the whole line (all
 * of its wrapped rows). A run of blanks is a unit too. False when there is
 * no text row there. */
bool render_select_unit(const Model *m, size_t view, int panel, size_t col, int unit, Selection *s);

/* True when screen column x (1-based) of the header is on the file path. */
bool render_title_hit(const Model *m, size_t file_idx, size_t file_count, int cols, int x);

/* The selected text as plain UTF-8, lines joined with newlines. */
void render_selection_text(const Model *m, const Selection *s, Buf *out);

/* Rows available for diff content (the screen minus header and bottom bar). */
size_t render_body_rows(int rows);

/* Largest useful value of RenderView.top. */
size_t render_max_top(const Model *m, int rows);

/* Columns taken by the line-number gutter. */
size_t render_gutter_width(const Model *m);

/* Largest useful value of RenderView.left for a screen `cols` wide. */
size_t render_max_left(const Model *m, int cols);

/* Appends one complete frame (every screen row is repainted, so no clear is
 * needed between frames). All text from the patch goes through text_window,
 * so the output contains no escape sequences other than our own. */
void render_frame(Buf *out, const RenderView *v);

#endif
