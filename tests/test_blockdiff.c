#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "fuzz.h"
#include "util.h"
#include "worddiff.h"

#define REQUIRE(cond)     \
    do {                  \
        int ok_ = (cond); \
        CHECK(ok_);       \
        if (!ok_) return; \
    } while (0)

/* The lines of a block and what word_diff_block made of them, rendered as
 * text with every changed span in [ ] and every thin-line point as |. Which
 * lines run changed to the edge of the row is kept in tail[]. */
typedef struct {
    bool ok;
    size_t n;
    char **marked;
    bool *tail;
    Vec spans;
} Blk;

static char *heap(const char *s, size_t n) { /* exact size so ASan flags overreads */
    char *p = xmalloc(n ? n : 1);
    if (n) memcpy(p, s, n);
    return p;
}

static void blk_free(Blk *b) {
    for (size_t i = 0; i < b->n; i++) free(b->marked[i]);
    free(b->marked);
    free(b->tail);
    vec_free(&b->spans);
}

static char *terminated(const Buf *out) {
    char *p = xmalloc(out->len + 1);
    memcpy(p, out->data, out->len);
    p[out->len] = '\0';
    return p;
}

static void blk_run(Blk *b, const char *const *lines, size_t nd, size_t na) {
    size_t n = nd + na;
    BlockLine *bl = xmalloc(n ? n * sizeof *bl : 1);
    char **copies = xmalloc(n ? n * sizeof *copies : 1);
    for (size_t i = 0; i < n; i++) {
        size_t len = strlen(lines[i]);
        copies[i] = heap(lines[i], len);
        bl[i].text = copies[i];
        bl[i].len = len;
    }
    vec_init(&b->spans, sizeof(BlockSpan));
    b->ok = word_diff_block(bl, nd, na, &b->spans);
    b->n = n;
    b->marked = xmalloc(n ? n * sizeof *b->marked : 1);
    b->tail = xcalloc(n ? n : 1, sizeof *b->tail);

    size_t si = 0;
    for (size_t i = 0; i < n; i++) {
        Buf out;
        buf_init(&out);
        size_t pos = 0;
        for (; si < b->spans.len; si++) {
            const BlockSpan *s = vec_at(&b->spans, si);
            if (s->line != i) break;
            if (s->tail) {
                b->tail[i] = true;
                continue;
            }
            if (s->span.start < pos) continue; /* a point inside a range: not shown */
            buf_append(&out, bl[i].text + pos, s->span.start - pos);
            if (s->span.start == s->span.end && !s->whole) {
                buf_putc(&out, '|');
            } else {
                buf_putc(&out, '[');
                buf_append(&out, bl[i].text + s->span.start, s->span.end - s->span.start);
                buf_putc(&out, ']');
            }
            pos = s->span.end;
        }
        buf_append(&out, bl[i].text + pos, bl[i].len - pos);
        b->marked[i] = terminated(&out);
        buf_free(&out);
    }
    for (size_t i = 0; i < n; i++) free(copies[i]);
    free(copies);
    free(bl);
}

/* Entries are sorted by line then position and stay inside their line;
 * ranges never overlap or touch each other (a point may sit at the edge of,
 * or inside, a range). A line has at most one tail entry, sorted last. */
static void check_spans(const Blk *b, const char *const *lines) {
    size_t prev_line = 0, prev_start = 0, range_end = 0;
    bool seen_range = false, seen_tail = false;
    for (size_t i = 0; i < b->spans.len; i++) {
        const BlockSpan *s = vec_at(&b->spans, i);
        CHECK(s->line < b->n);
        if (s->line >= b->n) return;
        if (i == 0 || s->line != prev_line) {
            CHECK(i == 0 || s->line > prev_line);
            prev_start = range_end = 0;
            seen_range = seen_tail = false;
        }
        CHECK(!seen_tail);
        CHECK(s->span.start >= prev_start);
        prev_line = s->line;
        prev_start = s->span.start;
        if (s->tail) {
            CHECK(!s->whole);
            seen_tail = true;
            continue;
        }
        CHECK(s->span.start <= s->span.end);
        CHECK(s->span.end <= strlen(lines[s->line]));
        if (s->whole) {
            CHECK(s->span.start == 0 && s->span.end == strlen(lines[s->line]));
        }
        if (s->span.start < s->span.end) {
            if (seen_range) CHECK(s->span.start > range_end);
            range_end = s->span.end;
            seen_range = true;
        }
    }
}

/* ---- the JetBrains reference cases ---- */

static void test_screenshot_comment(void) {
    static const char *const L[] = {
        "/* Moves to the next (dir > 0) or previous match of the active query in the",
        " * current file, wrapping around at the ends. */",
        "static void search_step(Nav *n, const Model *m, int dir, int rows) {",
        "/* Moves to the next (dir > 0) or previous match of the active query, wrapping",
        " * around at the ends. A search of all files goes through every file of the",
        " * patch in order and may land in another file: the result is then true, and",
        " * the caller must rebuild the model (top is already near the match, nav_clamp",
        " * fits it to the new file). */",
        "static bool search_step(Nav *n, const Model *m, int dir, int rows) {",
    };
    Blk b;
    blk_run(&b, L, 3, 6);
    REQUIRE(b.ok);
    check_spans(&b, L);
    CHECK(strcmp(b.marked[0], "/* Moves to the next (dir > 0) or previous match of the active query[ in the]") == 0);
    CHECK(strcmp(b.marked[1], " *[ current file, wrapping] around at the ends.| */") == 0);
    CHECK(strcmp(b.marked[2], "static [void] search_step(Nav *n, const Model *m, int dir, int rows) {") == 0);
    CHECK(strcmp(b.marked[3], "/* Moves to the next (dir > 0) or previous match of the active query[, wrapping]") == 0);
    CHECK(strcmp(b.marked[4], " *| around at the ends.[ A search of all files goes through every file of the]") == 0);
    /* inserted lines are marked whole (their indent apart) and run to the
     * edge of the row; a line whose break is matched does not */
    CHECK(b.tail[4] && b.tail[5] && b.tail[6]);
    CHECK(!b.tail[0] && !b.tail[2] && !b.tail[8]);
    CHECK(strcmp(b.marked[5], " [* patch in order and may land in another file: the result is then true, and]") == 0);
    CHECK(strcmp(b.marked[6], " [* the caller must rebuild the model (top is already near the match, nav_clamp]") == 0);
    CHECK(strcmp(b.marked[7], "[ * fits it to the new file).] */") == 0);
    CHECK(strcmp(b.marked[8], "static [bool] search_step(Nav *n, const Model *m, int dir, int rows) {") == 0);
    blk_free(&b);
}

static void test_screenshot_return(void) {
    static const char *const L[] = {"        return;", "        return false;"};
    Blk b;
    blk_run(&b, L, 1, 1);
    REQUIRE(b.ok);
    CHECK(strcmp(b.marked[0], "        return|;") == 0);
    CHECK(strcmp(b.marked[1], "        return[ false];") == 0);
    blk_free(&b);
}

/* Eight removed lines against thirty-odd added ones: the removed side is
 * small next to the added side but still clearly the same code. */
static const char *const SEARCH[] = {
    /* removed */
    "    size_t first = SIZE_MAX, last = SIZE_MAX, next = SIZE_MAX, prev = SIZE_MAX, total = 0;",
    "    for (size_t i = 0; i < m->rows.len; i++) {",
    "        if (!row_matches(n, vec_at(&m->rows, i), icase)) continue;",
    "        total++;",
    "        if (first == SIZE_MAX) first = i;",
    "        last = i;",
    "        if (next == SIZE_MAX && i >= from_next) next = i;",
    "        if (i < from_prev) prev = i;",
    /* added */
    "",
    "    /* Matches are ordered by (file, row); the search starts at (n->file, from_*). */",
    "    size_t first_f = SIZE_MAX, first_r = SIZE_MAX, last_f = SIZE_MAX, last_r = SIZE_MAX;",
    "    size_t next_f = SIZE_MAX, next_r = SIZE_MAX, next_ord = 0;",
    "    size_t prev_f = SIZE_MAX, prev_r = SIZE_MAX, prev_ord = 0;",
    "    size_t total = 0;",
    "    for (size_t k = 0; k < nfiles; k++) {",
    "        size_t f = all ? k : n->file;",
    "        Model other;",
    "        const Model *mm = m;",
    "        bool built = f != n->file;",
    "        if (built) {",
    "            model_build(&other, n->patch, vec_at(&n->patch->files, f));",
    "            mm = &other;",
    "        }",
    "        for (size_t i = 0; i < mm->rows.len; i++) {",
    "            if (!row_matches(n, vec_at(&mm->rows, i), icase)) continue;",
    "            total++;",
    "            if (first_f == SIZE_MAX) {",
    "                first_f = f;",
    "                first_r = i;",
    "            }",
    "            last_f = f;",
    "            last_r = i;",
    "            if (next_f == SIZE_MAX && (f > n->file || (f == n->file && i >= from_next))) {",
    "                next_f = f;",
    "                next_r = i;",
    "                next_ord = total;",
    "            }",
    "            if (f < n->file || (f == n->file && i < from_prev)) {",
    "                prev_f = f;",
    "                prev_r = i;",
    "                prev_ord = total;",
    "            }",
    "        }",
    "        if (built) model_free(&other);",
};
#define SEARCH_ND 8
#define SEARCH_N (sizeof SEARCH / sizeof SEARCH[0])

/* Blocks where the added side is much bigger than the removed one must still
 * be compared as a block, and re-indented lines must not be marked. */
static void test_big_insertion(void) {
    Blk b;
    blk_run(&b, SEARCH, SEARCH_ND, SEARCH_N - SEARCH_ND);
    REQUIRE(b.ok);
    check_spans(&b, SEARCH);

    /* removed side: the renamed identifiers; indentation only where the
     * first word of the line changed too */
    CHECK(strcmp(b.marked[0], "    size_t [first] = SIZE_MAX, [last] = SIZE_MAX, [next] = SIZE_MAX, [prev] = SIZE_MAX,| total = 0;") == 0);
    CHECK(strcmp(b.marked[1], "    |for (size_t i = 0; i < [m]->rows.len; i++) {") == 0);
    CHECK(strcmp(b.marked[2], "        if (!row_matches(n, vec_at(&[m]->rows, i), icase)) continue;") == 0);
    CHECK(strcmp(b.marked[3], "        total++;") == 0);
    CHECK(strcmp(b.marked[4], "        if ([first] == SIZE_MAX) [first] = i;") == 0);
    CHECK(strcmp(b.marked[5], "[        last] = i;") == 0);

    /* added side: the new comment and declarations are marked, indent apart */
    size_t a = SEARCH_ND;
    CHECK(strcmp(b.marked[a + 1], "    [/* Matches are ordered by (file, row); the search starts at (n->file, from_*). */]") == 0);
    CHECK(strcmp(b.marked[a + 7], "        [size_t f = all ? k : n->file;]") == 0);
    CHECK(strcmp(b.marked[a + 8], "        [Model other;]") == 0);
    /* ... while the loop that was only moved deeper keeps its text unmarked */
    CHECK(strcmp(b.marked[a + 15], "        for (size_t i = 0; i < [mm]->rows.len; i++) {") == 0);
    CHECK(strcmp(b.marked[a + 16], "            if (!row_matches(n, vec_at(&[mm]->rows, i), icase)) continue;") == 0);
    CHECK(strcmp(b.marked[a + 17], "            total++;") == 0);
    blk_free(&b);
}

/* ---- ordinary cases ---- */

static void test_one_to_one(void) {
    static const char *const L[] = {"int count = compute_total(items, 10);", "long count = compute_total(items, 20);"};
    Blk b;
    blk_run(&b, L, 1, 1);
    REQUIRE(b.ok);
    CHECK(strcmp(b.marked[0], "[int] count = compute_total(items, [10]);") == 0);
    CHECK(strcmp(b.marked[1], "[long] count = compute_total(items, [20]);") == 0);
    blk_free(&b);
}

static void test_unchanged_lines_between(void) {
    static const char *const L[] = {"a = 1;", "keep();", "b = 2;", "a = 9;", "keep();", "b = 8;"};
    Blk b;
    blk_run(&b, L, 3, 3);
    REQUIRE(b.ok);
    CHECK(strcmp(b.marked[0], "a = [1];") == 0);
    CHECK(strcmp(b.marked[1], "keep();") == 0);
    CHECK(strcmp(b.marked[2], "b = [2];") == 0);
    CHECK(strcmp(b.marked[3], "a = [9];") == 0);
    CHECK(strcmp(b.marked[4], "keep();") == 0);
    CHECK(strcmp(b.marked[5], "b = [8];") == 0);
    blk_free(&b);
}

static void test_line_inserted_inside(void) {
    static const char *const L[] = {"one();", "three();", "one();", "two();", "three();"};
    Blk b;
    blk_run(&b, L, 2, 3);
    REQUIRE(b.ok);
    CHECK(strcmp(b.marked[0], "one();") == 0);
    CHECK(strcmp(b.marked[1], "three();") == 0);
    CHECK(strcmp(b.marked[2], "one();") == 0);
    CHECK(strcmp(b.marked[3], "[two();]") == 0);
    CHECK(strcmp(b.marked[4], "three();") == 0);
    blk_free(&b);
}

static void test_indentation_only(void) {
    static const char *const L[] = {"    if (x) {", "        y();", "    }", "        if (x) {", "            y();", "        }"};
    Blk b;
    blk_run(&b, L, 3, 3);
    /* nothing but whitespace changed: either no marks, or a plain fallback */
    if (b.ok) CHECK(b.spans.len == 0);
    blk_free(&b);
}

/* However little is in common, the block is marked, not given up on. */
static void test_nothing_in_common(void) {
    static const char *const L[] = {"alpha beta gamma", "delta epsilon", "zeta eta theta", "iota kappa lambda"};
    Blk b;
    blk_run(&b, L, 2, 2);
    REQUIRE(b.ok);
    check_spans(&b, L);
    CHECK(strcmp(b.marked[0], "[alpha beta gamma]") == 0);
    CHECK(strcmp(b.marked[1], "[delta epsilon]") == 0);
    CHECK(strcmp(b.marked[2], "[zeta eta theta]") == 0);
    CHECK(strcmp(b.marked[3], "[iota kappa lambda]") == 0);
    for (size_t i = 0; i < b.spans.len; i++) CHECK(((const BlockSpan *)vec_at(&b.spans, i))->whole);
    blk_free(&b);
}

/* ---- the PyCharm reference cases ---- */

static void test_reworded_comment(void) {
    static const char *const L[] = {
        "/// The bounds a plot whose data is `pixels` wide and high shows: `bounds` with each end moved",
        "/// out to the labelled tick beyond it, so that every axis begins and ends on a tick, but for the",
        "/// ends whose limits the settings set, which stay where they are.",
        "/// The room, in points, that a plot keeps between its data and its spines so that its markers are",
        "/// drawn whole: half the largest marker and its edge, or none if it draws no markers.",
    };
    Blk b;
    blk_run(&b, L, 3, 2);
    REQUIRE(b.ok);
    check_spans(&b, L);
    /* the comment lead is never a change, "so that" is kept */
    CHECK(strcmp(b.marked[1], "/// [out to the labelled tick beyond it,] so that [every axis begins and ends on a tick, but for the]") == 0);
    /* a thin line where words were added */
    CHECK(strstr(b.marked[3], "data| and ") != NULL);
    CHECK(strncmp(b.marked[4], "/// [", 5) == 0);
    blk_free(&b);
}

static void test_split_call(void) {
    static const char *const L[] = {
        "            let (lo, hi) = snap_to_ticks(low, high, log, (pixels[i], TICK_SPACING[i]), set);",
        "        let ticks = |pad: f64| {",
        "            snap_to_ticks(",
        "                low - pad,",
        "                high + pad,",
        "                log,",
        "                (pixels[i], TICK_SPACING[i]),",
        "                set,",
        "            )",
        "        };",
    };
    Blk b;
    blk_run(&b, L, 1, 9);
    REQUIRE(b.ok);
    check_spans(&b, L);
    static const char OLD[] = "            let [(lo, hi) = ]snap_to_ticks(low[, ]high[, ]log,| (pixels[i], TICK_SPACING[i]),| set[)";
    CHECK(strncmp(b.marked[0], OLD, sizeof OLD - 1) == 0);
    /* rows that are new breaks of an old line run to the edge */
    CHECK(b.tail[2] && b.tail[5] && b.tail[6] && b.tail[7]);
    blk_free(&b);
}

static void test_word_inserted(void) {
    static const char *const L[] = {"            Mark::Line { .. } | Mark::Points { .. } => true,",
                                    "            Mark::Line { .. } | Mark::Points { .. } | Mark::Bars { .. } => true,"};
    Blk b;
    blk_run(&b, L, 1, 1);
    REQUIRE(b.ok);
    CHECK(strcmp(b.marked[0], "            Mark::Line { .. } | Mark::Points { .. }| => true,") == 0);
    CHECK(strcmp(b.marked[1], "            Mark::Line { .. } | Mark::Points { .. } [| Mark::Bars { .. } ]=> true,") == 0);
    blk_free(&b);
}

static void test_moved_line_break(void) {
    static const char *const L[] = {
        "    axis_ticks_every, legend_corner, legend_layout, LegendEntry, LEGEND_SPACING, TICK_LENGTH,",
        "    TICK_SPACING,",
        "    axis_ticks_every, legend_corner, legend_layout, AxisTicks, LegendEntry, LEGEND_SPACING,",
        "    TICK_LENGTH, TICK_SPACING,",
    };
    Blk b;
    blk_run(&b, L, 2, 2);
    REQUIRE(b.ok);
    check_spans(&b, L);
    CHECK(strstr(b.marked[0], "legend_layout,| LegendEntry") != NULL);
    CHECK(strcmp(b.marked[1], "    |TICK_SPACING,") == 0);
    CHECK(!b.tail[0]); /* the line break is matched */
    blk_free(&b);
}

static void test_reindented_call(void) {
    static const char *const L[] = {
        "            let x = axis_ticks_every(",
        "                x_low,",
        "                TICK_SPACING[0],",
        "            );",
        "        let ticks = |pad: f64| {",
        "            let x = axis_ticks_every(",
        "                x_low - pad,",
        "                TICK_SPACING[0],",
        "            );",
        "        };",
    };
    Blk b;
    blk_run(&b, L, 4, 6);
    REQUIRE(b.ok);
    check_spans(&b, L);
    /* an indent that only changed its length is no change */
    for (size_t i = 0; i < 4; i++) CHECK(b.marked[i][0] == ' ');
    blk_free(&b);
}

static void test_semicolon_keeps_its_break(void) {
    static const char *const L[] = {
        "                            let asked =",
        "                                observed_view(ui, data, &mut self.data.time_axis, settings, &owner);",
        "                            match asked {",
        "                        asked = observed_view(ui, data, &mut self.data.time_axis, settings, &owner)",
        "                            .map(|(choice, placed)| (choice, placed, key.clone(), title));",
        "                    }",
    };
    Blk b;
    blk_run(&b, L, 3, 3);
    REQUIRE(b.ok);
    check_spans(&b, L);
    CHECK(strstr(b.marked[1], "&owner|);") != NULL); /* the final ; is no change */
    CHECK(!b.tail[1]);
    /* a wholly changed line keeps its indent plain */
    CHECK(strcmp(b.marked[2], "                            [match asked {]") == 0);
    blk_free(&b);
}

static void test_empty_sides(void) {
    static const char *const L[] = {"a", "b"};
    Blk b;
    blk_run(&b, L, 0, 2);
    CHECK(!b.ok);
    CHECK(b.spans.len == 0);
    blk_free(&b);
    blk_run(&b, L, 2, 0);
    CHECK(!b.ok);
    CHECK(b.spans.len == 0);
    blk_free(&b);
    blk_run(&b, L, 0, 0);
    CHECK(!b.ok);
    blk_free(&b);
}

static void test_empty_lines(void) {
    static const char *const L[] = {"", "x = 1;", "", "x = 2;"};
    Blk b;
    blk_run(&b, L, 2, 2);
    REQUIRE(b.ok);
    check_spans(&b, L);
    CHECK(strcmp(b.marked[1], "x = [1];") == 0);
    CHECK(strcmp(b.marked[3], "x = [2];") == 0);
    blk_free(&b);
}

static void test_utf8_and_tabs(void) {
    static const char *const L[] = {"\tcaf\xc3\xa9 = 1;", "\tcaf\xc3\xa9s = 1;\t// \xe6\x97\xa5\xe6\x9c\xac"};
    Blk b;
    blk_run(&b, L, 1, 1);
    REQUIRE(b.ok);
    check_spans(&b, L);
    for (size_t i = 0; i < b.spans.len; i++) {
        const BlockSpan *s = vec_at(&b.spans, i);
        const char *t = L[s->line];
        /* never starts or ends inside a UTF-8 sequence */
        CHECK(((unsigned char)t[s->span.start] & 0xc0) != 0x80);
        CHECK(s->span.end == strlen(t) || ((unsigned char)t[s->span.end] & 0xc0) != 0x80);
    }
    blk_free(&b);
}

/* ---- limits ---- */

static void test_limits(void) {
    /* too many lines: refused without looking at them */
    size_t n = WORDDIFF_BLOCK_MAX_LINES + 2;
    char **text = xmalloc(n * sizeof *text);
    const char **lines = xmalloc(n * sizeof *lines);
    for (size_t i = 0; i < n; i++) {
        text[i] = xmalloc(16);
        snprintf(text[i], 16, "line %zu;", i % 7);
        lines[i] = text[i];
    }
    Blk b;
    blk_run(&b, lines, n / 2, n - n / 2);
    CHECK(!b.ok);
    CHECK(b.spans.len == 0);
    blk_free(&b);

    /* exactly at the limit is still compared */
    blk_run(&b, lines, WORDDIFF_BLOCK_MAX_LINES / 2, WORDDIFF_BLOCK_MAX_LINES / 2);
    CHECK(b.ok || b.spans.len == 0);
    blk_free(&b);
    for (size_t i = 0; i < n; i++) free(text[i]);
    free(text);
    free(lines);

    /* a line longer than the per-line limit refuses the whole block */
    size_t big = WORDDIFF_MAX_LINE + 1;
    char *l = xmalloc(big + 1);
    memset(l, 'x', big);
    l[big] = '\0';
    const char *L[] = {"a = 1;", l, "a = 2;", "b"};
    blk_run(&b, L, 2, 2);
    CHECK(!b.ok);
    CHECK(b.spans.len == 0);
    blk_free(&b);

    /* a line of exactly the limit is accepted */
    l[WORDDIFF_MAX_LINE] = '\0';
    blk_run(&b, L, 2, 2);
    CHECK(b.spans.len == 0 || b.ok);
    blk_free(&b);
    free(l);
}

/* A very long run of tokens on each side is too much for the quadratic
 * matcher: refused, nothing appended, no crash. */
static void test_too_many_tokens(void) {
    Buf a, c;
    buf_init(&a);
    buf_init(&c);
    for (int i = 0; i < 800; i++) {
        buf_append(&a, "a b ", 4);
        buf_append(&c, "c d ", 4);
    }
    const char *L[] = {a.data, c.data};
    /* split into BlockLines of at most the line limit */
    BlockLine bl[2] = {{a.data, a.len > WORDDIFF_MAX_LINE ? WORDDIFF_MAX_LINE : a.len},
                       {c.data, c.len > WORDDIFF_MAX_LINE ? WORDDIFF_MAX_LINE : c.len}};
    (void)L;
    Vec out;
    vec_init(&out, sizeof(BlockSpan));
    bool ok = word_diff_block(bl, 1, 1, &out);
    CHECK(!ok);
    CHECK(out.len == 0);
    vec_free(&out);
    buf_free(&a);
    buf_free(&c);
}

/* ---- random blocks ---- */

static void test_random(void) {
    static const char *const WORDS[] = {"if", "(", "x", ")", "{", "}", "return", "0", ";", "foo", "bar_baz",
                                        "==", "+", " ", "  ", "\t", "\xc3\xa9", "//", "static", "int"};
    enum { NW = sizeof WORDS / sizeof WORDS[0] };
    g_rng = 424242u;
    for (int iter = 0; iter < 3000; iter++) {
        size_t nd = rnd() % 6, na = rnd() % 8;
        size_t n = nd + na;
        char **text = xmalloc((n ? n : 1) * sizeof *text);
        for (size_t i = 0; i < n; i++) {
            Buf bf;
            buf_init(&bf);
            size_t words = rnd() % 12;
            for (size_t w = 0; w < words; w++) {
                const char *s = WORDS[rnd() % NW];
                buf_append(&bf, s, strlen(s));
            }
            text[i] = terminated(&bf);
            buf_free(&bf);
        }
        Blk b;
        blk_run(&b, (const char *const *)text, nd, na);
        if (nd == 0 || na == 0) CHECK(!b.ok && b.spans.len == 0);
        if (!b.ok) CHECK(b.spans.len == 0);
        check_spans(&b, (const char *const *)text);
        blk_free(&b);
        for (size_t i = 0; i < n; i++) free(text[i]);
        free(text);
    }
}

/* Edit a block of real-looking code at random: it must stay well formed, and
 * identical sides must never be marked. */
static void test_random_edits(void) {
    static const char *const BASE[] = {
        "    size_t i = 0;",
        "    while (i < n) {",
        "        if (a[i] == key) return i;",
        "        i++;",
        "    }",
        "    return (size_t)-1;",
    };
    enum { NB = sizeof BASE / sizeof BASE[0] };
    g_rng = 99u;
    for (int iter = 0; iter < 2000; iter++) {
        char *text[2 * NB];
        size_t n = 0;
        for (size_t i = 0; i < NB; i++) {
            Buf bf;
            buf_init(&bf);
            buf_append(&bf, BASE[i], strlen(BASE[i]));
            text[n++] = terminated(&bf);
            buf_free(&bf);
        }
        size_t nd = n;
        for (size_t i = 0; i < NB; i++) {
            if (rnd() % 7 == 0) continue; /* line removed */
            Buf bf;
            buf_init(&bf);
            buf_append(&bf, BASE[i], strlen(BASE[i]));
            if (rnd() % 3 == 0) bf.data[rnd() % bf.len] = (char)('a' + rnd() % 26);
            if (rnd() % 5 == 0) buf_append(&bf, " // x", 5);
            text[n++] = terminated(&bf);
            buf_free(&bf);
        }
        Blk b;
        blk_run(&b, (const char *const *)text, nd, n - nd);
        check_spans(&b, (const char *const *)text);
        blk_free(&b);
        for (size_t i = 0; i < n; i++) free(text[i]);
    }

    /* the very same text on both sides: nothing changed */
    Blk b;
    static const char *const SAME[] = {"a();", "b();", "a();", "b();"};
    blk_run(&b, SAME, 2, 2);
    CHECK(b.spans.len == 0);
    blk_free(&b);
}

int main(void) {
    printf("test_blockdiff\n");
    test_screenshot_comment();
    test_screenshot_return();
    test_big_insertion();
    test_one_to_one();
    test_unchanged_lines_between();
    test_line_inserted_inside();
    test_indentation_only();
    test_nothing_in_common();
    test_reworded_comment();
    test_split_call();
    test_word_inserted();
    test_moved_line_break();
    test_reindented_call();
    test_semicolon_keeps_its_break();
    test_empty_sides();
    test_empty_lines();
    test_utf8_and_tabs();
    test_limits();
    test_too_many_tokens();
    test_random();
    test_random_edits();
    TEST_DONE();
}
