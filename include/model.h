#ifndef PR_MODEL_H
#define PR_MODEL_H

#include <stdbool.h>
#include <stddef.h>

#include "patch.h"
#include "util.h"

typedef enum { ROW_HUNK, ROW_CONTEXT, ROW_ADD, ROW_DEL, ROW_NOTE, ROW_WAVE } RowKind;

/* One screen row of a file's diff. text points into the patch source (or
 * the model's arena for hunk and note rows) and is raw: pass it through
 * text_window before drawing. */
typedef struct {
    RowKind kind;
    size_t old_no; /* 0 = no old line number */
    size_t new_no; /* 0 = no new line number */
    const char *text;
    size_t len;
    bool no_eol;
    bool has_pair;  /* a removed row followed by an added row (or the reverse) */
    size_t pair;    /* index of the partner row when has_pair */
} Row;

/* One screen row of the side-by-side or wrapped view: the row drawn on the
 * left and the one on the right, as indices into Model.rows (SIZE_MAX =
 * nothing on that side). Context rows, hunk rows and notes have l == r; the
 * unified layout has l == r throughout. */
typedef struct {
    size_t l, r;
    size_t part; /* 0, or the number of the wrapped continuation line of the rows */
} ViewRow;

typedef struct {
    const FileDiff *file;
    Arena arena; /* owns generated hunk-header and note text */
    Vec rows;    /* Row */
    size_t old_w, new_w; /* digits needed by the line-number gutters */
    size_t max_cols;     /* widest content line, in display columns */
    bool split;          /* side-by-side layout */
    size_t wrap;         /* wrapped lines: columns of text per screen row, 0 = no wrapping */
    bool view_on;        /* the screen shows `view` instead of `rows` (split or wrap) */
    Vec view;            /* ViewRow, only when view_on */
    Vec row_view;        /* size_t per row: its first view row, only when view_on */
} Model;

/* The patch (and its source buffer) must outlive the model. */
void model_build(Model *m, const Patch *p, const FileDiff *f);
void model_free(Model *m);

/* Chooses the layout: unified or side by side (removed and added rows of a
 * change are lined up, similar ones side by side, the rest facing an empty
 * space), and wrapped lines of `wrap` text columns (0: long lines are cut). */
void model_set_layout(Model *m, bool split, size_t wrap);

/* Number of screen rows, and conversions between model rows and screen rows
 * (the same numbers when the layout is unified). A screen row with two rows
 * on it stands for its left one, or for its right one if the left is empty. */
size_t model_view_len(const Model *m);
size_t model_view_of_row(const Model *m, size_t row);
size_t model_row_of_view(const Model *m, size_t view);

size_t num_digits(size_t n);

#endif
