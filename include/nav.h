#ifndef PR_NAV_H
#define PR_NAV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "history.h"
#include "input.h"
#include "model.h"
#include "render.h"

typedef enum {
    NAV_VIEW,   /* reading the diff */
    NAV_PICK,   /* choosing a file from the list */
    NAV_HELP,   /* help page */
    NAV_SEARCH  /* typing a search query */
} NavMode;

#define NAV_TEXT_MAX 96

/* Viewer state: which file is shown and where the view sits in it. */
typedef struct {
    size_t file_count;
    size_t file; /* index of the file shown */
    size_t top;  /* first visible model row */
    size_t left; /* first visible content column */
    bool quit;
    NavMode mode;
    size_t pick, pick_top;         /* file list selection and first visible entry */
    char query[NAV_TEXT_MAX];      /* active search, NUL-terminated UTF-8 */
    size_t query_len;
    char input[NAV_TEXT_MAX];      /* query being typed */
    size_t input_len;
    size_t hit;                    /* row of the current match, SIZE_MAX if none */
    const Patch *patch;            /* every file, for searching all of them (may be NULL) */
    bool typing_all;               /* the prompt being typed searches all files */
    bool scope_all;                /* the active search covers all files */
    History *hist;                 /* earlier searches, NULL when none are kept */
    size_t hist_pos;               /* entry shown in the prompt, SIZE_MAX when typing fresh text */
    char draft[NAV_TEXT_MAX];      /* what was typed before browsing the history */
    size_t draft_len;
    bool split;                    /* side-by-side layout wanted (the caller applies it to the model) */
    bool wrap;                     /* wrapped lines wanted (likewise) */
    bool mouse;                    /* mouse reporting wanted (the caller switches the terminal) */
    Selection sel;                 /* text selected with the mouse */
    bool dragging;                 /* the left button is down */
    bool copy;                     /* a selection was just made: the caller copies it */
    bool title_sel;                /* the file path in the header is selected (copy copies it) */
    uint64_t now_ms;               /* when the key came, set by the caller; 0: unknown (no double clicks) */
    uint64_t click_ms;             /* the last press: when, where, and how many in a row */
    int click_x, click_y, clicks;
    Selection unit;                /* a double (or more) click: the text it picked, kept while dragging */
    int edge;                      /* dragging above (-1) or below (+1) the text, 0 when not */
    int edge_x, edge_y;            /* where the pointer was */
    unsigned edge_steps;           /* scroll steps taken at the edge so far: they grow longer */
    bool top_is_row;               /* top holds a model row, not a screen row: the caller converts it */
    bool hist_dirty;               /* a search was added: The caller saves the history */
    char status[NAV_TEXT_MAX + 160]; /* message for the bottom bar, "" if none */
} Nav;

void nav_init(Nav *n, size_t file_count);

/* Pulls top/left back into range for the current model and screen size. */
void nav_clamp(Nav *n, const Model *m, int rows, int cols);

/* Applies one key to the state; m is the model of the current file.
 * Returns true when the shown file changed (also when a search of all files
 * jumps to a match in another file): the caller must then rebuild
 * the model for n->file (top and left are already reset to 0). */
bool nav_key(Nav *n, Key k, const Model *m, int rows, int cols);

/* How long the caller may wait for a key before calling nav_tick: a negative
 * value when there is no hurry. */
int nav_tick_ms(const Nav *n);

/* Time passed with no key: while a drag holds the pointer past the top or
 * bottom of the text this scrolls on, faster the longer it is held. Returns
 * true when anything changed. */
bool nav_tick(Nav *n, const Model *m, int rows, int cols);

#endif
