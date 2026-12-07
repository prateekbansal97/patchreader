/* Double, triple and four clicks, the file path in the header, panning with
 * the wheel and scrolling while a drag is held past the text. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "fuzz.h"
#include "input.h"
#include "model.h"
#include "nav.h"
#include "patch.h"
#include "render.h"
#include "text.h"
#include "util.h"

#define ROWS 20
#define COLS 100

typedef struct {
    char *src;
    Patch p;
    Model m;
    Nav n;
    int cols;
} Fx;

static void fx_open(Fx *x, const char *text, bool split, size_t wrap) {
    size_t len = strlen(text);
    x->src = xmalloc(len);
    memcpy(x->src, text, len);
    ParseError err;
    if (patch_parse(&x->p, x->src, len, &err) != 0) abort();
    model_build(&x->m, &x->p, vec_at(&x->p.files, 0));
    model_set_layout(&x->m, split, wrap);
    nav_init(&x->n, x->p.files.len);
    x->n.patch = &x->p;
    x->n.split = split;
    x->n.wrap = wrap > 0;
    x->n.now_ms = 1000;
    x->cols = COLS;
}

static void fx_close(Fx *x) {
    model_free(&x->m);
    patch_free(&x->p);
    free(x->src);
}

#define HDR "diff --git a/src/f.txt b/src/f.txt\n--- a/src/f.txt\n+++ b/src/f.txt\n"

/* view rows (unified): 0 wave, 1 hunk, 2 code, 3 empty, 4 tab and wide, 5 last */
static const char P[] = HDR "@@ -0,0 +1,4 @@\n"
    "+    out = foo.bar_baz(x) + 1\n"
    "+\n"
    "+\ta\xe4\xb8\x96\xe7\x95\x8c" "b  e\xcc\x81nd\n"
    "+last one\n";

/* changed in place: split view row 2 holds both */
static const char P_BOTH[] = HDR "@@ -1,1 +1,1 @@\n-alpha beta gamma\n+alpha BETA gamma\n";

static void mouse(Fx *x, uint32_t ev, int sx, int sy) {
    Key k = {KEY_MOUSE, ev, sx, sy};
    nav_key(&x->n, k, &x->m, ROWS, x->cols);
}

/* Screen column of text column col of a panel. */
static int sx_of(const Fx *x, int panel, size_t col) {
    Layout L;
    render_layout(&x->m, x->m.split, x->cols, &L);
    return (int)(L.p[panel].x + col) + 1;
}

/* n presses and releases at one cell, 100 ms apart. */
static void clicks(Fx *x, int sx, int sy, int n) {
    x->n.now_ms += 10000;
    for (int i = 0; i < n; i++) {
        x->n.now_ms += 100;
        x->n.copy = false;
        mouse(x, MOUSE_PRESS, sx, sy);
        mouse(x, MOUSE_RELEASE, sx, sy);
    }
}

static bool selected_is(const Fx *x, const char *want) {
    Buf b;
    buf_init(&b);
    render_selection_text(&x->m, &x->n.sel, &b);
    bool same = b.len == strlen(want) && (b.len == 0 || memcmp(b.data, want, b.len) == 0);
    if (!same) fprintf(stderr, "  selected [%.*s], wanted [%s]\n", (int)b.len, b.len ? b.data : "", want);
    buf_free(&b);
    return same;
}

/* ---- the units ---- */

#define PICKS(view, col, unit, text)                                    \
    do {                                                                \
        CHECK(render_select_unit(&x.m, view, 0, col, unit, &x.n.sel));  \
        CHECK(selected_is(&x, text));                                   \
    } while (0)

static void test_units(void) {
    Fx x;
    fx_open(&x, P, false, 0);
    /* "    out = foo.bar_baz(x) + 1" */
    PICKS(2, 4, 2, "out");
    PICKS(2, 6, 2, "out");
    PICKS(2, 10, 2, "foo");
    PICKS(2, 13, 2, ".");
    PICKS(2, 18, 2, "bar_baz");
    PICKS(2, 21, 2, "(");
    PICKS(2, 22, 2, "x");
    PICKS(2, 0, 2, "    ");
    PICKS(2, 18, 3, "foo.bar_baz(x)");
    PICKS(2, 2, 3, "    ");
    PICKS(2, 18, 4, "    out = foo.bar_baz(x) + 1");
    PICKS(2, 500, 2, "1"); /* past the end: the last unit */

    PICKS(3, 0, 2, ""); /* an empty line */
    PICKS(3, 7, 4, "");

    /* a tab (4 columns), then a, two wide characters, b; a combining mark */
    PICKS(4, 1, 2, "    ");
    PICKS(4, 4, 2, "a\xe4\xb8\x96\xe7\x95\x8c" "b");
    PICKS(4, 6, 2, "a\xe4\xb8\x96\xe7\x95\x8c" "b"); /* the second half of a wide one */
    PICKS(4, 12, 2, "e\xcc\x81nd");

    Selection s;
    CHECK(!render_select_unit(&x.m, 0, 0, 0, 2, &s)); /* the wave */
    CHECK(!render_select_unit(&x.m, 1, 0, 0, 2, &s)); /* the hunk header */
    CHECK(!render_select_unit(&x.m, 99, 0, 0, 2, &s));
    CHECK(!render_select_unit(&x.m, 2, 2, 0, 2, &s));
    CHECK(!render_select_unit(&x.m, 2, -1, 0, 2, &s));
    fx_close(&x);
}

static void test_units_wrapped(void) {
    Fx x;
    fx_open(&x, P, false, 10); /* the code line takes view rows 2, 3, 4 */
    /* "bar_baz" starts at column 14, on the second screen row */
    CHECK(render_select_unit(&x.m, 3, 0, 15, 2, &x.n.sel));
    CHECK(x.n.sel.av == 3 && x.n.sel.ac == 14 && x.n.sel.cv == 4 && x.n.sel.cc == 20);
    CHECK(selected_is(&x, "bar_baz"));
    /* the whole line, clicked on its last screen row */
    CHECK(render_select_unit(&x.m, 4, 0, 22, 4, &x.n.sel));
    CHECK(x.n.sel.av == 2 && x.n.sel.cv == 4);
    CHECK(selected_is(&x, "    out = foo.bar_baz(x) + 1"));
    fx_close(&x);
}

/* ---- clicking ---- */

static void test_click_counts(void) {
    Fx x;
    fx_open(&x, P, false, 0);
    int at = sx_of(&x, 0, 18);

    clicks(&x, at, 4, 1);
    CHECK(!x.n.copy && !x.n.sel.active);
    clicks(&x, at, 4, 2);
    CHECK(x.n.copy && x.n.sel.active && selected_is(&x, "bar_baz"));
    clicks(&x, at, 4, 3);
    CHECK(x.n.copy && selected_is(&x, "foo.bar_baz(x)"));
    clicks(&x, at, 4, 4);
    CHECK(x.n.copy && selected_is(&x, "    out = foo.bar_baz(x) + 1"));
    clicks(&x, at, 4, 5); /* the fifth starts again */
    CHECK(!x.n.copy && !x.n.sel.active && x.n.clicks == 1);

    /* a single character is copied by a double click */
    clicks(&x, sx_of(&x, 0, 22), 4, 2);
    CHECK(x.n.copy && selected_is(&x, "x"));
    fx_close(&x);
}

static void test_not_a_double_click(void) {
    Fx x;
    fx_open(&x, P, false, 0);
    int at = sx_of(&x, 0, 18);

    /* too slow */
    clicks(&x, at, 4, 1);
    x.n.now_ms += 401;
    mouse(&x, MOUSE_PRESS, at, 4);
    CHECK(x.n.clicks == 1);
    mouse(&x, MOUSE_RELEASE, at, 4);
    /* just in time */
    x.n.now_ms += 400;
    mouse(&x, MOUSE_PRESS, at, 4);
    CHECK(x.n.clicks == 2);
    mouse(&x, MOUSE_RELEASE, at, 4);

    /* somewhere else */
    clicks(&x, at, 4, 1);
    mouse(&x, MOUSE_PRESS, at + 1, 4);
    CHECK(x.n.clicks == 1);

    /* a key in between */
    clicks(&x, at, 4, 1);
    Key k = {KEY_CHAR, 'j', 0, 0};
    nav_key(&x.n, k, &x.m, ROWS, COLS);
    mouse(&x, MOUSE_PRESS, at, 4);
    CHECK(x.n.clicks == 1);

    /* no clock: every press is a single click */
    x.n.clicks = 0;
    x.n.now_ms = 0;
    mouse(&x, MOUSE_PRESS, at, 4);
    mouse(&x, MOUSE_PRESS, at, 4);
    CHECK(x.n.clicks == 1);
    fx_close(&x);
}

static void test_clicks_in_split(void) {
    Fx x;
    fx_open(&x, P_BOTH, true, 0);
    clicks(&x, sx_of(&x, 0, 7), 4, 2);
    CHECK(x.n.sel.panel == 0 && selected_is(&x, "beta"));
    clicks(&x, sx_of(&x, 1, 7), 4, 2);
    CHECK(x.n.sel.panel == 1 && selected_is(&x, "BETA"));
    clicks(&x, sx_of(&x, 1, 7), 4, 4);
    CHECK(selected_is(&x, "alpha BETA gamma"));
    fx_close(&x);
}

static void test_drag_by_units(void) {
    Fx x;
    fx_open(&x, P, false, 0);
    int bar = sx_of(&x, 0, 18);

    /* forwards, then backwards over the word first picked */
    x.n.now_ms += 10000;
    mouse(&x, MOUSE_PRESS, bar, 4);
    mouse(&x, MOUSE_RELEASE, bar, 4);
    mouse(&x, MOUSE_PRESS, bar, 4);
    mouse(&x, MOUSE_DRAG, sx_of(&x, 0, 22), 4);
    CHECK(selected_is(&x, "bar_baz(x"));
    mouse(&x, MOUSE_DRAG, sx_of(&x, 0, 5), 4);
    CHECK(selected_is(&x, "out = foo.bar_baz"));
    mouse(&x, MOUSE_DRAG, bar, 4);
    CHECK(selected_is(&x, "bar_baz"));
    /* down to another line */
    mouse(&x, MOUSE_DRAG, sx_of(&x, 0, 1), 7);
    CHECK(selected_is(&x, "bar_baz(x) + 1\n\n    a\xe4\xb8\x96\xe7\x95\x8c" "b  e\xcc\x81nd\nlast"));
    x.n.copy = false;
    mouse(&x, MOUSE_RELEASE, sx_of(&x, 0, 1), 7);
    CHECK(x.n.copy);

    /* four clicks drag by lines */
    clicks(&x, bar, 7, 3);
    x.n.now_ms += 100;
    mouse(&x, MOUSE_PRESS, bar, 7);
    mouse(&x, MOUSE_DRAG, bar, 4);
    CHECK(selected_is(&x, "    out = foo.bar_baz(x) + 1\n\n    a\xe4\xb8\x96\xe7\x95\x8c" "b  e\xcc\x81nd\nlast one"));
    fx_close(&x);
}

/* ---- the header ---- */

static void test_title(void) {
    Fx x;
    fx_open(&x, P, false, 0);
    RenderView v;
    memset(&v, 0, sizeof v);
    v.model = &x.m;
    v.patch = &x.p;
    v.file_count = 1;
    v.rows = ROWS;
    v.cols = COLS;
    v.truecolor = true;

    /* the hit area is exactly the path */
    int first = 0, count = 0;
    for (int sx = 1; sx <= COLS; sx++) {
        if (!render_title_hit(&x.m, 0, 1, COLS, sx)) continue;
        if (!first) first = sx;
        count++;
    }
    CHECK(count == (int)strlen("src/f.txt"));
    CHECK(first == (int)strlen(" 1/1 files   A  ") + 1);
    CHECK(!render_title_hit(&x.m, 0, 1, COLS, 0));
    CHECK(!render_title_hit(&x.m, 0, 1, 0, 1));
    for (int cols = 1; cols < 40; cols++)
        for (int sx = cols + 1; sx < 45; sx++) CHECK(!render_title_hit(&x.m, 0, 1, cols, sx));

    clicks(&x, first, 1, 1);
    CHECK(!x.n.title_sel && !x.n.copy);
    clicks(&x, first + 3, 1, 2);
    CHECK(x.n.title_sel && x.n.copy && !x.n.sel.active);
    clicks(&x, 2, 1, 2); /* the header, but not the path */
    CHECK(!x.n.title_sel && !x.n.copy);

    /* highlighted only while selected */
    for (int on = 0; on < 2; on++) {
        v.title_sel = on != 0;
        Buf out;
        buf_init(&out);
        render_frame(&out, &v);
        CHECK((strstr(out.data, "48;2;70;90;130msrc/f.txt") != NULL) == (on != 0));
        buf_free(&out);
    }

    /* any key drops it */
    clicks(&x, first, 1, 2);
    Key k = {KEY_CHAR, 'j', 0, 0};
    nav_key(&x.n, k, &x.m, ROWS, COLS);
    CHECK(!x.n.title_sel);
    fx_close(&x);
}

/* ---- the wheel and the edges ---- */

static char *tall_patch(size_t lines) {
    Buf b;
    buf_init(&b);
    char line[400];
    snprintf(line, sizeof line, HDR "@@ -0,0 +1,%zu @@\n+%0300d\n", lines, 0);
    buf_puts(&b, line);
    for (size_t i = 1; i < lines; i++) {
        snprintf(line, sizeof line, "+row %zu\n", i);
        buf_puts(&b, line);
    }
    return b.data; /* the caller frees it */
}

static void test_wheel_sideways(void) {
    char *text = tall_patch(10);
    Fx x;
    fx_open(&x, text, false, 0);
    size_t max = render_max_left(&x.m, COLS);
    CHECK(max > 8);
    mouse(&x, MOUSE_WHEEL_RIGHT, 5, 5);
    CHECK(x.n.left == 4 && x.n.top == 0);
    mouse(&x, MOUSE_WHEEL_RIGHT, 5, 5);
    CHECK(x.n.left == 8);
    mouse(&x, MOUSE_WHEEL_LEFT, 5, 5);
    CHECK(x.n.left == 4);
    mouse(&x, MOUSE_WHEEL_LEFT, 5, 5);
    mouse(&x, MOUSE_WHEEL_LEFT, 5, 5);
    CHECK(x.n.left == 0);
    for (int i = 0; i < 200; i++) mouse(&x, MOUSE_WHEEL_RIGHT, 5, 5);
    CHECK(x.n.left == max);
    fx_close(&x);
    free(text);
}

static void test_edge_scroll(void) {
    char *text = tall_patch(500);
    Fx x;
    fx_open(&x, text, false, 0);
    size_t body = render_body_rows(ROWS), max = render_max_top(&x.m, ROWS);
    int at = sx_of(&x, 0, 2);

    CHECK(nav_tick_ms(&x.n) < 0 && !nav_tick(&x.n, &x.m, ROWS, COLS));
    mouse(&x, MOUSE_PRESS, at, 5);
    CHECK(nav_tick_ms(&x.n) < 0);
    mouse(&x, MOUSE_DRAG, at, ROWS); /* onto the bottom bar */
    CHECK(x.n.top == 1 && nav_tick_ms(&x.n) > 0);

    /* holding still keeps scrolling, in longer and longer steps up to half a page */
    size_t last = 1, longest = 0;
    for (int i = 0; i < 100 && x.n.top < max; i++) {
        size_t before = x.n.top;
        CHECK(nav_tick(&x.n, &x.m, ROWS, COLS));
        size_t step = x.n.top - before;
        CHECK(step >= 1 && step <= body / 2);
        if (x.n.top < max) CHECK(step >= last);
        last = step;
        if (step > longest) longest = step;
        CHECK(x.n.sel.cv == x.n.top + body - 1);
    }
    CHECK(longest == body / 2 && x.n.top == max);
    CHECK(!nav_tick(&x.n, &x.m, ROWS, COLS)); /* nothing left to scroll */

    /* back inside the text: it stops, and the speed starts again */
    mouse(&x, MOUSE_DRAG, at, 5);
    CHECK(nav_tick_ms(&x.n) < 0 && !nav_tick(&x.n, &x.m, ROWS, COLS));
    mouse(&x, MOUSE_DRAG, at, 1); /* onto the header */
    CHECK(x.n.top == max - 1 && x.n.sel.cv == x.n.top);
    CHECK(nav_tick(&x.n, &x.m, ROWS, COLS));

    mouse(&x, MOUSE_RELEASE, at, 1);
    CHECK(x.n.copy && nav_tick_ms(&x.n) < 0);

    /* a key ends it too */
    mouse(&x, MOUSE_PRESS, at, 5);
    mouse(&x, MOUSE_DRAG, at, 1);
    Key k = {KEY_CHAR, 'j', 0, 0};
    nav_key(&x.n, k, &x.m, ROWS, COLS);
    CHECK(nav_tick_ms(&x.n) < 0);
    fx_close(&x);
    free(text);
}

/* Any mouse events at all, in every layout and on any screen size. */
static void test_random_events(void) {
    g_rng = 4242u;
    for (int iter = 0; iter < 400; iter++) {
        Fx x;
        fx_open(&x, rnd() % 2 ? P : P_BOTH, rnd() % 2, rnd() % 2 ? 1 + rnd() % 12 : 0);
        x.cols = 1 + (int)(rnd() % 60);
        int rows = 1 + (int)(rnd() % 10);
        for (int e = 0; e < 200; e++) {
            x.n.now_ms += rnd() % 600;
            Key k = {KEY_MOUSE, rnd() % 7, (int)(rnd() % 8), (int)(rnd() % 8)};
            if (rnd() % 3 == 0) k.x = (int)(rnd() % 70);
            nav_key(&x.n, k, &x.m, rows, x.cols);
            if (rnd() % 4 == 0) nav_tick(&x.n, &x.m, rows, x.cols);
            Buf b;
            buf_init(&b);
            render_selection_text(&x.m, &x.n.sel, &b);
            buf_free(&b);
            CHECK(x.n.clicks >= 0 && x.n.clicks <= 4);
        }
        fx_close(&x);
    }
}

int main(void) {
    printf("test_clicks\n");
    test_units();
    test_units_wrapped();
    test_click_counts();
    test_not_a_double_click();
    test_clicks_in_split();
    test_drag_by_units();
    test_title();
    test_wheel_sideways();
    test_edge_scroll();
    test_random_events();
    TEST_DONE();
}
