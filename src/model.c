#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "text.h"
#include "worddiff.h"

size_t num_digits(size_t n) {
    size_t d = 1;
    while (n >= 10) {
        n /= 10;
        d++;
    }
    return d;
}

static void set_text(Model *m, Row *r, const char *s, size_t n) {
    r->text = arena_strndup(&m->arena, s, n);
    r->len = n;
}

 /* The wavy separator drawn above each hunk row. It has no text. */
static void wave_row(Model *m) {
    Row *r = vec_push(&m->rows);
    r->kind = ROW_WAVE;
    set_text(m, r, "", 0);
}

static void hunk_row(Model *m, const Patch *p, const Hunk *h) {
    char nums[128];
    int k = snprintf(nums, sizeof nums, "@@ -%zu,%zu +%zu,%zu @@", h->old_start, h->old_count,
                     h->new_start, h->new_count);
    if (k < 0) k = 0;
    if ((size_t)k >= sizeof nums) k = (int)sizeof nums - 1;

    Buf b;
    buf_init(&b);
    buf_append(&b, nums, (size_t)k);
    if (h->head_len > 0) {
        buf_putc(&b, ' ');
        buf_append(&b, p->src + h->head_off, h->head_len);
    }
    Row *r = vec_push(&m->rows);
    r->kind = ROW_HUNK;
    set_text(m, r, b.data, b.len);
    buf_free(&b);
}

static void note_row(Model *m, const char *s) {
    Row *r = vec_push(&m->rows);
    r->kind = ROW_NOTE;
    set_text(m, r, s, strlen(s));
}

static void empty_file_note(Model *m, const FileDiff *f) {
    if (f->is_binary) {
        note_row(m, "Binary file not shown");
    } else if ((f->status == DIFF_RENAMED || f->status == DIFF_COPIED) && f->old_path) {
        Buf b;
        buf_init(&b);
        buf_puts(&b, f->status == DIFF_RENAMED ? "Renamed from " : "Copied from ");
        buf_puts(&b, f->old_path);
        note_row(m, b.data);
        buf_free(&b);
    } else if (f->status == DIFF_ADDED) {
        note_row(m, "Empty file added");
    } else if (f->status == DIFF_DELETED) {
        note_row(m, "Empty file deleted");
    } else {
        note_row(m, "No content changes");
    }
}

/* Pairs the removed and added rows of each change block one to one, in
 * order: the first removed row with the first added row, and so on. */
static void pair_rows(Model *m, size_t first, size_t end) {
    size_t i = first;
    while (i < end) {
        if (((const Row *)vec_at(&m->rows, i))->kind != ROW_DEL) {
            i++;
            continue;
        }
        size_t d0 = i;
        while (i < end && ((const Row *)vec_at(&m->rows, i))->kind == ROW_DEL) i++;
        size_t d1 = i;
        size_t a0 = i;
        while (i < end && ((const Row *)vec_at(&m->rows, i))->kind == ROW_ADD) i++;
        size_t a1 = i;
        size_t n = d1 - d0 < a1 - a0 ? d1 - d0 : a1 - a0;
        for (size_t k = 0; k < n; k++) {
            Row *d = vec_at(&m->rows, d0 + k);
            Row *a = vec_at(&m->rows, a0 + k);
            d->has_pair = a->has_pair = true;
            d->pair = a0 + k;
            a->pair = d0 + k;
        }
    }
}

void model_build(Model *m, const Patch *p, const FileDiff *f) {
    memset(m, 0, sizeof *m);
    m->file = f;
    arena_init(&m->arena);
    vec_init(&m->rows, sizeof(Row));

    size_t max_old = 0, max_new = 0;
    for (size_t i = 0; i < f->hunks.len; i++) {
        const Hunk *h = vec_at(&f->hunks, i);
        wave_row(m);
        hunk_row(m, p, h);
        size_t first_line_row = m->rows.len;

        size_t old_no = h->old_start, new_no = h->new_start;
        for (size_t j = 0; j < h->lines.len; j++) {
            const Line *l = vec_at(&h->lines, j);
            Row *r = vec_push(&m->rows);
            r->text = p->src + l->off;
            r->len = l->len;
            r->no_eol = l->no_eol;
            switch (l->kind) {
            case LINE_CONTEXT:
                r->kind = ROW_CONTEXT;
                r->old_no = old_no++;
                r->new_no = new_no++;
                break;
            case LINE_ADD:
                r->kind = ROW_ADD;
                r->new_no = new_no++;
                break;
            case LINE_DEL:
                r->kind = ROW_DEL;
                r->old_no = old_no++;
                break;
            }
            if (r->old_no > max_old) max_old = r->old_no;
            if (r->new_no > max_new) max_new = r->new_no;
            size_t w = text_width(r->text, r->len);
            if (w > m->max_cols) m->max_cols = w;
        }
        pair_rows(m, first_line_row, m->rows.len);
    }
    if (m->rows.len == 0) empty_file_note(m, f);

    m->old_w = num_digits(max_old);
    m->new_w = num_digits(max_new);
}

/* How alike two lines are: the bytes of a they share with b, 0 when too little. */
static size_t similarity(const Row *a, const Row *b) {
    Vec sa, sb;
    vec_init(&sa, sizeof(Span));
    vec_init(&sb, sizeof(Span));
    size_t sim = 0;
    if (word_diff(a->text, a->len, b->text, b->len, &sa, &sb)) {
        size_t changed = 0;
        for (size_t i = 0; i < sa.len; i++) {
            const Span *sp = vec_at(&sa, i);
            changed += sp->end - sp->start;
        }
        sim = a->len > changed ? a->len - changed : 0;
        if (sim == 0) sim = 1;
    }
    vec_free(&sa);
    vec_free(&sb);
    return sim;
}

static void view_push(Model *m, size_t l, size_t r) {
    ViewRow *v = vec_push(&m->view);
    v->l = l;
    v->r = r;
}

/* Rows d0.. and a0.. face each other one to one, then the longer side
 * continues alone. */
static void view_balanced(Model *m, size_t d0, size_t nd, size_t a0, size_t na) {
    size_t both = nd < na ? nd : na;
    for (size_t k = 0; k < both; k++) view_push(m, d0 + k, a0 + k);
    for (size_t k = both; k < nd; k++) view_push(m, d0 + k, SIZE_MAX);
    for (size_t k = both; k < na; k++) view_push(m, SIZE_MAX, a0 + k);
}

/* Between two lined-up pairs: equally many removed and added rows face each
 * other, otherwise the removed rows come first, then the added ones. */
static void view_gap(Model *m, size_t d0, size_t nd, size_t a0, size_t na) {
    if (nd == na) {
        view_balanced(m, d0, nd, a0, na);
        return;
    }
    for (size_t k = 0; k < nd; k++) view_push(m, d0 + k, SIZE_MAX);
    for (size_t k = 0; k < na; k++) view_push(m, SIZE_MAX, a0 + k);
}

#define ALIGN_MAX_PAIRS 400 /* larger blocks are lined up row by row, without comparing */

/* Lines up the removed rows [d0, d0 + nd) with the added rows [a0, a0 + na)
 * of one change: the best way of putting similar rows side by side without
 * crossing, found like a longest common subsequence. */
static void view_block(Model *m, size_t d0, size_t nd, size_t a0, size_t na) {
    if (nd == 0 || na == 0 || nd * na > ALIGN_MAX_PAIRS) {
        view_balanced(m, d0, nd, a0, na);
        return;
    }
    if (nd == 1 && na == 1) {
        view_push(m, d0, a0);
        return;
    }
    size_t w = na + 1;
    size_t *sim = xcalloc(nd * na, sizeof *sim);
    size_t *best = xcalloc((nd + 1) * w, sizeof *best);
    for (size_t i = 0; i < nd; i++) {
        for (size_t j = 0; j < na; j++) {
            sim[i * na + j] = similarity(vec_at(&m->rows, d0 + i), vec_at(&m->rows, a0 + j));
        }
    }
    for (size_t i = 1; i <= nd; i++) {
        for (size_t j = 1; j <= na; j++) {
            size_t b = best[(i - 1) * w + j];
            if (best[i * w + j - 1] > b) b = best[i * w + j - 1];
            size_t s = sim[(i - 1) * na + (j - 1)];
            if (s > 0 && best[(i - 1) * w + j - 1] + s > b) b = best[(i - 1) * w + j - 1] + s;
            best[i * w + j] = b;
        }
    }

    /* walk back, collecting the lined-up pairs from the end */
    size_t *pd = xmalloc(nd * sizeof *pd), *pa = xmalloc(nd * sizeof *pa);
    size_t np = 0;
    size_t i = nd, j = na;
    while (i > 0 && j > 0) {
        size_t s = sim[(i - 1) * na + (j - 1)];
        if (s > 0 && best[i * w + j] == best[(i - 1) * w + j - 1] + s) {
            pd[np] = i - 1;
            pa[np] = j - 1;
            np++;
            i--;
            j--;
        } else if (best[i * w + j] == best[(i - 1) * w + j]) {
            i--;
        } else {
            j--;
        }
    }

    size_t di = 0, ai = 0;
    while (np > 0) {
        np--;
        view_gap(m, d0 + di, pd[np] - di, a0 + ai, pa[np] - ai);
        view_push(m, d0 + pd[np], a0 + pa[np]);
        di = pd[np] + 1;
        ai = pa[np] + 1;
    }
    view_gap(m, d0 + di, nd - di, a0 + ai, na - ai);
    free(sim);
    free(best);
    free(pd);
    free(pa);
}

/* Screen rows a text needs when wrapped at `wrap` columns. */
static size_t parts_of(const Model *m, size_t idx, size_t wrap) {
    if (idx == SIZE_MAX) return 1;
    const Row *r = vec_at(&m->rows, idx);
    if (r->kind != ROW_CONTEXT && r->kind != ROW_ADD && r->kind != ROW_DEL) return 1;
    size_t w = text_width(r->text, r->len);
    size_t k = (w + wrap - 1) / wrap;
    return k ? k : 1;
}

void model_set_layout(Model *m, bool split, size_t wrap) {
    if (m->split == split && m->wrap == wrap) return;
    vec_free(&m->view);
    vec_free(&m->row_view);
    m->split = split;
    m->wrap = wrap;
    m->view_on = split || wrap > 0;
    if (!m->view_on) return;

    Vec base; /* the rows before wrapping */
    vec_init(&base, sizeof(ViewRow));
    vec_init(&m->view, sizeof(ViewRow));
    vec_init(&m->row_view, sizeof(size_t));
    size_t n = m->rows.len;
    if (!split) {
        for (size_t i = 0; i < n; i++) {
            ViewRow *v = vec_push(&base);
            v->l = v->r = i;
        }
    } else {
        size_t i = 0;
        while (i < n) {
            const Row *r = vec_at(&m->rows, i);
            if (r->kind != ROW_DEL && r->kind != ROW_ADD) {
                view_push(m, i, i);
                i++;
                continue;
            }
            size_t d0 = i;
            while (i < n && ((const Row *)vec_at(&m->rows, i))->kind == ROW_DEL) i++;
            size_t a0 = i;
            while (i < n && ((const Row *)vec_at(&m->rows, i))->kind == ROW_ADD) i++;
            view_block(m, d0, a0 - d0, a0, i - a0);
        }
        vec_free(&base); /* the aligned rows are in m->view: they become the base */
        base = m->view;
        vec_init(&m->view, sizeof(ViewRow));
    }

    for (size_t i = 0; i < base.len; i++) { /* a row of k screen rows becomes k view rows */
        const ViewRow *b = vec_at(&base, i);
        size_t k = 1;
        if (wrap > 0) {
            size_t pl = parts_of(m, b->l, wrap), pr = parts_of(m, b->r, wrap);
            k = pl > pr ? pl : pr;
        }
        for (size_t part = 0; part < k; part++) {
            ViewRow *v = vec_push(&m->view);
            v->l = b->l;
            v->r = b->r;
            v->part = part;
        }
    }
    vec_free(&base);

    /* the first view row of every model row */
    for (size_t k = 0; k < n; k++) *(size_t *)vec_push(&m->row_view) = 0;
    for (size_t v = m->view.len; v > 0; v--) {
        const ViewRow *vr = vec_at(&m->view, v - 1);
        if (vr->part != 0) continue;
        if (vr->l != SIZE_MAX) *(size_t *)vec_at(&m->row_view, vr->l) = v - 1;
        if (vr->r != SIZE_MAX) *(size_t *)vec_at(&m->row_view, vr->r) = v - 1;
    }
}

size_t model_view_len(const Model *m) {
    return m->view_on ? m->view.len : m->rows.len;
}

size_t model_view_of_row(const Model *m, size_t row) {
    if (!m->view_on) return row;
    if (m->row_view.len == 0) return 0;
    if (row >= m->row_view.len) row = m->row_view.len - 1;
    return *(const size_t *)vec_at(&m->row_view, row);
}

size_t model_row_of_view(const Model *m, size_t view) {
    if (!m->view_on) return view;
    if (m->view.len == 0) return 0;
    if (view >= m->view.len) view = m->view.len - 1;
    const ViewRow *vr = vec_at(&m->view, view);
    return vr->l != SIZE_MAX ? vr->l : vr->r;
}

void model_free(Model *m) {
    vec_free(&m->view);
    vec_free(&m->row_view);
    vec_free(&m->rows);
    arena_free(&m->arena);
    memset(m, 0, sizeof *m);
}
