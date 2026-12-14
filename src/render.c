#include "render.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "search.h"
#include "text.h"
#include "worddiff.h"

typedef struct {
    const char *reset;
    const char *header, *bar, *hunk, *wave, *note;
    const char *ctx_gutter, *add_gutter, *del_gutter;
    const char *ctx_text, *add_text, *del_text;
    const char *mod_gutter, *mod_text; /* rows changed in place (side by side) */
    const char *add_word, *del_word, *mod_word; /* changed words inside a row */
    const char *add_mark, *del_mark, *mod_mark; /* the thin line where the other side has more words */
    const char *match;               /* search matches */
    const char *sel;                 /* selected entry in the file list */
} Theme;

static const Theme THEME_TRUE = {
    .reset = "\x1b[0m",
    .header = "\x1b[0;1;38;2;220;220;220;48;2;60;63;65m",
    .bar = "\x1b[0;7m",
    .hunk = "\x1b[0;38;2;125;150;205;48;2;43;48;66m",
    .wave = "\x1b[0;38;2;110;110;110m",
    .note = "\x1b[0;2m",
    .ctx_gutter = "\x1b[0;38;2;120;120;120m",
    .add_gutter = "\x1b[0;38;2;205;235;212;48;2;34;112;64m",
    .del_gutter = "\x1b[0;38;2;240;205;208;48;2;140;48;56m",
    .ctx_text = "\x1b[0m",
    .add_text = "\x1b[0;38;2;220;220;220;48;2;36;68;46m",
    .del_text = "\x1b[0;38;2;220;220;220;48;2;82;38;42m",
    .mod_gutter = "\x1b[0;38;2;208;222;245;48;2;56;98;160m",
    .mod_text = "\x1b[0;38;2;220;220;220;48;2;38;58;92m",
    .add_word = "\x1b[0;1;38;2;240;240;240;48;2;34;112;64m",
    .del_word = "\x1b[0;1;38;2;240;240;240;48;2;140;48;56m",
    .mod_word = "\x1b[0;1;38;2;240;240;240;48;2;56;98;160m",
    .add_mark = "\x1b[0;38;2;120;220;150;48;2;36;68;46m",
    .del_mark = "\x1b[0;38;2;245;130;135;48;2;82;38;42m",
    .mod_mark = "\x1b[0;38;2;130;175;245;48;2;38;58;92m",
    .match = "\x1b[0;30;48;2;214;178;62m",
    .sel = "\x1b[0;1;38;2;240;240;240;48;2;70;90;130m",
};

static const Theme THEME_256 = {
    .reset = "\x1b[0m",
    .header = "\x1b[0;1;38;5;252;48;5;238m",
    .bar = "\x1b[0;7m",
    .hunk = "\x1b[0;38;5;110;48;5;236m",
    .wave = "\x1b[0;38;5;242m",
    .note = "\x1b[0;2m",
    .ctx_gutter = "\x1b[0;38;5;244m",
    .add_gutter = "\x1b[0;38;5;194;48;5;28m",
    .del_gutter = "\x1b[0;38;5;224;48;5;88m",
    .ctx_text = "\x1b[0m",
    .add_text = "\x1b[0;38;5;252;48;5;22m",
    .del_text = "\x1b[0;38;5;252;48;5;52m",
    .mod_gutter = "\x1b[0;38;5;153;48;5;25m",
    .mod_text = "\x1b[0;38;5;252;48;5;17m",
    .add_word = "\x1b[0;1;38;5;255;48;5;28m",
    .del_word = "\x1b[0;1;38;5;255;48;5;88m",
    .mod_word = "\x1b[0;1;38;5;255;48;5;25m",
    .add_mark = "\x1b[0;38;5;84;48;5;22m",
    .del_mark = "\x1b[0;38;5;210;48;5;52m",
    .mod_mark = "\x1b[0;38;5;111;48;5;17m",
    .match = "\x1b[0;38;5;16;48;5;178m",
    .sel = "\x1b[0;1;38;5;255;48;5;24m",
};

/* No colors: rows are told apart by a sign in the gutter, marks by reverse video. */
static const Theme THEME_MONO = {
    .reset = "\x1b[0m",
    .header = "\x1b[0;1;7m",
    .bar = "\x1b[0;7m",
    .hunk = "\x1b[0;1m",
    .wave = "\x1b[0;2m",
    .note = "\x1b[0;2m",
    .ctx_gutter = "\x1b[0;2m",
    .add_gutter = "\x1b[0;2m",
    .del_gutter = "\x1b[0;2m",
    .ctx_text = "\x1b[0m",
    .add_text = "\x1b[0m",
    .del_text = "\x1b[0m",
    .mod_gutter = "\x1b[0;2m",
    .mod_text = "\x1b[0m",
    .add_word = "\x1b[0;7m",
    .del_word = "\x1b[0;7m",
    .mod_word = "\x1b[0;7m",
    .add_mark = "\x1b[0;1m",
    .del_mark = "\x1b[0;1m",
    .mod_mark = "\x1b[0;1m",
    .match = "\x1b[0;1;7m",
    .sel = "\x1b[0;7m",
};

size_t render_body_rows(int rows) {
    return rows > 2 ? (size_t)(rows - 2) : 0;
}

size_t render_max_top(const Model *m, int rows) {
    size_t h = render_body_rows(rows);
    size_t total = model_view_len(m);
    return total > h ? total - h : 0;
}

size_t render_gutter_width(const Model *m) {
    return m->old_w + m->new_w + 3;
}

void render_layout(const Model *m, bool split, int cols, Layout *out) {
    memset(out, 0, sizeof *out);
    size_t gw = render_gutter_width(m);
    size_t c = cols > 0 ? (size_t)cols : 0;
    out->gw = gw;
    if (!split) {
        if (c > gw) {
            out->n = 1;
            out->p[0].x = gw;
            out->p[0].w = c - gw;
        }
        return;
    }
    /* an empty column at each edge */
    if (c < 2 || c - 2 < gw + 2) return;
    size_t inner = c - 2;
    size_t lw = (inner - gw) / 2, rw = inner - gw - lw;
    out->n = 2;
    out->p[0].x = 1;
    out->p[0].w = lw;
    out->gx = 1 + lw;
    out->p[1].x = 1 + lw + gw;
    out->p[1].w = rw;
}

size_t render_wrap_cols(const Model *m, bool split, int cols) {
    Layout L;
    render_layout(m, split, cols, &L);
    return L.n ? L.p[0].w : 0;
}

size_t render_max_left(const Model *m, int cols) {
    if (m->wrap) return 0; /* wrapped lines never need panning */
    Layout L;
    render_layout(m, m->split, cols, &L);
    if (L.n == 0) return 0;
    size_t text_cols = L.p[0].w;
    return m->max_cols > text_cols ? m->max_cols - text_cols : 0;
}

static void pad(Buf *o, size_t n) {
    for (; n > 0; n--) buf_putc(o, ' ');
}

static void move_to(Buf *o, size_t row) {
    char s[32];
    int k = snprintf(s, sizeof s, "\x1b[%zu;1H", row);
    if (k > 0 && (size_t)k < sizeof s) buf_append(o, s, (size_t)k);
}

/* ASCII-only literal, clipped to cols; returns the columns used. */
static size_t put_ascii(Buf *o, const char *s, size_t cols) {
    size_t n = strlen(s);
    if (n > cols) n = cols;
    buf_append(o, s, n);
    return n;
}

/* " <pre> <path> ...... <post> " on one line, the path clipped to fit. */
/* The text before and after the path in the header. */
static void title_parts(const FileDiff *f, size_t file_idx, size_t file_count, char *pre, size_t pre_n,
                        char *post, size_t post_n) {
    snprintf(pre, pre_n, " %zu/%zu files   %c  ", file_idx + 1, file_count, diffstatus_letter(f->status));
    snprintf(post, post_n, "  +%zu -%zu ", f->adds, f->dels);
}

/* The path in the header: from x0, w columns. */
static void title_place(const char *pre, const char *path, const char *post, size_t cols, size_t *x0,
                        size_t *w) {
    size_t plen = strlen(pre);
    size_t used = plen < cols ? plen : cols;
    size_t rlen = strlen(post);
    size_t room = cols - used;
    size_t path_cols = room > rlen ? room - rlen : room;
    size_t pw = text_width(path, strlen(path));
    *x0 = used;
    *w = pw < path_cols ? pw : path_cols;
}

/* path_style: the path's own style (with `back` after it), or NULL. */
static void path_line(Buf *o, const char *pre, const char *path, const char *post, size_t cols,
                      const char *path_style, const char *back) {
    size_t used = put_ascii(o, pre, cols);
    size_t rlen = strlen(post);
    size_t room = cols - used;
    size_t path_cols = room > rlen ? room - rlen : room;
    if (path_style) buf_puts(o, path_style);
    used += text_window(o, path, strlen(path), 0, path_cols);
    if (path_style) buf_puts(o, back);
    if (cols >= used + rlen) {
        pad(o, cols - used - rlen);
        buf_puts(o, post);
    } else {
        pad(o, cols - used);
    }
}

static void draw_header(Buf *o, const Theme *t, const RenderView *v, size_t cols) {
    buf_puts(o, t->header);
    if (v->help || (v->picker && v->patch)) {
        char s[64];
        if (v->help) snprintf(s, sizeof s, " Help");
        else snprintf(s, sizeof s, " Files (%zu)", v->patch->files.len);
        size_t used = put_ascii(o, s, cols);
        pad(o, cols - used);
    } else {
        const FileDiff *f = v->model->file;
        char pre[64], post[64];
        title_parts(f, v->file_idx, v->file_count, pre, sizeof pre, post, sizeof post);
        path_line(o, pre, filediff_path(f), post, cols, v->title_sel ? t->sel : NULL, t->header);
    }
    buf_puts(o, t->reset);
}

static void draw_bar(Buf *o, const Theme *t, const RenderView *v, size_t cols) {
    size_t total = model_view_len(v->model);
    size_t h = render_body_rows(v->rows);
    size_t bottom;
    if (!checked_add(v->top, h, &bottom) || bottom > total) bottom = total;
    int pct = total == 0 ? 100 : (int)(100.0 * (double)bottom / (double)total);

    char right[48];
    if (v->help || v->picker) snprintf(right, sizeof right, " READ-ONLY ");
    else snprintf(right, sizeof right, " READ-ONLY  %d%% ", pct);
    size_t rlen = strlen(right);

    Buf left;
    buf_init(&left);
    if (v->typing) {
        if (v->typing_all) buf_puts(&left, "all/");
        else buf_putc(&left, '/');
        buf_append(&left, v->input ? v->input : "", v->input ? v->input_len : 0);
        buf_putc(&left, '_');
    } else if (v->help) {
        buf_puts(&left, " any key closes the help");
    } else if (v->picker) {
        buf_puts(&left, " j/k move   Enter open   Esc close");
    } else if (v->status && v->status[0]) {
        buf_putc(&left, ' ');
        buf_puts(&left, v->status);
    } else {
        buf_puts(&left, " q quit  j/k scroll  [/] file  f files  / find  ? help");
    }

    buf_puts(o, t->bar);
    if (cols > rlen) {
        size_t used = text_window(o, left.data, left.len, 0, cols - rlen);
        pad(o, cols - rlen - used);
        buf_puts(o, right);
    } else {
        size_t used = put_ascii(o, right, cols);
        pad(o, cols - used);
    }
    buf_puts(o, t->reset);
    buf_free(&left);
}

/* The change block a frame is drawing: removed rows followed by added rows,
 * compared as a whole once, however many of its rows are on screen. */
typedef struct {
    bool valid;   /* [first, end) is a block that was looked at */
    size_t first, end;
    bool ok;      /* word marks were found for it */
    bool pure;    /* only removed rows, or only added ones: nothing to compare with */
    Vec spans;    /* BlockSpan; line = model row - first */
} BlockCache;

/* Finds the change block around row idx and compares it. A row that is not
 * in a change of removed and added rows, or in one that is too large, leaves
 * ok false: such rows fall back to their partner row. */
static void block_load(const Model *m, size_t idx, BlockCache *bc) {
    size_t n = m->rows.len;
    const Row *rows = m->rows.data;
    bc->valid = true;
    bc->ok = false;
    bc->pure = false;
    bc->first = idx;
    bc->end = idx + 1;
    bc->spans.len = 0;

    size_t limit = WORDDIFF_BLOCK_MAX_LINES;
    size_t a0 = idx, d0;
    if (rows[idx].kind == ROW_ADD) {
        while (a0 > 0 && rows[a0 - 1].kind == ROW_ADD && idx - a0 <= limit) a0--;
        d0 = a0;
        while (d0 > 0 && rows[d0 - 1].kind == ROW_DEL && idx - d0 <= limit) d0--;
    } else {
        d0 = idx;
        while (d0 > 0 && rows[d0 - 1].kind == ROW_DEL && idx - d0 <= limit) d0--;
        a0 = idx;
    }
    if (rows[idx].kind == ROW_DEL)
        while (a0 < n && rows[a0].kind == ROW_DEL && a0 - d0 <= limit) a0++;
    size_t a1 = a0;
    while (a1 < n && rows[a1].kind == ROW_ADD && a1 - d0 <= limit) a1++;
    if (a1 - d0 > limit) return; /* too big */
    if (a0 == d0 || a1 == a0) { /* only one side: every word of the rows is new (or gone) */
        bc->pure = true;
        return;
    }
    if (idx < d0 || idx >= a1) return;

    bc->first = d0;
    bc->end = a1;
    BlockLine *lines = xmalloc((a1 - d0) * sizeof *lines);
    for (size_t i = d0; i < a1; i++) {
        lines[i - d0].text = rows[i].text;
        lines[i - d0].len = rows[i].len;
    }
    bc->ok = word_diff_block(lines, a0 - d0, a1 - a0, &bc->spans);
    free(lines);
}

/* What is changed in an added or removed row. */
typedef enum {
    WORDS_NONE, /* nothing: every word of the row is also on the other side */
    WORDS_SOME, /* the ranges (and thin lines) in the spans */
    WORDS_ALL   /* all of it: nothing of the row is on the other side */
} Words;

/* The changed words of an added or removed row: found by comparing its whole
 * change block, or, when the block is too large, against the row's partner.
 * A row with no row of the other side to compare with is changed as a
 * whole. Thin lines are spans with start == end. */
static Words word_spans(const Model *m, size_t idx, BlockCache *bc, Vec *spans, bool *tail) {
    *tail = false;
    const Row *r = vec_at(&m->rows, idx);
    if (r->kind != ROW_ADD && r->kind != ROW_DEL) return WORDS_NONE;
    if (!bc->valid || idx < bc->first || idx >= bc->end) block_load(m, idx, bc);
    if (bc->pure) return WORDS_ALL;
    if (bc->ok) {
        for (size_t i = 0; i < bc->spans.len; i++) {
            const BlockSpan *b = vec_at(&bc->spans, i);
            if (b->line + bc->first == idx) {
                if (b->whole) return WORDS_ALL;
                if (b->tail) {
                    *tail = true;
                    continue;
                }
                Span *sp = vec_push(spans);
                *sp = b->span;
            } else if (b->line + bc->first > idx) {
                break;
            }
        }
        /* a thin line inside a changed range would not show */
        size_t keep = 0;
        for (size_t i = 0; i < spans->len; i++) {
            Span sp = *(Span *)vec_at(spans, i);
            bool hidden = false;
            if (sp.start == sp.end)
                for (size_t k = 0; k < spans->len; k++) {
                    const Span *o = vec_at(spans, k);
                    if (o->start < o->end && o->start <= sp.start && sp.start < o->end) hidden = true;
                }
            if (!hidden) *(Span *)vec_at(spans, keep++) = sp;
        }
        spans->len = keep;
        return spans->len > 0 || *tail ? WORDS_SOME : WORDS_NONE;
    }
    if (!r->has_pair) return WORDS_ALL;
    const Row *p = vec_at(&m->rows, r->pair);
    Vec other;
    vec_init(&other, sizeof(Span));
    bool ok;
    if (r->kind == ROW_DEL) ok = word_diff(r->text, r->len, p->text, p->len, spans, &other);
    else ok = word_diff(p->text, p->len, r->text, r->len, &other, spans);
    vec_free(&other);
    if (!ok) return WORDS_ALL; /* too different for word marks: all of it changed */
    return spans->len > 0 ? WORDS_SOME : WORDS_NONE;
}

/* Draws the part of text columns [c0, c1) that falls inside the visible
 * window [left, left + cw); returns the columns written. */
static size_t draw_part(Buf *o, const char *style, const Row *r, size_t c0, size_t c1, size_t left,
                        size_t cw) {
    size_t right;
    if (!checked_add(left, cw, &right)) right = SIZE_MAX;
    size_t s = c0 > left ? c0 : left;
    size_t e = c1 < right ? c1 : right;
    if (s >= e) return 0;
    buf_puts(o, style);
    return text_window(o, r->text, r->len, s, e - s);
}

/* Row text in segments: plain parts in text_style, changed words in word_style. */
static size_t draw_words(Buf *o, const Row *r, const Vec *spans, const char *text_style,
                         const char *word_style, const char *mark_style, size_t left, size_t cw) {
    size_t shown = 0, pos = 0, col = 0;
    for (size_t i = 0; i < spans->len; i++) {
        const Span *sp = vec_at(spans, i);
        if (sp->start < pos || sp->end > r->len || sp->end < sp->start) continue;
        if (sp->start == sp->end) { /* a thin line, drawn in place of a blank beside it */
            if (mark_style == NULL) continue;
            size_t at = sp->start;
            bool right = false; /* the blank before the point, line on its right edge */
            if (at < r->len && r->text[at] != ' ') {
                if (at > pos && r->text[at - 1] == ' ') {
                    at--;
                    right = true;
                } else {
                    continue;
                }
            }
            size_t c = text_width(r->text, at);
            if (at > pos) {
                shown += draw_part(o, text_style, r, col, c, left, cw);
                col = c;
            }
            if (c >= left && c - left < cw) {
                buf_puts(o, mark_style);
                buf_puts(o, right ? "\xe2\x96\x95" : "\xe2\x96\x8f"); /* RIGHT / LEFT ONE EIGHTH BLOCK */
                shown++;
            }
            col = c + 1;
            pos = at < r->len ? at + 1 : at;
            continue;
        }
        if (sp->start > pos) {
            size_t c1 = text_width(r->text, sp->start);
            shown += draw_part(o, text_style, r, col, c1, left, cw);
            col = c1;
        }
        size_t c1 = text_width(r->text, sp->end);
        shown += draw_part(o, word_style, r, col, c1, left, cw);
        col = c1;
        pos = sp->end;
    }
    if (pos < r->len) shown += draw_part(o, text_style, r, col, text_width(r->text, r->len), left, cw);
    return shown;
}

/* Occurrences of the active search query in a row. */
static bool search_marks(const RenderView *v, const Row *r, Vec *spans) {
    if (!v->query || v->query_len == 0) return false;
    search_spans(r->text, r->len, v->query, v->query_len, search_icase(v->query, v->query_len),
                 spans);
    return spans->len > 0;
}

/* Above every hunk: a wavy line across the whole width. */
static void draw_wave_row(Buf *o, const Theme *t, size_t cols) {
    buf_puts(o, t->wave);
    for(size_t i = 0; i < cols; i++) buf_putc(o, '~');
    buf_puts(o, t->reset);
}

static void draw_text_row(Buf *o, const Theme *t, const RenderView *v, const Row *r,
                          size_t cols) {
    const char *style = r->kind == ROW_HUNK ? t->hunk : t->note;
    buf_puts(o, style);
    size_t used = 0;
    if (cols > 1) {
        buf_putc(o, ' ');
        Vec spans;
        vec_init(&spans, sizeof(Span));
        if (search_marks(v, r, &spans)) used = 1 + draw_words(o, r, &spans, style, t->match, NULL, 0, cols - 1);
        else used = 1 + text_window(o, r->text, r->len, 0, cols - 1);
        vec_free(&spans);
        buf_puts(o, style);
    }
    pad(o, cols - used);
    buf_puts(o, t->reset);
}

/* The order of the two ends of a selection. */
static void sel_order(const Selection *s, size_t *v0, size_t *c0, size_t *v1, size_t *c1) {
    if (s->av < s->cv || (s->av == s->cv && s->ac <= s->cc)) {
        *v0 = s->av; *c0 = s->ac; *v1 = s->cv; *c1 = s->cc;
    } else {
        *v0 = s->cv; *c0 = s->cc; *v1 = s->av; *c1 = s->ac;
    }
}

/* The selected part of view row vi in panel pi, as columns [*sa, *sb) of a
 * window cw wide that starts at text column wl. False when none of it is. */
static bool sel_in_row(const Selection *s, size_t vi, int pi, size_t wl, size_t cw, size_t *sa,
                       size_t *sb) {
    if (!s || !s->active || s->panel != pi) return false;
    size_t v0, c0, v1, c1;
    sel_order(s, &v0, &c0, &v1, &c1);
    if (vi < v0 || vi > v1) return false;
    size_t lo = vi == v0 ? c0 : 0;
    size_t a = lo > wl ? lo - wl : 0;
    size_t b = cw;
    if (vi == v1) b = c1 + 1 > wl ? c1 + 1 - wl : 0;
    if (b > cw) b = cw;
    if (a >= b) return false;
    *sa = a;
    *sb = b;
    return true;
}

/* Window columns [a, b) of a row, plain or with its marked words. */
static void draw_segment(Buf *o, const Row *r, const Vec *spans, bool marked, const char *text_style,
                         const char *word_style, const char *mark_style, size_t wl, size_t a, size_t b) {
    if (a >= b) return;
    size_t shown;
    if (marked) {
        shown = draw_words(o, r, spans, text_style, word_style, mark_style, wl + a, b - a);
    } else {
        buf_puts(o, text_style);
        shown = text_window(o, r->text, r->len, wl + a, b - a);
    }
    buf_puts(o, text_style);
    pad(o, b - a - shown);
}

/* The text of a row in a window cw columns wide that starts at text column
 * wl: search matches and changed words marked, the selected part [sa, sb)
 * (when `selected`) in the selection style. Exactly cw columns are written. */
static void draw_cells(Buf *o, const Theme *t, const RenderView *v, const Row *r, size_t idx,
                       const char *text_style, const char *gutter_style, const char *word_style,
                       size_t wl, size_t cw, bool selected, size_t sa, size_t sb, BlockCache *bc) {
    Vec spans, found;
    vec_init(&spans, sizeof(Span));
    vec_init(&found, sizeof(Span));
    bool tail;
    Words words = word_spans(v->model, idx, bc, &spans, &tail);
    if (words == WORDS_ALL && !v->mono) text_style = word_style; /* nothing of it is on the other side */
    bool marked = words == WORDS_SOME;
    /* a change that runs to the end of the text runs on to the edge of the row */
    const char *tail_style = text_style;
    if (marked && !v->mono) {
        if (tail) tail_style = word_style;
        else if (spans.len > 0) {
            const Span *last = vec_at(&spans, spans.len - 1);
            if (last->start < last->end && last->end == r->len) tail_style = word_style;
        }
    }
    const char *mark_style = word_style == t->add_word ? t->add_mark
                             : word_style == t->del_word ? t->del_mark : t->mod_mark;
    if (search_marks(v, r, &found)) {
        vec_free(&spans);
        spans = found;
        marked = true;
        word_style = t->match;
        mark_style = NULL;
    } else {
        vec_free(&found);
    }
    if (!selected) {
        size_t shown;
        if (marked) {
            shown = draw_words(o, r, &spans, text_style, word_style, mark_style, wl, cw);
        } else {
            buf_puts(o, text_style);
            shown = text_window(o, r->text, r->len, wl, cw);
        }
        if (shown < cw) buf_puts(o, tail_style);
        if (r->no_eol && shown < cw) {
            buf_puts(o, gutter_style);
            shown += text_window(o, "  [no newline]", 14, 0, cw - shown);
        }
        pad(o, cw - shown);
    } else {
        draw_segment(o, r, &spans, marked, text_style, word_style, mark_style, wl, 0, sa);
        buf_puts(o, t->sel);
        size_t shown = text_window(o, r->text, r->len, wl + sa, sb - sa);
        pad(o, sb - sa - shown);
        draw_segment(o, r, &spans, marked, text_style, word_style, mark_style, wl, sb, cw);
    }
    vec_free(&spans);
}

/* The two line numbers (blank on a wrapped continuation) as drawn between or before the text. */
static size_t gutter_text(char *g, size_t cap, const Model *m, const Row *old_r, const Row *new_r,
                          char sign, bool numbers) {
    size_t pos = 0;
    int k;
    g[pos++] = sign;
    if (numbers && old_r && old_r->old_no) k = snprintf(g + pos, cap - pos, "%*zu", (int)m->old_w, old_r->old_no);
    else k = snprintf(g + pos, cap - pos, "%*s", (int)m->old_w, "");
    if (k > 0) pos += (size_t)k;
    g[pos++] = ' ';
    if (numbers && new_r && new_r->new_no) k = snprintf(g + pos, cap - pos, "%*zu", (int)m->new_w, new_r->new_no);
    else k = snprintf(g + pos, cap - pos, "%*s", (int)m->new_w, "");
    if (k > 0) pos += (size_t)k;
    g[pos++] = ' ';
    g[pos] = '\0';
    return pos;
}

static void draw_diff_row(Buf *o, const Theme *t, const RenderView *v, const Row *r, size_t idx,
                          size_t vi, size_t part, size_t cols, BlockCache *bc) {
    const Model *m = v->model;
    const char *gutter_style = t->ctx_gutter;
    const char *text_style = t->ctx_text;
    if (r->kind == ROW_ADD) {
        gutter_style = t->add_gutter;
        text_style = t->add_text;
    } else if (r->kind == ROW_DEL) {
        gutter_style = t->del_gutter;
        text_style = t->del_text;
    }

    char g[96];
    /* without colors a sign marks added and removed rows */
    char sign = v->mono && part == 0 ? (r->kind == ROW_ADD ? '+' : r->kind == ROW_DEL ? '-' : ' ') : ' ';
    gutter_text(g, sizeof g, m, r, r, sign, part == 0);

    buf_puts(o, gutter_style);
    size_t used = put_ascii(o, g, cols);
    if (used < cols) {
        size_t cw = cols - used;
        size_t wl = m->wrap ? part * m->wrap : v->left;
        size_t sa = 0, sb = 0;
        bool selected = sel_in_row(v->sel, vi, 0, wl, cw, &sa, &sb);
        draw_cells(o, t, v, r, idx, text_style, gutter_style, r->kind == ROW_ADD ? t->add_word : t->del_word,
                   wl, cw, selected, sa, sb, bc);
    }
    buf_puts(o, t->reset);
}

/* One side of a side-by-side row, pw columns wide (idx == SIZE_MAX: empty). */
static void draw_panel(Buf *o, const Theme *t, const RenderView *v, size_t idx, int pi, size_t vi,
                       size_t part, const char *text_style, const char *gutter_style,
                       const char *word_style, size_t pw, BlockCache *bc) {
    if (pw == 0) return;
    if (idx == SIZE_MAX) {
        buf_puts(o, t->ctx_text);
        pad(o, pw);
        return;
    }
    const Row *r = vec_at(&v->model->rows, idx);
    size_t win = pw, wl = v->left;
    if (v->model->wrap) { /* a window of the wrap width, not wider */
        wl = part * v->model->wrap;
        if (win > v->model->wrap) win = v->model->wrap;
    }
    size_t sa = 0, sb = 0;
    bool selected = sel_in_row(v->sel, vi, pi, wl, win, &sa, &sb);
    draw_cells(o, t, v, r, idx, text_style, gutter_style, word_style, wl, win, selected, sa, sb, bc);
    if (win < pw) {
        buf_puts(o, t->ctx_text);
        pad(o, pw - win);
    }
}

/* A side-by-side row: an empty column, old text, the two line numbers, new
 * text, an empty column. Removed rows are on the left, added rows on the
 * right, rows changed in place (a removed and an added row facing each
 * other) in blue. */
static void draw_split_row(Buf *o, const Theme *t, const RenderView *v, const ViewRow *vr, size_t vi,
                           size_t cols, BlockCache *bc) {
    const Model *m = v->model;
    const Row *rl = vr->l == SIZE_MAX ? NULL : vec_at(&m->rows, vr->l);
    const Row *rr = vr->r == SIZE_MAX ? NULL : vec_at(&m->rows, vr->r);
    const char *gutter_style = t->ctx_gutter, *text_l = t->ctx_text, *text_r = t->ctx_text;
    const char *word_l = t->del_word, *word_r = t->add_word;
    char sign = ' ';
    if (rl && rr && vr->l != vr->r) { /* changed in place */
        gutter_style = t->mod_gutter;
        text_l = text_r = t->mod_text;
        word_l = word_r = t->mod_word;
        sign = '~';
    } else if (rl && !rr) {
        gutter_style = t->del_gutter;
        text_l = t->del_text;
        sign = '-';
    } else if (rr && !rl) {
        gutter_style = t->add_gutter;
        text_r = t->add_text;
        sign = '+';
    }

    char g[96];
    size_t gw = gutter_text(g, sizeof g, m, rl, rr, v->mono && vr->part == 0 ? sign : ' ', vr->part == 0);
    Layout L;
    render_layout(m, true, (int)cols, &L);
    if (L.n < 2) { /* too narrow for two panels: only the numbers */
        buf_puts(o, gutter_style);
        size_t used = put_ascii(o, g, cols);
        pad(o, cols - used);
        buf_puts(o, t->reset);
        return;
    }
    buf_puts(o, t->reset);
    buf_putc(o, ' ');
    draw_panel(o, t, v, vr->l, 0, vi, vr->part, text_l, gutter_style, word_l, L.p[0].w, bc);
    buf_puts(o, gutter_style);
    buf_append(o, g, gw);
    draw_panel(o, t, v, vr->r, 1, vi, vr->part, text_r, gutter_style, word_r, L.p[1].w, bc);
    buf_puts(o, t->reset);
    buf_putc(o, ' ');
}

static const char *const HELP[] = {
    " Moving",
    "   j / k, Down / Up        scroll one line",
    "   Space / b, PgDn / PgUp  scroll one page",
    "   Ctrl-d / Ctrl-u         scroll half a page",
    "   g / G, Home / End       top / bottom",
    "   h / l, Left / Right     pan sideways      0 / $  line start / end",
    "",
    " Changes and files",
    "   } / {   (J / K)         next / previous hunk",
    "   ] / [   (Tab / S-Tab)   next / previous file",
    "   f                       file list",
    "",
    " Search",
    "   /                       search the current file",
    "   F                       search all files",
    "   n / N                   next / previous match",
    "   Up / Down (in search)   earlier searches",
    "",
    " Other",
    "   s                       side-by-side view on / off",
    "   w                       wrap long lines on / off",
    "   m                       mouse on / off (drag selects and copies text)",
    "   ?                       this help",
    "   q                       quit",
    "",
    " Mouse",
    "   drag                    select text and copy it",
    "   double click            word (the file path in the header)",
    "   triple click            everything between two spaces",
    "   four clicks             the whole line",
    "   Shift + wheel           pan sideways",
};

static void draw_help_row(Buf *o, const Theme *t, size_t i, size_t cols) {
    buf_puts(o, t->ctx_text);
    size_t used = 0;
    if (i < sizeof HELP / sizeof HELP[0]) used = put_ascii(o, HELP[i], cols);
    pad(o, cols - used);
    buf_puts(o, t->reset);
}

static void draw_pick_row(Buf *o, const Theme *t, const RenderView *v, size_t idx, size_t cols) {
    const FileDiff *f = vec_at(&v->patch->files, idx);
    buf_puts(o, idx == v->pick ? t->sel : t->ctx_text);
    char pre[32], post[64];
    snprintf(pre, sizeof pre, " %c %c  ", idx == v->file_idx ? '*' : ' ', diffstatus_letter(f->status));
    snprintf(post, sizeof post, "  +%zu -%zu ", f->adds, f->dels);
    path_line(o, pre, filediff_path(f), post, cols, NULL, NULL);
    buf_puts(o, t->reset);
}

void render_frame(Buf *out, const RenderView *v) {
    if (v->rows <= 0 || v->cols <= 0) return;
    const Theme *t = v->mono ? &THEME_MONO : v->truecolor ? &THEME_TRUE : &THEME_256;
    size_t cols = (size_t)v->cols;
    bool picker = v->picker && v->patch != NULL;

    move_to(out, 1);
    draw_header(out, t, v, cols);

    size_t h = render_body_rows(v->rows);
    BlockCache bc;
    memset(&bc, 0, sizeof bc);
    vec_init(&bc.spans, sizeof(BlockSpan));
    for (size_t i = 0; i < h; i++) {
        move_to(out, i + 2);
        if (v->help) {
            draw_help_row(out, t, i, cols);
            continue;
        }
        size_t idx;
        if (picker) {
            if (checked_add(v->pick_top, i, &idx) && idx < v->patch->files.len) draw_pick_row(out, t, v, idx, cols);
            else buf_puts(out, "\x1b[0m\x1b[2K");
            continue;
        }
        if (checked_add(v->top, i, &idx) && idx < model_view_len(v->model)) {
            size_t vi = idx;
            const ViewRow *vr = NULL;
            if (v->model->view_on) {
                vr = vec_at(&v->model->view, vi);
                idx = vr->l != SIZE_MAX ? vr->l : vr->r;
            }
            const Row *r = vec_at(&v->model->rows, idx);
            if (r->kind == ROW_WAVE) draw_wave_row(out, t, cols);
            else if (r->kind == ROW_HUNK || r->kind == ROW_NOTE) draw_text_row(out, t, v, r, cols);
            else if (vr && v->model->split) draw_split_row(out, t, v, vr, vi, cols, &bc);
            else draw_diff_row(out, t, v, r, idx, vi, vr ? vr->part : 0, cols, &bc);
        } else {
            buf_puts(out, "\x1b[0m\x1b[2K");
        }
    }

    if (v->rows >= 2) {
        move_to(out, (size_t)v->rows);
        draw_bar(out, t, v, cols);
    }
    vec_free(&bc.spans);
}


bool render_hit(const Model *m, int cols, size_t left, size_t view, int x, int panel_hint,
                int *panel, size_t *col) {
    if (view >= model_view_len(m) || x < 1) return false;
    Layout L;
    render_layout(m, m->split, cols, &L);
    size_t cx = (size_t)(x - 1);
    int pi = -1;
    if (panel_hint >= 0) {
        if ((size_t)panel_hint < L.n) pi = panel_hint;
    } else {
        for (size_t i = 0; i < L.n; i++)
            if (cx >= L.p[i].x && cx < L.p[i].x + L.p[i].w) pi = (int)i;
    }
    if (pi < 0) return false;

    size_t idx, part = 0;
    if (m->view_on) {
        const ViewRow *vr = vec_at(&m->view, view);
        idx = pi == 0 ? vr->l : vr->r;
        part = vr->part;
    } else {
        idx = view;
    }
    if (idx == SIZE_MAX) return false;
    const Row *r = vec_at(&m->rows, idx);
    if (r->kind != ROW_CONTEXT && r->kind != ROW_ADD && r->kind != ROW_DEL) return false;

    const Panel *p = &L.p[pi];
    size_t win = m->wrap && p->w > m->wrap ? m->wrap : p->w;
    size_t off = cx < p->x ? 0 : cx - p->x;
    if (off >= win) off = win - 1;
    *panel = pi;
    *col = (m->wrap ? part * m->wrap : left) + off;
    return true;
}

void render_selection_text(const Model *m, const Selection *s, Buf *out) {
    if (!s->active) return;
    size_t v0, c0, v1, c1;
    sel_order(s, &v0, &c0, &v1, &c1);
    size_t last = SIZE_MAX;
    for (size_t vi = v0; vi <= v1 && vi < model_view_len(m); vi++) {
        size_t idx, part = 0;
        if (m->view_on) {
            const ViewRow *vr = vec_at(&m->view, vi);
            idx = s->panel == 0 ? vr->l : vr->r;
            part = vr->part;
        } else {
            idx = vi;
        }
        if (idx == SIZE_MAX) continue;
        const Row *r = vec_at(&m->rows, idx);
        if (r->kind != ROW_CONTEXT && r->kind != ROW_ADD && r->kind != ROW_DEL) continue;

        size_t width = text_width(r->text, r->len);
        size_t ws = m->wrap ? part * m->wrap : 0;
        size_t lo = vi == v0 && c0 > ws ? c0 : ws;
        size_t hi = vi == v1 ? c1 + 1 : width;
        if (m->wrap && hi > ws + m->wrap) hi = ws + m->wrap;
        if (hi > width) hi = width;
        if (out->len > 0 && !(part > 0 && idx == last)) buf_putc(out, '\n');
        last = idx;
        if (lo < hi) text_window(out, r->text, r->len, lo, hi - lo);
    }
}

bool render_title_hit(const Model *m, size_t file_idx, size_t file_count, int cols, int x) {
    if (cols <= 0 || x < 1) return false;
    char pre[64], post[64];
    title_parts(m->file, file_idx, file_count, pre, sizeof pre, post, sizeof post);
    size_t x0, w;
    title_place(pre, filediff_path(m->file), post, (size_t)cols, &x0, &w);
    size_t cx = (size_t)(x - 1);
    return cx >= x0 && cx < x0 + w;
}

/* What a double click groups: blanks, word characters, or (2) one other character. */
static int char_class(uint32_t cp, int unit) {
    bool blank = cp == ' ';
    if (unit >= 3) return blank ? 0 : 1;
    if (blank) return 0;
    if ((cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || cp == '_' ||
        cp >= 0x80)
        return 1;
    return 2;
}

typedef struct {
    size_t col, w;
    int cls;
} Cell;

bool render_select_unit(const Model *m, size_t view, int panel, size_t col, int unit, Selection *s) {
    if (view >= model_view_len(m) || panel < 0 || panel > 1) return false;
    size_t idx, part = 0;
    if (m->view_on) {
        const ViewRow *vr = vec_at(&m->view, view);
        idx = panel == 0 ? vr->l : vr->r;
        part = vr->part;
    } else {
        idx = view;
    }
    if (idx == SIZE_MAX) return false;
    const Row *r = vec_at(&m->rows, idx);
    if (r->kind != ROW_CONTEXT && r->kind != ROW_ADD && r->kind != ROW_DEL) return false;

    /* the characters of the line, with the columns they start at */
    Vec cells;
    vec_init(&cells, sizeof(Cell));
    size_t i = 0, at = 0;
    while (i < r->len) {
        size_t used, w;
        uint32_t cp = text_next(r->text + i, r->len - i, at, &used, &w);
        i += used;
        if (w == 0) continue; /* a combining mark belongs to the character before it */
        Cell *c = vec_push(&cells);
        c->col = at;
        c->w = w;
        c->cls = char_class(cp, unit);
        at += w;
    }
    size_t a = 0, b = 0; /* text columns, both ends included */
    if (cells.len > 0) {
        if (unit >= 4) {
            b = at - 1;
        } else {
            size_t k = 0;
            while (k + 1 < cells.len && ((const Cell *)vec_at(&cells, k + 1))->col <= col) k++;
            const Cell *c = vec_at(&cells, k);
            size_t lo = k, hi = k;
            if (c->cls != 2) {
                while (lo > 0 && ((const Cell *)vec_at(&cells, lo - 1))->cls == c->cls) lo--;
                while (hi + 1 < cells.len && ((const Cell *)vec_at(&cells, hi + 1))->cls == c->cls) hi++;
            }
            const Cell *first = vec_at(&cells, lo), *last = vec_at(&cells, hi);
            a = first->col;
            b = last->col + last->w - 1;
        }
    }
    vec_free(&cells);

    size_t first_view = view - part; /* the line's first screen row */
    s->active = true;
    s->panel = panel;
    s->av = first_view + (m->wrap ? a / m->wrap : 0);
    s->ac = a;
    s->cv = first_view + (m->wrap ? b / m->wrap : 0);
    s->cc = b;
    return true;
}
