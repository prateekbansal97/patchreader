/* Side-by-side layout, wrapped lines, mouse selection and what the renderer
 * draws for them. */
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
#include "screen.h"
#include "util.h"

#define REQUIRE(cond)     \
    do {                  \
        int ok_ = (cond); \
        CHECK(ok_);       \
        if (!ok_) return; \
    } while (0)

#define NONE SIZE_MAX

/* ---- fixtures ---- */

typedef struct {
    char *src;
    size_t len;
    Patch p;
    Model m;
    int ok;
} Fx;

static int fx_open(Fx *x, const char *text) {
    memset(x, 0, sizeof *x);
    x->len = strlen(text);
    x->src = xmalloc(x->len ? x->len : 1); /* exact size so ASan flags overreads */
    memcpy(x->src, text, x->len);
    ParseError err;
    if (patch_parse(&x->p, x->src, x->len, &err) != 0) {
        patch_free(&x->p);
        free(x->src);
        return 0;
    }
    model_build(&x->m, &x->p, vec_at(&x->p.files, 0));
    x->ok = 1;
    return 1;
}

static void fx_close(Fx *x) {
    if (!x->ok) return;
    model_free(&x->m);
    patch_free(&x->p);
    free(x->src);
}

#define HDR "diff --git a/f.txt b/f.txt\n--- a/f.txt\n+++ b/f.txt\n"

/* rows: 0 wave, 1 hunk, 2 keep, 3 del, 4 add, 5 add, 6 add, 7 tail */
static const char P_SPLIT[] = HDR
    "@@ -1,3 +1,5 @@\n keep\n-old line here\n+new line here\n+brand new first\n+brand new second\n tail\n";

/* two removed and two added rows with nothing in common */
static const char P_EQUAL[] = HDR "@@ -1,3 +1,3 @@\n-aaaa bbbb\n-cccc dddd\n+1111 2222\n+3333 4444\n end\n";

/* one removed row, two unrelated added rows */
static const char P_UNEQUAL[] = HDR "@@ -1,2 +1,3 @@\n-aaaa bbbb\n+1111 2222\n+3333 4444\n end\n";

/* two removed rows, one unrelated added row */
static const char P_MOREDEL[] = HDR "@@ -1,3 +1,2 @@\n-aaaa bbbb\n-cccc dddd\n+1111 2222\n end\n";

static const char P_ADDONLY[] = HDR "@@ -1,1 +1,3 @@\n top\n+one\n+two\n";
static const char P_DELONLY[] = HDR "@@ -1,3 +1,1 @@\n top\n-one\n-two\n";

/* a removed row that is the same as the second added row, a row added before
 * it and one removed row that matches nothing */
static const char P_MIX[] = HDR
    "@@ -1,3 +1,3 @@\n-return count;\n-zzz qqq www\n+int total = compute(items);\n+return count + 1;\n end\n";

static const ViewRow *vrow(const Model *m, size_t i) {
    return vec_at(&m->view, i);
}

/* ---- the aligned layout ---- */

static void test_view_alignment(void) {
    Fx x;
    REQUIRE(fx_open(&x, P_SPLIT));
    CHECK(!x.m.split && !x.m.view_on && x.m.wrap == 0);
    CHECK(model_view_len(&x.m) == x.m.rows.len);

    model_set_layout(&x.m, true, 0);
    REQUIRE(x.m.split && x.m.view_on);
    REQUIRE(x.m.view.len == 7);
    CHECK(vrow(&x.m, 0)->l == 0 && vrow(&x.m, 0)->r == 0); /* wave */
    CHECK(vrow(&x.m, 1)->l == 1 && vrow(&x.m, 1)->r == 1); /* @@ */
    CHECK(vrow(&x.m, 2)->l == 2 && vrow(&x.m, 2)->r == 2); /* context faces itself */
    CHECK(vrow(&x.m, 3)->l == 3 && vrow(&x.m, 3)->r == 4); /* the changed line */
    CHECK(vrow(&x.m, 4)->l == NONE && vrow(&x.m, 4)->r == 5);
    CHECK(vrow(&x.m, 5)->l == NONE && vrow(&x.m, 5)->r == 6);
    CHECK(vrow(&x.m, 6)->l == 7 && vrow(&x.m, 6)->r == 7);
    for (size_t i = 0; i < x.m.view.len; i++) CHECK(vrow(&x.m, i)->part == 0);
    CHECK(model_view_len(&x.m) == 7);

    /* back to unified: the view is gone */
    model_set_layout(&x.m, false, 0);
    CHECK(!x.m.split && !x.m.view_on);
    CHECK(model_view_len(&x.m) == x.m.rows.len);
    CHECK(x.m.view.len == 0 && x.m.row_view.len == 0);
    fx_close(&x);
}

static void test_alignment_cases(void) {
    Fx x;
    /* similar rows meet whatever comes before them */
    REQUIRE(fx_open(&x, P_MIX));
    model_set_layout(&x.m, true, 0);
    /* rows: 0 wave 1 hunk 2 del(return count;) 3 del(zzz) 4 add(int total) 5 add(return count + 1) 6 end */
    bool found = false;
    for (size_t i = 0; i < x.m.view.len; i++) {
        const ViewRow *v = vrow(&x.m, i);
        if (v->l == 2) {
            found = true;
            CHECK(v->r == 5); /* "return count;" faces "return count + 1;" */
        }
    }
    CHECK(found);
    /* nothing is lost or shown twice */
    size_t seen[16] = {0};
    for (size_t i = 0; i < x.m.view.len; i++) {
        const ViewRow *v = vrow(&x.m, i);
        if (v->l != NONE) seen[v->l]++;
        if (v->r != NONE && v->r != v->l) seen[v->r]++;
    }
    for (size_t r = 0; r < x.m.rows.len; r++) CHECK(seen[r] == 1);
    fx_close(&x);

    /* the same number of unrelated rows on both sides face each other */
    REQUIRE(fx_open(&x, P_EQUAL));
    model_set_layout(&x.m, true, 0);
    REQUIRE(x.m.view.len == 5); /* wave, hunk, 2 pairs, end */
    CHECK(vrow(&x.m, 2)->l == 2 && vrow(&x.m, 2)->r == 4);
    CHECK(vrow(&x.m, 3)->l == 3 && vrow(&x.m, 3)->r == 5);
    fx_close(&x);

    /* a different number: the removed rows first, then the added ones, each facing nothing...
     * unless one removed row is the only one and the block has a single pair */
    REQUIRE(fx_open(&x, P_UNEQUAL));
    model_set_layout(&x.m, true, 0);
    REQUIRE(x.m.view.len == 6); /* wave, hunk, del, add, add, end */
    CHECK(vrow(&x.m, 2)->l == 2 && vrow(&x.m, 2)->r == NONE);
    CHECK(vrow(&x.m, 3)->l == NONE && vrow(&x.m, 3)->r == 3);
    CHECK(vrow(&x.m, 4)->l == NONE && vrow(&x.m, 4)->r == 4);
    fx_close(&x);

    /* more removed rows than added ones: nothing faces anything, removed rows first */
    REQUIRE(fx_open(&x, P_MOREDEL));
    model_set_layout(&x.m, true, 0);
    REQUIRE(x.m.view.len == 6); /* wave, hunk, del, del, add, end */
    CHECK(vrow(&x.m, 2)->l == 2 && vrow(&x.m, 2)->r == NONE);
    CHECK(vrow(&x.m, 3)->l == 3 && vrow(&x.m, 3)->r == NONE);
    CHECK(vrow(&x.m, 4)->l == NONE && vrow(&x.m, 4)->r == 4);
    fx_close(&x);

    REQUIRE(fx_open(&x, P_ADDONLY));
    model_set_layout(&x.m, true, 0);
    REQUIRE(x.m.view.len == 5);
    CHECK(vrow(&x.m, 3)->l == NONE && vrow(&x.m, 3)->r == 3);
    CHECK(vrow(&x.m, 4)->l == NONE && vrow(&x.m, 4)->r == 4);
    fx_close(&x);

    REQUIRE(fx_open(&x, P_DELONLY));
    model_set_layout(&x.m, true, 0);
    REQUIRE(x.m.view.len == 5);
    CHECK(vrow(&x.m, 3)->l == 3 && vrow(&x.m, 3)->r == NONE);
    CHECK(vrow(&x.m, 4)->l == 4 && vrow(&x.m, 4)->r == NONE);
    fx_close(&x);
}

static void test_conversions(void) {
    Fx x;
    REQUIRE(fx_open(&x, P_SPLIT));
    /* unified: the identity, also past the end */
    CHECK(model_view_of_row(&x.m, 3) == 3 && model_row_of_view(&x.m, 3) == 3);

    model_set_layout(&x.m, true, 0);
    /* a screen row stands for its left row, or its right row when the left is empty */
    CHECK(model_row_of_view(&x.m, 3) == 3);
    CHECK(model_row_of_view(&x.m, 4) == 5);
    CHECK(model_row_of_view(&x.m, 6) == 7);
    CHECK(model_view_of_row(&x.m, 3) == 3 && model_view_of_row(&x.m, 4) == 3); /* both halves of a pair */
    CHECK(model_view_of_row(&x.m, 5) == 4 && model_view_of_row(&x.m, 7) == 6);
    /* out of range values are pulled in, never crash */
    CHECK(model_row_of_view(&x.m, 1000) == model_row_of_view(&x.m, 6));
    CHECK(model_view_of_row(&x.m, 1000) == model_view_of_row(&x.m, 7));
    /* going there and back finds the same screen row */
    for (size_t v = 0; v < x.m.view.len; v++) CHECK(model_view_of_row(&x.m, model_row_of_view(&x.m, v)) == v);
    fx_close(&x);
}

static void test_empty_model(void) {
    static const char BIN[] = "diff --git a/i.png b/i.png\nBinary files a/i.png and b/i.png differ\n";
    Fx x;
    REQUIRE(fx_open(&x, BIN)); /* one note row, no hunks */
    model_set_layout(&x.m, true, 0);
    CHECK(model_view_len(&x.m) == 1);
    CHECK(model_row_of_view(&x.m, 5) == 0 && model_view_of_row(&x.m, 5) == 0);
    model_set_layout(&x.m, true, 10);
    CHECK(model_view_len(&x.m) == 1);
    fx_close(&x);
}

/* ---- wrapped lines ---- */

static char *long_patch(size_t old_w, size_t new_w) {
    Buf b;
    buf_init(&b);
    buf_puts(&b, HDR);
    char h[64];
    snprintf(h, sizeof h, "@@ -1,1 +1,2 @@\n");
    buf_puts(&b, h);
    buf_putc(&b, '-');
    for (size_t i = 0; i < old_w; i++) buf_putc(&b, (char)('a' + i % 26));
    buf_puts(&b, "\n+");
    for (size_t i = 0; i < new_w; i++) buf_putc(&b, (char)('a' + i % 26));
    buf_puts(&b, "\n+short\n");
    char *s = xmalloc(b.len + 1);
    memcpy(s, b.data, b.len + 1);
    buf_free(&b);
    return s;
}

static void test_wrap_parts(void) {
    char *text = long_patch(100, 100);
    Fx x;
    REQUIRE(fx_open(&x, text));
    /* rows: 0 wave 1 hunk 2 del(100) 3 add(100) 4 add(short) */
    model_set_layout(&x.m, false, 40);
    REQUIRE(x.m.view_on && !x.m.split && x.m.wrap == 40);
    /* wave 1 + hunk 1 + del 3 parts + add 3 parts + short 1 */
    CHECK(x.m.view.len == 9);
    size_t expect_part[] = {0, 0, 0, 1, 2, 0, 1, 2, 0};
    for (size_t i = 0; i < 9; i++) CHECK(vrow(&x.m, i)->part == expect_part[i]);
    CHECK(model_view_of_row(&x.m, 2) == 2); /* a row maps to its first screen row */
    CHECK(model_view_of_row(&x.m, 3) == 5);
    CHECK(model_view_of_row(&x.m, 4) == 8);
    CHECK(model_row_of_view(&x.m, 4) == 2 && model_row_of_view(&x.m, 7) == 3);

    /* exactly one line's width: one screen row; one more column: two */
    model_set_layout(&x.m, false, 100);
    CHECK(x.m.view.len == 5);
    model_set_layout(&x.m, false, 99);
    CHECK(x.m.view.len == 7);
    model_set_layout(&x.m, false, 0);
    CHECK(!x.m.view_on && model_view_len(&x.m) == x.m.rows.len);
    fx_close(&x);
    free(text);
}

/* one removed and one added row, so they always face each other */
static char *pair_patch(size_t old_w, size_t new_w) {
    Buf b;
    buf_init(&b);
    buf_puts(&b, HDR "@@ -1,1 +1,1 @@\n-");
    for (size_t i = 0; i < old_w; i++) buf_putc(&b, (char)('a' + i % 26));
    buf_puts(&b, "\n+");
    for (size_t i = 0; i < new_w; i++) buf_putc(&b, (char)('a' + i % 26));
    buf_putc(&b, '\n');
    char *s = xmalloc(b.len + 1);
    memcpy(s, b.data, b.len + 1);
    buf_free(&b);
    return s;
}

static void test_wrap_split_takes_the_taller_side(void) {
    char *text = pair_patch(100, 10); /* a long removed row facing a short added one */
    Fx x;
    REQUIRE(fx_open(&x, text));
    model_set_layout(&x.m, true, 40);
    /* the two long rows are one pair (3 parts, the right side is short) */
    size_t pair_rows = 0;
    for (size_t i = 0; i < x.m.view.len; i++) {
        const ViewRow *v = vrow(&x.m, i);
        if (v->l == 2 && v->r == 3) pair_rows++;
    }
    CHECK(pair_rows == 3);
    fx_close(&x);
    free(text);

    text = pair_patch(10, 100);
    REQUIRE(fx_open(&x, text));
    model_set_layout(&x.m, true, 40);
    pair_rows = 0;
    for (size_t i = 0; i < x.m.view.len; i++) {
        const ViewRow *v = vrow(&x.m, i);
        if (v->l == 2 && v->r == 3) pair_rows++;
    }
    CHECK(pair_rows == 3);
    fx_close(&x);
    free(text);
}

/* ---- where things go on the screen ---- */

static void test_layout(void) {
    Fx x;
    REQUIRE(fx_open(&x, P_SPLIT));
    Layout L;
    size_t gw = render_gutter_width(&x.m); /* 1 + 1 + 3 */
    CHECK(gw == 5);

    render_layout(&x.m, false, 100, &L);
    CHECK(L.n == 1 && L.p[0].x == gw && L.p[0].w == 100 - gw);

    render_layout(&x.m, true, 100, &L);
    REQUIRE(L.n == 2);
    CHECK(L.p[0].x == 1); /* an empty column at the left edge */
    CHECK(L.gx == 1 + L.p[0].w && L.gw == gw);
    CHECK(L.p[1].x == L.gx + gw);
    CHECK(L.p[1].x + L.p[1].w == 99); /* and one at the right edge */
    CHECK(L.p[0].w + gw + L.p[1].w + 2 == 100);
    CHECK(L.p[1].w == L.p[0].w || L.p[1].w == L.p[0].w + 1);

    /* too narrow for two panels */
    render_layout(&x.m, true, (int)(gw + 3), &L);
    CHECK(L.n == 0);
    render_layout(&x.m, true, (int)(gw + 4), &L);
    CHECK(L.n == 2 && L.p[0].w >= 1 && L.p[1].w >= 1);
    render_layout(&x.m, true, 0, &L);
    CHECK(L.n == 0);
    render_layout(&x.m, false, (int)gw, &L);
    CHECK(L.n == 0);

    CHECK(render_wrap_cols(&x.m, false, 100) == 100 - gw);
    render_layout(&x.m, true, 100, &L);
    CHECK(render_wrap_cols(&x.m, true, 100) == L.p[0].w);
    CHECK(render_wrap_cols(&x.m, true, 3) == 0);
    fx_close(&x);
}

static void test_max_left(void) {
    char *text = long_patch(200, 10);
    Fx x;
    REQUIRE(fx_open(&x, text));
    CHECK(x.m.max_cols == 200);
    size_t unified = render_max_left(&x.m, 100);
    CHECK(unified == 200 - (100 - render_gutter_width(&x.m)));
    model_set_layout(&x.m, true, 0);
    Layout L;
    render_layout(&x.m, true, 100, &L);
    CHECK(render_max_left(&x.m, 100) == 200 - L.p[0].w);
    CHECK(render_max_left(&x.m, 100) > unified); /* two panels share the width */
    model_set_layout(&x.m, true, 30);
    CHECK(render_max_left(&x.m, 100) == 0); /* wrapped lines are never panned */
    fx_close(&x);
    free(text);
}

/* ---- the frame ---- */

typedef struct {
    bool mono, truecolor;
    size_t top, left;
    const Selection *sel;
} Opt;

static void draw(const Model *m, const Patch *p, int rows, int cols, Opt o, Scr *s) {
    RenderView v;
    memset(&v, 0, sizeof v);
    v.model = m;
    v.patch = p;
    v.file_count = 1;
    v.top = o.top;
    v.left = o.left;
    v.rows = rows;
    v.cols = cols;
    v.mono = o.mono;
    v.truecolor = o.truecolor;
    v.sel = o.sel;
    Buf f;
    buf_init(&f);
    render_frame(&f, &v);
    scr_parse(s, &f);
    buf_free(&f);
}

static bool has(const Scr *s, int row, const char *text) {
    return strstr(s->plain[row - 1].data, text) != NULL;
}

static void test_frame_split(void) {
    Fx x;
    REQUIRE(fx_open(&x, P_SPLIT));
    model_set_layout(&x.m, true, 0);
    Scr s;
    Opt o = {.truecolor = true};
    draw(&x.m, &x.p, 14, 100, o, &s);
    CHECK(scr_geometry_ok(&s, 14, 100));

    /* screen rows: 1 header, 2 wave, 3 hunk, 4 keep, 5 changed, 6 add, 7 add, 8 tail */
    const char *keep = s.plain[3].data;
    CHECK(keep[0] == ' ' && keep[99] == ' '); /* the empty edge columns */
    CHECK(keep[1] == 'k'); /* left text starts after the margin */
    CHECK(strstr(keep, "keep") != NULL);
    const char *rtext = strstr(keep + 10, "keep");
    REQUIRE(rtext != NULL); /* the same text again on the right */
    CHECK(rtext > keep + 50);
    CHECK(has(&s, 4, " 1 1 ")); /* both numbers, in the middle */

    const char *chg = s.plain[4].data;
    CHECK(strstr(chg, "old line here") != NULL && strstr(chg, "new line here") != NULL);
    CHECK(strstr(chg, "old line here") < strstr(chg, "new line here"));
    CHECK(has(&s, 5, " 2 2 ")); /* both numbers of the pair */

    /* an added row with nothing to face: empty left, only the new number */
    const char *add = s.plain[5].data;
    CHECK(strstr(add, "brand new first") != NULL);
    CHECK(strstr(add, "brand new first") > add + 50);
    CHECK(add[1] == ' ');
    CHECK(has(&s, 6, "    3 ")); /* no old number */
    CHECK(add[99] == ' ');
    scr_free(&s);

    /* colors: a changed row is blue, an added row green, a removed row red */
    draw(&x.m, &x.p, 14, 100, o, &s);
    CHECK(strstr(s.raw[4].data, "48;2;38;58;92") != NULL);
    CHECK(strstr(s.raw[4].data, "48;2;56;98;160") != NULL); /* its changed words */
    CHECK(strstr(s.raw[5].data, "48;2;34;112;64") != NULL); /* wholly new: strong */
    CHECK(strstr(s.raw[5].data, "48;2;36;68;46") == NULL);
    CHECK(strstr(s.raw[5].data, "48;2;38;58;92") == NULL);
    CHECK(strstr(s.raw[3].data, "48;2;") == NULL); /* context has no background */
    scr_free(&s);
    fx_close(&x);

    REQUIRE(fx_open(&x, P_DELONLY));
    model_set_layout(&x.m, true, 0);
    draw(&x.m, &x.p, 12, 100, o, &s);
    CHECK(strstr(s.raw[4].data, "48;2;140;48;56") != NULL); /* wholly removed: strong red */
    CHECK(has(&s, 5, "one"));
    CHECK(s.plain[4].data[1] == 'o'); /* on the left, the right side is empty */
    scr_free(&s);
    fx_close(&x);
}

static void test_frame_mono(void) {
    Fx x;
    REQUIRE(fx_open(&x, P_SPLIT));
    model_set_layout(&x.m, true, 0);
    Scr s;
    Opt o = {.mono = true};
    draw(&x.m, &x.p, 14, 100, o, &s);
    CHECK(scr_geometry_ok(&s, 14, 100));
    /* without colors the number column starts with a sign */
    const char *chg = s.plain[4].data;
    const char *num = strstr(chg, "old line here");
    REQUIRE(num != NULL);
    CHECK(strstr(chg, "~") != NULL);
    CHECK(strchr(s.plain[5].data, '+') != NULL);
    CHECK(strchr(s.plain[3].data, '~') == NULL && strchr(s.plain[3].data, '+') == NULL);
    scr_free(&s);
    fx_close(&x);
}

static void test_frame_geometry_everywhere(void) {
    char *text = long_patch(150, 90);
    const char *texts[] = {P_SPLIT, P_EQUAL, P_UNEQUAL, P_ADDONLY, P_DELONLY, P_MIX, text};
    for (size_t t = 0; t < sizeof texts / sizeof texts[0]; t++) {
        Fx x;
        REQUIRE(fx_open(&x, texts[t]));
        for (int split = 0; split < 2; split++) {
            for (int wrap = 0; wrap < 2; wrap++) {
                for (int cols = 1; cols <= 140; cols += (cols < 30 ? 1 : 9)) {
                    size_t wc = wrap ? render_wrap_cols(&x.m, split, cols) : 0;
                    model_set_layout(&x.m, split, wc);
                    for (int rows = 1; rows <= 14; rows += 3) {
                        Scr s;
                        Opt o = {.truecolor = (cols & 1) != 0, .mono = cols % 7 == 0};
                        draw(&x.m, &x.p, rows, cols, o, &s);
                        CHECK(scr_geometry_ok(&s, rows, cols));
                        scr_free(&s);
                    }
                }
            }
        }
        fx_close(&x);
    }
    free(text);
}

static void test_frame_wrapped(void) {
    char *text = long_patch(100, 100);
    Fx x;
    REQUIRE(fx_open(&x, text));
    Layout L;
    render_layout(&x.m, false, 80, &L);
    size_t wc = render_wrap_cols(&x.m, false, 80);
    CHECK(wc == L.p[0].w);
    model_set_layout(&x.m, false, wc);
    Scr s;
    Opt o = {.truecolor = true};
    draw(&x.m, &x.p, 20, 80, o, &s);
    CHECK(scr_geometry_ok(&s, 20, 80));

    /* the removed line (100 letters) is on screen rows 4 and 5; the line numbers are only on the first */
    char whole[128];
    size_t gw = render_gutter_width(&x.m);
    int first = -1;
    for (int r = 1; r <= 20; r++) {
        if (strncmp(s.plain[r - 1].data + gw, "abcdefghijklmnop", 16) == 0) {
            first = r;
            break;
        }
    }
    REQUIRE(first > 0);
    size_t n = 0;
    for (int r = first; r < first + 2; r++) {
        const char *row = s.plain[r - 1].data + gw;
        size_t len = strlen(row);
        while (len > 0 && row[len - 1] == ' ') len--;
        memcpy(whole + n, row, len);
        n += len;
    }
    whole[n] = '\0';
    char expect[128];
    for (size_t i = 0; i < 100; i++) expect[i] = (char)('a' + i % 26);
    expect[100] = '\0';
    CHECK(strcmp(whole, expect) == 0); /* the pieces make up the line again */
    CHECK(s.plain[first - 1].data[1] == '1' || s.plain[first - 1].data[2] == '1'); /* old number */
    /* the continuation row has blank numbers */
    CHECK(strspn(s.plain[first].data, " ") >= gw);
    scr_free(&s);
    fx_close(&x);
    free(text);
}

/* ---- the mouse: where a click lands ---- */

static void test_hit(void) {
    Fx x;
    REQUIRE(fx_open(&x, P_SPLIT));
    int panel = -1;
    size_t col = 0;

    /* unified */
    CHECK(render_hit(&x.m, 100, 0, 3, 6, -1, &panel, &col)); /* the del row, first text column */
    CHECK(panel == 0 && col == 0);
    CHECK(render_hit(&x.m, 100, 0, 3, 16, -1, &panel, &col) && col == 10);
    CHECK(render_hit(&x.m, 100, 7, 3, 16, -1, &panel, &col) && col == 17); /* panned by 7 */
    CHECK(!render_hit(&x.m, 100, 0, 3, 3, -1, &panel, &col)); /* in the line numbers */
    CHECK(!render_hit(&x.m, 100, 0, 0, 20, -1, &panel, &col)); /* wave row */
    CHECK(!render_hit(&x.m, 100, 0, 1, 20, -1, &panel, &col)); /* hunk row */
    CHECK(!render_hit(&x.m, 100, 0, 99, 20, -1, &panel, &col)); /* past the last row */
    CHECK(!render_hit(&x.m, 100, 0, 3, 0, -1, &panel, &col));

    model_set_layout(&x.m, true, 0);
    /* panels: left 1..46, gutter 47..51, right 52..98 (0-based) */
    CHECK(render_hit(&x.m, 100, 0, 3, 2, -1, &panel, &col) && panel == 0 && col == 0);
    CHECK(render_hit(&x.m, 100, 0, 3, 10, -1, &panel, &col) && panel == 0 && col == 8);
    CHECK(render_hit(&x.m, 100, 0, 3, 53, -1, &panel, &col) && panel == 1 && col == 0);
    CHECK(render_hit(&x.m, 100, 0, 3, 60, -1, &panel, &col) && panel == 1 && col == 7);
    CHECK(!render_hit(&x.m, 100, 0, 3, 49, -1, &panel, &col)); /* between the panels */
    CHECK(!render_hit(&x.m, 100, 0, 3, 1, -1, &panel, &col)); /* the empty edge column */
    CHECK(!render_hit(&x.m, 100, 0, 3, 100, -1, &panel, &col));
    CHECK(render_hit(&x.m, 100, 5, 3, 10, -1, &panel, &col) && col == 13);

    /* an empty side cannot be clicked; the other side can */
    CHECK(!render_hit(&x.m, 100, 0, 4, 5, -1, &panel, &col));
    CHECK(render_hit(&x.m, 100, 0, 4, 60, -1, &panel, &col) && panel == 1);
    CHECK(!render_hit(&x.m, 100, 0, 0, 5, -1, &panel, &col)); /* wave */

    /* a panel given: x is pulled into it */
    CHECK(render_hit(&x.m, 100, 0, 3, 90, 0, &panel, &col) && panel == 0 && col == 45); /* last column */
    CHECK(render_hit(&x.m, 100, 0, 3, 1, 1, &panel, &col) && panel == 1 && col == 0);
    CHECK(render_hit(&x.m, 100, 0, 3, 5, 1, &panel, &col) && col == 0);
    CHECK(!render_hit(&x.m, 100, 0, 4, 5, 0, &panel, &col)); /* nothing on that side of the row */
    CHECK(!render_hit(&x.m, 100, 0, 3, 5, 2, &panel, &col)); /* no such panel */
    CHECK(!render_hit(&x.m, 5, 0, 3, 2, -1, &panel, &col)); /* too narrow */
    fx_close(&x);
}

static void test_hit_wrapped(void) {
    char *text = long_patch(100, 100);
    Fx x;
    REQUIRE(fx_open(&x, text));
    model_set_layout(&x.m, false, 40);
    int panel;
    size_t col;
    /* view rows 2, 3, 4 are the three parts of the removed line; the text starts at column 5 */
    CHECK(render_hit(&x.m, 45, 0, 2, 6, -1, &panel, &col) && col == 0);
    CHECK(render_hit(&x.m, 45, 0, 3, 6, -1, &panel, &col) && col == 40);
    CHECK(render_hit(&x.m, 45, 0, 4, 10, -1, &panel, &col) && col == 84);
    CHECK(render_hit(&x.m, 45, 99, 4, 10, -1, &panel, &col) && col == 84); /* left is ignored */
    fx_close(&x);
    free(text);
}

/* ---- the selected text ---- */

static Selection sel(int panel, size_t av, size_t ac, size_t cv, size_t cc) {
    Selection s = {.active = true, .panel = panel, .av = av, .ac = ac, .cv = cv, .cc = cc};
    return s;
}

static char *selected(const Model *m, const Selection *s) {
    Buf b;
    buf_init(&b);
    render_selection_text(m, s, &b);
    char *r = xmalloc(b.len + 1);
    memcpy(r, b.data, b.len + 1);
    buf_free(&b);
    return r;
}

#define SELECTS(m, s, text)                  \
    do {                                     \
        char *got_ = selected((m), (s));     \
        CHECK(strcmp(got_, (text)) == 0);    \
        if (strcmp(got_, (text)) != 0) fprintf(stderr, "    got: [%s]\n", got_); \
        free(got_);                          \
    } while (0)

static void test_selection_text_unified(void) {
    Fx x;
    REQUIRE(fx_open(&x, P_SPLIT));
    /* rows: 2 keep, 3 old line here, 4 new line here, 5 brand new first ... */
    Selection s = sel(0, 3, 4, 3, 7);
    SELECTS(&x.m, &s, "line"); /* columns 4..7 inclusive */
    s = sel(0, 3, 0, 3, 100);
    SELECTS(&x.m, &s, "old line here");
    s = sel(0, 2, 2, 4, 3);
    SELECTS(&x.m, &s, "ep\nold line here\nnew ");
    /* hunk and wave rows in the middle are skipped, not copied */
    s = sel(0, 0, 0, 2, 1);
    SELECTS(&x.m, &s, "ke");
    /* the end before the start is the same selection */
    s = sel(0, 4, 3, 2, 2);
    SELECTS(&x.m, &s, "ep\nold line here\nnew ");
    /* no selection: nothing */
    s = sel(0, 2, 0, 4, 3);
    s.active = false;
    SELECTS(&x.m, &s, "");
    fx_close(&x);
}

static void test_selection_text_split(void) {
    Fx x;
    REQUIRE(fx_open(&x, P_SPLIT));
    model_set_layout(&x.m, true, 0);
    /* screen rows: 2 keep, 3 changed pair, 4 add, 5 add, 6 tail */
    Selection s = sel(1, 3, 4, 5, 3);
    SELECTS(&x.m, &s, "line here\nbrand new first\nbran"); /* only the right side */
    s = sel(0, 2, 0, 6, 1);
    SELECTS(&x.m, &s, "keep\nold line here\nta"); /* only the left side: empty rows are skipped */
    s = sel(1, 5, 3, 3, 4);
    SELECTS(&x.m, &s, "line here\nbrand new first\nbran");
    s = sel(0, 3, 0, 3, 2);
    SELECTS(&x.m, &s, "old");
    s = sel(1, 3, 0, 3, 2);
    SELECTS(&x.m, &s, "new");
    /* a selection that only covers rows without text on that side */
    s = sel(0, 4, 0, 5, 9);
    SELECTS(&x.m, &s, "");
    /* line numbers never appear, whatever is selected */
    s = sel(1, 0, 0, 6, 500);
    char *all = selected(&x.m, &s);
    CHECK(strstr(all, "new line here") != NULL && strstr(all, "old line here") == NULL);
    CHECK(strchr(all, '@') == NULL && strchr(all, '~') == NULL);
    free(all);
    fx_close(&x);
}

static void test_selection_text_wrapped(void) {
    char *text = long_patch(100, 100);
    Fx x;
    REQUIRE(fx_open(&x, text));
    model_set_layout(&x.m, false, 40);
    /* the removed line is screen rows 2, 3, 4 */
    Selection s = sel(0, 2, 10, 4, 85); /* text columns, not columns of the screen row */
    char *got = selected(&x.m, &s);
    CHECK(strchr(got, '\n') == NULL); /* the parts of one line are joined */
    CHECK(strlen(got) == 76);         /* columns 10 .. 85 */
    CHECK(strncmp(got, "klmnop", 6) == 0);
    free(got);
    /* from the middle of the removed line into the start of the added one */
    s = sel(0, 3, 45, 6, 43);
    got = selected(&x.m, &s);
    CHECK(strlen(got) == 55 + 1 + 44); /* columns 45..99, a break, columns 0..43 */
    char *nl = strchr(got, '\n');
    REQUIRE(nl != NULL);
    CHECK(nl - got == 55 && strchr(nl + 1, '\n') == NULL);
    free(got);

    model_set_layout(&x.m, true, 40);
    s = sel(0, 2, 0, 4, 200);
    got = selected(&x.m, &s);
    CHECK(strlen(got) == 100 && strchr(got, '\n') == NULL);
    free(got);
    s = sel(1, 2, 0, 4, 200);
    got = selected(&x.m, &s);
    CHECK(strlen(got) == 100 && strchr(got, '\n') == NULL);
    free(got);
    fx_close(&x);
    free(text);
}

static void test_selection_text_safe(void) {
    /* escape sequences and control characters in the patch never reach the clipboard text */
    static const char P[] = HDR "@@ -1 +1 @@\n-a\x1b]52;c;ZXZpbA==\x07z\x01\x7f\n+b\n";
    Fx x;
    REQUIRE(fx_open(&x, P));
    Selection s = sel(0, 2, 0, 2, 500);
    char *got = selected(&x.m, &s);
    for (const char *p = got; *p; p++) CHECK((unsigned char)*p >= 0x20 && (unsigned char)*p != 0x7f);
    CHECK(strchr(got, '\x1b') == NULL);
    free(got);
    fx_close(&x);

    /* wide and tabbed text is cut on character boundaries */
    static const char W[] = HDR "@@ -1 +1 @@\n-\xe6\x97\xa5\xe6\x9c\xac\tx\n+y\n";
    REQUIRE(fx_open(&x, W));
    s = sel(0, 2, 0, 2, 500);
    got = selected(&x.m, &s);
    CHECK(strncmp(got, "\xe6\x97\xa5\xe6\x9c\xac", 6) == 0);
    free(got);
    fx_close(&x);
}

/* ---- the highlight ---- */

/* The text drawn in the selection color on a screen row (padding trimmed). */
static void highlighted(const char *raw, char *out, size_t cap) {
    const char *at = strstr(raw, "48;2;70;90;130m");
    out[0] = '\0';
    if (!at) return;
    at = strchr(at, 'm') + 1;
    size_t n = 0;
    while (*at && *at != '\x1b' && n + 1 < cap) out[n++] = *at++;
    while (n > 0 && out[n - 1] == ' ') n--;
    out[n] = '\0';
}

static void test_selection_highlight(void) {
    Fx x;
    REQUIRE(fx_open(&x, P_SPLIT));
    model_set_layout(&x.m, true, 0);
    Scr s;
    Selection sl = sel(1, 3, 4, 5, 3); /* right panel, from "line here" to "bran" */
    Opt o = {.truecolor = true, .sel = &sl};
    draw(&x.m, &x.p, 14, 100, o, &s);
    CHECK(scr_geometry_ok(&s, 14, 100));
    const char *SELC = "48;2;70;90;130";
    CHECK(strstr(s.raw[3].data, SELC) == NULL);               /* context row above: not selected */
    CHECK(strstr(s.raw[4].data, SELC) != NULL);               /* the pair */
    CHECK(strstr(s.raw[5].data, SELC) != NULL);               /* the whole added row */
    CHECK(strstr(s.raw[6].data, SELC) != NULL);               /* the last row, partly */
    CHECK(strstr(s.raw[7].data, SELC) == NULL);               /* the row after the selection */
    /* exactly the selected columns carry the color */
    char text[128];
    highlighted(s.raw[4].data, text, sizeof text);
    CHECK(strcmp(text, "line here") == 0);
    highlighted(s.raw[5].data, text, sizeof text);
    CHECK(strcmp(text, "brand new first") == 0);
    highlighted(s.raw[6].data, text, sizeof text);
    CHECK(strcmp(text, "bran") == 0);
    /* the left half of the pair is not highlighted: the style appears once, after the gutter */
    const char *first = strstr(s.raw[4].data, SELC);
    const char *old = strstr(s.raw[4].data, "old");
    REQUIRE(old != NULL);
    CHECK(first > old);
    /* the text is unchanged by the highlight */
    CHECK(has(&s, 5, "new line here") && has(&s, 6, "brand new first") && has(&s, 7, "brand new second"));
    scr_free(&s);

    /* no selection: none of it */
    o.sel = NULL;
    draw(&x.m, &x.p, 14, 100, o, &s);
    for (int r = 1; r <= 14; r++) CHECK(strstr(s.raw[r - 1].data, SELC) == NULL);
    scr_free(&s);
    sl.active = false;
    o.sel = &sl;
    draw(&x.m, &x.p, 14, 100, o, &s);
    for (int r = 1; r <= 14; r++) CHECK(strstr(s.raw[r - 1].data, SELC) == NULL);
    scr_free(&s);

    /* a selection scrolled out of view highlights nothing */
    sl = sel(1, 3, 0, 3, 5);
    o.sel = &sl;
    o.top = 6;
    draw(&x.m, &x.p, 14, 100, o, &s);
    for (int r = 1; r <= 14; r++) CHECK(strstr(s.raw[r - 1].data, SELC) == NULL);
    scr_free(&s);

    /* mono: reverse video */
    o.top = 0;
    o.mono = true;
    draw(&x.m, &x.p, 14, 100, o, &s);
    CHECK(strstr(s.raw[4].data, "\x1b[0;7m") != NULL);
    CHECK(scr_geometry_ok(&s, 14, 100));
    scr_free(&s);
    fx_close(&x);
}

static void test_selection_highlight_unified(void) {
    Fx x;
    REQUIRE(fx_open(&x, P_SPLIT));
    Scr s;
    Selection sl = sel(0, 3, 4, 3, 7);
    Opt o = {.truecolor = true, .sel = &sl};
    draw(&x.m, &x.p, 14, 100, o, &s);
    CHECK(scr_geometry_ok(&s, 14, 100));
    const char *SELC = "48;2;70;90;130";
    CHECK(strstr(s.raw[4].data, SELC) != NULL);
    CHECK(strstr(s.raw[3].data, SELC) == NULL && strstr(s.raw[5].data, SELC) == NULL);
    /* the line numbers keep their own look */
    const char *at = strstr(s.raw[4].data, SELC);
    CHECK(at > strstr(s.raw[4].data, "old")); /* after the text starts */
    CHECK(has(&s, 5, "old line here"));
    scr_free(&s);
    fx_close(&x);
}

static void test_selection_highlight_wrapped(void) {
    char *text = long_patch(100, 100);
    Fx x;
    REQUIRE(fx_open(&x, text));
    model_set_layout(&x.m, false, 40);
    Selection sl = sel(0, 2, 30, 3, 50); /* the end of the first part and the start of the second */
    Scr s;
    Opt o = {.truecolor = true, .sel = &sl};
    draw(&x.m, &x.p, 20, 45, o, &s);
    const char *SELC = "48;2;70;90;130";
    CHECK(scr_geometry_ok(&s, 20, 45));
    CHECK(strstr(s.raw[3].data, SELC) != NULL && strstr(s.raw[4].data, SELC) != NULL);
    CHECK(strstr(s.raw[5].data, SELC) == NULL);
    scr_free(&s);
    fx_close(&x);
    free(text);
}

/* ---- keys and the mouse in the navigation ---- */

typedef struct {
    Fx x;
    Nav n;
} Nx;

static int nx_open(Nx *z, const char *text, bool split) {
    if (!fx_open(&z->x, text)) return 0;
    nav_init(&z->n, 1);
    z->n.patch = &z->x.p;
    if (split) {
        z->n.split = true;
        model_set_layout(&z->x.m, true, 0);
    }
    return 1;
}

static bool key(Nx *z, KeyType t, uint32_t ch) {
    Key k = {t, ch, 0, 0};
    return nav_key(&z->n, k, &z->x.m, 20, 100);
}

static void mouse(Nx *z, uint32_t ev, int x, int y) {
    Key k = {KEY_MOUSE, ev, x, y};
    nav_key(&z->n, k, &z->x.m, 20, 100);
}

static void test_nav_toggles(void) {
    Nx z;
    REQUIRE(nx_open(&z, P_SPLIT, false));
    CHECK(!z.n.split && !z.n.wrap && !z.n.mouse);
    key(&z, KEY_CHAR, 's');
    CHECK(z.n.split && strstr(z.n.status, "Side-by-side on") != NULL);
    key(&z, KEY_CHAR, 'w');
    CHECK(z.n.wrap && strstr(z.n.status, "wrapping on") != NULL);
    key(&z, KEY_CHAR, 'm');
    CHECK(z.n.mouse && strstr(z.n.status, "Mouse on") != NULL);
    key(&z, KEY_CHAR, 's');
    key(&z, KEY_CHAR, 'w');
    key(&z, KEY_CHAR, 'm');
    CHECK(!z.n.split && !z.n.wrap && !z.n.mouse);
    CHECK(strstr(z.n.status, "Mouse off") != NULL);
    /* the toggles never change the shown file */
    CHECK(z.n.file == 0 && z.n.top == 0);
    fx_close(&z.x);
}

static void test_nav_scroll_in_split(void) {
    Nx z;
    REQUIRE(nx_open(&z, P_SPLIT, true));
    /* 7 screen rows, a body of 18: nothing to scroll */
    key(&z, KEY_CHAR, 'j');
    CHECK(z.n.top == 0);
    CHECK(render_max_top(&z.x.m, 20) == 0);
    /* a short screen: the limit counts screen rows, not model rows */
    Key k = {KEY_CHAR, 'G', 0, 0};
    nav_key(&z.n, k, &z.x.m, 5, 100); /* body of 3 */
    CHECK(z.n.top == model_view_len(&z.x.m) - 3);
    CHECK(model_view_len(&z.x.m) < z.x.m.rows.len);
    fx_close(&z.x);
}

static void test_nav_hunk_jumps_in_split(void) {
    static const char P[] = HDR
        "@@ -1,2 +1,3 @@\n a\n-total = 1;\n+total = 2;\n+added;\n@@ -20,2 +21,3 @@\n x\n-total = 3;\n+total = 4;\n+more;\n";
    Nx z;
    REQUIRE(nx_open(&z, P, true));
    /* screen rows: 0 wave 1 @@ 2 a 3 b/B 4 +c 5 wave 6 @@ 7 x 8 y/Y 9 +z */
    CHECK(model_view_len(&z.x.m) == 10);
    Key k = {KEY_CHAR, '}', 0, 0};
    nav_key(&z.n, k, &z.x.m, 8, 100); /* body of 6, max top 4 */
    CHECK(z.n.top == 4); /* the next hunk's wave row, held back by the end of the diff */
    k.ch = '{';
    nav_key(&z.n, k, &z.x.m, 8, 100);
    CHECK(z.n.top == 0);
    nav_key(&z.n, k, &z.x.m, 8, 100);
    CHECK(z.n.top == 0);
    fx_close(&z.x);
}

static void test_nav_search_in_split(void) {
    Nx z;
    REQUIRE(nx_open(&z, P_SPLIT, true));
    memcpy(z.n.query, "second", 7);
    z.n.query_len = 6;
    key(&z, KEY_CHAR, 'n');
    /* the match is row 6 of the model, screen row 5: a short screen must show it */
    Key k = {KEY_CHAR, 'n', 0, 0};
    z.n.top = 0;
    nav_key(&z.n, k, &z.x.m, 6, 100); /* body of 4: screen rows 0..3 */
    size_t body = 4;
    CHECK(z.n.hit == 6);
    CHECK(z.n.top <= 5 && 5 < z.n.top + body);
    CHECK(!z.n.top_is_row);
    fx_close(&z.x);
}

static void test_nav_search_other_file(void) {
    static const char P[] =
        HDR "@@ -1 +1 @@\n-a\n+b\n"
        "diff --git a/g.txt b/g.txt\n--- a/g.txt\n+++ b/g.txt\n@@ -1 +1 @@\n-needle old\n+needle new\n";
    Fx x;
    REQUIRE(fx_open(&x, P));
    Nav n;
    nav_init(&n, x.p.files.len);
    n.patch = &x.p;
    n.split = true;
    model_set_layout(&x.m, true, 0);
    memcpy(n.query, "needle", 7);
    n.query_len = 6;
    n.scope_all = true;
    Key k = {KEY_CHAR, 'n', 0, 0};
    bool changed = nav_key(&n, k, &x.m, 20, 100);
    CHECK(changed && n.file == 1);
    CHECK(n.top_is_row); /* the caller turns the row into a screen row for the new layout */
    model_free(&x.m);
    model_build(&x.m, &x.p, vec_at(&x.p.files, 1));
    model_set_layout(&x.m, true, 0);
    size_t top = model_view_of_row(&x.m, n.top);
    CHECK(top < model_view_len(&x.m));
    model_free(&x.m);
    model_build(&x.m, &x.p, vec_at(&x.p.files, 0)); /* so fx_close frees a model */
    fx_close(&x);
}

static void test_mouse_select(void) {
    Nx z;
    REQUIRE(nx_open(&z, P_SPLIT, true));
    /* press in the right panel on "new line here" (screen row 3 = terminal row 5), drag, release */
    mouse(&z, MOUSE_PRESS, 56, 5);
    CHECK(z.n.dragging && !z.n.sel.active); /* nothing is selected before the mouse moves */
    mouse(&z, MOUSE_DRAG, 62, 7);
    CHECK(z.n.sel.active && z.n.sel.panel == 1);
    CHECK(z.n.sel.av == 3 && z.n.sel.ac == 3);
    CHECK(z.n.sel.cv == 5 && z.n.sel.cc == 9);
    CHECK(!z.n.copy);
    mouse(&z, MOUSE_RELEASE, 62, 7);
    CHECK(z.n.copy && !z.n.dragging && z.n.sel.active);
    SELECTS(&z.x.m, &z.n.sel, " line here\nbrand new first\nbrand new ");

    /* the next key drops it */
    key(&z, KEY_CHAR, 'j');
    CHECK(!z.n.sel.active && !z.n.dragging);
    fx_close(&z.x);
}

static void test_mouse_stays_in_its_panel(void) {
    Nx z;
    REQUIRE(nx_open(&z, P_SPLIT, true));
    mouse(&z, MOUSE_PRESS, 3, 5); /* left panel */
    mouse(&z, MOUSE_DRAG, 90, 7); /* far into the right panel */
    CHECK(z.n.sel.panel == 0);
    mouse(&z, MOUSE_RELEASE, 90, 7);
    char *got = selected(&z.x.m, &z.n.sel);
    CHECK(strstr(got, "new") == NULL || strstr(got, "old line here") != NULL);
    CHECK(strstr(got, "brand") == NULL); /* the added rows have nothing on the left */
    free(got);
    fx_close(&z.x);
}

static void test_mouse_drag_over_the_numbers(void) {
    Nx z;
    REQUIRE(nx_open(&z, P_SPLIT, true));
    /* the pointer is between the panels: the selection runs to the end of its own panel's text */
    mouse(&z, MOUSE_PRESS, 3, 5);
    mouse(&z, MOUSE_DRAG, 49, 5);
    mouse(&z, MOUSE_RELEASE, 49, 5);
    CHECK(z.n.sel.panel == 0 && z.n.copy);
    SELECTS(&z.x.m, &z.n.sel, "ld line here");
    /* and over the empty edge column the other way */
    mouse(&z, MOUSE_PRESS, 56, 5);
    mouse(&z, MOUSE_DRAG, 100, 5);
    mouse(&z, MOUSE_RELEASE, 100, 5);
    SELECTS(&z.x.m, &z.n.sel, " line here");
    fx_close(&z.x);
}

static void test_mouse_click_and_misses(void) {
    Nx z;
    REQUIRE(nx_open(&z, P_SPLIT, true));
    /* a click without moving selects nothing and copies nothing */
    mouse(&z, MOUSE_PRESS, 3, 5);
    mouse(&z, MOUSE_RELEASE, 3, 5);
    CHECK(!z.n.copy && !z.n.sel.active && !z.n.dragging);
    /* a drag that ends where it began is a click too */
    mouse(&z, MOUSE_PRESS, 3, 5);
    mouse(&z, MOUSE_DRAG, 3, 5);
    mouse(&z, MOUSE_RELEASE, 3, 5);
    CHECK(!z.n.copy && !z.n.sel.active);
    /* presses on the header, the bottom bar, the line numbers, the margins, an empty side, the wave */
    int xy[][2] = {{3, 1}, {3, 20}, {49, 5}, {1, 5}, {3, 6}, {10, 2}, {100, 5}, {200, 200}, {0, 0}};
    for (size_t i = 0; i < sizeof xy / sizeof xy[0]; i++) {
        mouse(&z, MOUSE_PRESS, xy[i][0], xy[i][1]);
        CHECK(!z.n.dragging);
        mouse(&z, MOUSE_DRAG, 60, 6);
        CHECK(!z.n.sel.active);
        mouse(&z, MOUSE_RELEASE, 60, 6);
        CHECK(!z.n.copy);
    }
    /* a drag or release with no press before it does nothing */
    mouse(&z, MOUSE_DRAG, 60, 6);
    mouse(&z, MOUSE_RELEASE, 60, 6);
    CHECK(!z.n.sel.active && !z.n.copy);
    /* a new press replaces an earlier selection */
    mouse(&z, MOUSE_PRESS, 3, 5);
    mouse(&z, MOUSE_DRAG, 10, 5);
    mouse(&z, MOUSE_RELEASE, 10, 5);
    CHECK(z.n.sel.active && z.n.copy);
    z.n.copy = false;
    mouse(&z, MOUSE_PRESS, 56, 7);
    CHECK(!z.n.sel.active);
    fx_close(&z.x);
}

static void test_mouse_wheel_and_edges(void) {
    static const char P[] = HDR
        "@@ -1,2 +1,3 @@\n a\n-total = 1;\n+total = 2;\n+added;\n@@ -20,2 +21,3 @@\n x\n-total = 3;\n+total = 4;\n+more;\n";
    Nx z;
    REQUIRE(nx_open(&z, P, true));
    Key k = {KEY_MOUSE, MOUSE_WHEEL_DOWN, 5, 5};
    nav_key(&z.n, k, &z.x.m, 8, 100); /* body of 6, max top 4 */
    CHECK(z.n.top == 3);
    nav_key(&z.n, k, &z.x.m, 8, 100);
    CHECK(z.n.top == 4); /* held at the end */
    k.ch = MOUSE_WHEEL_UP;
    nav_key(&z.n, k, &z.x.m, 8, 100);
    CHECK(z.n.top == 1);
    nav_key(&z.n, k, &z.x.m, 8, 100);
    CHECK(z.n.top == 0);

    /* dragging below the text scrolls it and extends the selection */
    z.n.top = 0;
    k = (Key){KEY_MOUSE, MOUSE_PRESS, 3, 4}; /* screen row 2: "a" */
    nav_key(&z.n, k, &z.x.m, 8, 100);
    k = (Key){KEY_MOUSE, MOUSE_DRAG, 3, 8}; /* the bottom bar */
    nav_key(&z.n, k, &z.x.m, 8, 100);
    CHECK(z.n.top == 1 && z.n.sel.active);
    CHECK(z.n.sel.cv == 6);
    k = (Key){KEY_MOUSE, MOUSE_DRAG, 3, 1}; /* the header */
    nav_key(&z.n, k, &z.x.m, 8, 100);
    CHECK(z.n.top == 0 && z.n.sel.cv == 0);
    fx_close(&z.x);
}

static void test_mouse_ignored_in_other_modes(void) {
    Nx z;
    REQUIRE(nx_open(&z, P_SPLIT, true));
    key(&z, KEY_CHAR, '?');
    CHECK(z.n.mode == NAV_HELP);
    mouse(&z, MOUSE_PRESS, 3, 5);
    mouse(&z, MOUSE_WHEEL_DOWN, 3, 5);
    CHECK(z.n.mode == NAV_HELP && !z.n.dragging && z.n.top == 0); /* a click does not close the help */
    key(&z, KEY_CHAR, 'x');
    CHECK(z.n.mode == NAV_VIEW);

    key(&z, KEY_CHAR, '/');
    CHECK(z.n.mode == NAV_SEARCH);
    key(&z, KEY_CHAR, 'a');
    mouse(&z, MOUSE_PRESS, 3, 5);
    CHECK(z.n.mode == NAV_SEARCH && z.n.input_len == 1 && !z.n.dragging);
    key(&z, KEY_ESC, 0);

    key(&z, KEY_CHAR, 'f');
    CHECK(z.n.mode == NAV_PICK);
    mouse(&z, MOUSE_PRESS, 3, 5);
    CHECK(z.n.mode == NAV_PICK && !z.n.dragging);
    fx_close(&z.x);
}

static void test_mouse_unified_and_wrapped(void) {
    Nx z;
    REQUIRE(nx_open(&z, P_SPLIT, false));
    /* unified: the text starts after the numbers (column 6) */
    mouse(&z, MOUSE_PRESS, 6, 5);  /* del row */
    mouse(&z, MOUSE_DRAG, 10, 6);  /* add row */
    mouse(&z, MOUSE_RELEASE, 10, 6);
    CHECK(z.n.copy);
    SELECTS(&z.x.m, &z.n.sel, "old line here\nnew l");
    fx_close(&z.x);

    char *text = long_patch(100, 100);
    REQUIRE(nx_open(&z, text, false));
    model_set_layout(&z.x.m, false, render_wrap_cols(&z.x.m, false, 100));
    z.n.wrap = true;
    /* the removed line is wrapped over two screen rows (95 columns each) */
    mouse(&z, MOUSE_PRESS, 6, 4);
    mouse(&z, MOUSE_DRAG, 8, 5);
    mouse(&z, MOUSE_RELEASE, 8, 5);
    char *got = selected(&z.x.m, &z.n.sel);
    CHECK(strchr(got, '\n') == NULL && strlen(got) == 98);
    free(got);
    fx_close(&z.x);
    free(text);
}

/* ---- many random layouts ---- */

static void test_random_layouts(void) {
    static const char *const LINES[] = {"alpha beta", "gamma delta epsilon zeta", "x", "", "return count;",
                                        "int total = compute(items, 10);", "\tindented", "caf\xc3\xa9 \xe6\x97\xa5\xe6\x9c\xac",
                                        "a very long line that goes on and on and on and on and on and on and on and on"};
    enum { NL = sizeof LINES / sizeof LINES[0] };
    g_rng = 20240601u;
    for (int iter = 0; iter < 400; iter++) {
        Buf b;
        buf_init(&b);
        buf_puts(&b, HDR);
        size_t hunks = 1 + rnd() % 3;
        size_t old_start = 1;
        for (size_t h = 0; h < hunks; h++) {
            size_t nlines = 1 + rnd() % 12;
            char kinds[16];
            size_t olds = 0, news = 0;
            for (size_t i = 0; i < nlines; i++) {
                uint32_t k = rnd() % 3;
                kinds[i] = k == 0 ? ' ' : k == 1 ? '-' : '+';
                if (k != 2) olds++;
                if (k != 1) news++;
            }
            char hdr[64];
            snprintf(hdr, sizeof hdr, "@@ -%zu,%zu +%zu,%zu @@\n", old_start, olds, old_start, news);
            buf_puts(&b, hdr);
            for (size_t i = 0; i < nlines; i++) {
                buf_putc(&b, kinds[i]);
                const char *l = LINES[rnd() % NL];
                buf_append(&b, l, strlen(l));
                buf_putc(&b, '\n');
            }
            old_start += 100;
        }
        Fx x;
        if (!fx_open(&x, b.data)) {
            buf_free(&b);
            continue;
        }
        buf_free(&b);

        bool split = rnd() & 1;
        int cols = (int)(1 + rnd() % 130);
        size_t wrap = rnd() % 3 == 0 ? 0 : render_wrap_cols(&x.m, split, cols);
        model_set_layout(&x.m, split, wrap);

        /* every text row is on the screen exactly once (its first part) */
        if (x.m.view_on) {
            size_t *count = xcalloc(x.m.rows.len + 1, sizeof *count);
            for (size_t v = 0; v < x.m.view.len; v++) {
                const ViewRow *vr = vrow(&x.m, v);
                CHECK(vr->l == NONE || vr->l < x.m.rows.len);
                CHECK(vr->r == NONE || vr->r < x.m.rows.len);
                CHECK(vr->l != NONE || vr->r != NONE);
                if (vr->part != 0) {
                    CHECK(v > 0 && vrow(&x.m, v - 1)->l == vr->l && vrow(&x.m, v - 1)->r == vr->r);
                    CHECK(vrow(&x.m, v - 1)->part + 1 == vr->part);
                    continue;
                }
                if (vr->l != NONE) count[vr->l]++;
                if (vr->r != NONE && vr->r != vr->l) count[vr->r]++;
            }
            for (size_t r = 0; r < x.m.rows.len; r++) CHECK(count[r] == 1);
            free(count);
            for (size_t r = 0; r < x.m.rows.len; r++) {
                size_t v = model_view_of_row(&x.m, r);
                CHECK(v < x.m.view.len && vrow(&x.m, v)->part == 0);
            }
        }

        /* any selection draws a well-formed frame and yields plain text */
        for (int rep = 0; rep < 4; rep++) {
            size_t views = model_view_len(&x.m);
            Selection sl = sel((int)(rnd() % 2), rnd() % (views + 2), rnd() % 150, rnd() % (views + 2), rnd() % 150);
            Scr s;
            int rows = (int)(1 + rnd() % 30);
            Opt o = {.truecolor = rnd() & 1, .mono = rnd() % 4 == 0, .top = rnd() % (views + 1), .left = rnd() % 20, .sel = &sl};
            if (x.m.wrap) o.left = 0;
            draw(&x.m, &x.p, rows, cols, o, &s);
            CHECK(scr_geometry_ok(&s, rows, cols));
            scr_free(&s);
            Buf t;
            buf_init(&t);
            render_selection_text(&x.m, &sl, &t);
            for (size_t i = 0; i < t.len; i++) CHECK((unsigned char)t.data[i] >= 0x20 || t.data[i] == '\n' || (unsigned char)t.data[i] >= 0x80);
            buf_free(&t);
        }
        fx_close(&x);
    }
}

int main(void) {
    printf("test_split\n");
    test_view_alignment();
    test_alignment_cases();
    test_conversions();
    test_empty_model();
    test_wrap_parts();
    test_wrap_split_takes_the_taller_side();
    test_layout();
    test_max_left();
    test_frame_split();
    test_frame_mono();
    test_frame_geometry_everywhere();
    test_frame_wrapped();
    test_hit();
    test_hit_wrapped();
    test_selection_text_unified();
    test_selection_text_split();
    test_selection_text_wrapped();
    test_selection_text_safe();
    test_selection_highlight();
    test_selection_highlight_unified();
    test_selection_highlight_wrapped();
    test_nav_toggles();
    test_nav_scroll_in_split();
    test_nav_hunk_jumps_in_split();
    test_nav_search_in_split();
    test_nav_search_other_file();
    test_mouse_select();
    test_mouse_stays_in_its_panel();
    test_mouse_drag_over_the_numbers();
    test_mouse_click_and_misses();
    test_mouse_wheel_and_edges();
    test_mouse_ignored_in_other_modes();
    test_mouse_unified_and_wrapped();
    test_random_layouts();
    TEST_DONE();
}
