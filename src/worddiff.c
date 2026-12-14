#include "worddiff.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MAX_MIDDLE 512         /* longest token run the quadratic matcher takes for two lines */
#define MAX_BLOCK_MIDDLE 1024  /* ... and for the two sides of a change block. */

typedef struct {
    const char *p; /* the token's bytes; NULL for the line break between two lines of a block */
    size_t len;
    size_t off;  /* byte offset inside its line */
    size_t line; /* index of its line (0 when two single lines are compared) */
    int cls;     /* 0 word, 1 blanks, 2 punctuation, 3 line break */
} Tok;

static int char_class(unsigned char c) {
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
        c >= 0x80)
        return 0; /* word (UTF-8 bytes stay inside their token) */
    if (c == ' ' || c == '\t') return 1;
    return 2; /* punctuation: one token per byte */
}

static void tokenize(const char *s, size_t n, size_t line, Vec *toks) {
    size_t i = 0;
    while (i < n) {
        int c = char_class((unsigned char)s[i]);
        size_t j = i + 1;
        if (c != 2)
            while (j < n && char_class((unsigned char)s[j]) == c) j++;
        Tok *t = vec_push(toks);
        t->p = s + i;
        t->len = j - i;
        t->off = i;
        t->line = line;
        t->cls = c;
        i = j;
    }
}

static void line_break(Vec *toks, size_t line) {
    Tok *t = vec_push(toks); /* zeroed: p is NULL */
    t->line = line;
    t->cls = 3;
}

static bool tok_eq(const Tok *x, const Tok *y) {
    if (x->p == NULL || y->p == NULL) return x->p == y->p; /* a line break equals a line break */
    return x->len == y->len && memcmp(x->p, y->p, x->len) == 0;
}

/* Marks the tokens of the middle parts that belong to a longest common
 * subsequence. ta/tb point at the first middle token, na/nb are the counts. */
static void match_middle(const Tok *ta, size_t na, const Tok *tb, size_t nb, uint8_t *ka,
                         uint8_t *kb) {
    size_t w = nb + 1, cells;
    if (!checked_mul(na + 1, w, &cells)) return;
    uint16_t *dp = xcalloc(cells, sizeof *dp);
    for (size_t i = na; i-- > 0;) {
        for (size_t j = nb; j-- > 0;) {
            uint16_t v;
            if (tok_eq(&ta[i], &tb[j])) {
                v = (uint16_t)(dp[(i + 1) * w + j + 1] + 1);
            } else {
                uint16_t down = dp[(i + 1) * w + j];
                uint16_t right = dp[i * w + j + 1];
                v = down >= right ? down : right;
            }
            dp[i * w + j] = v;
        }
    }
    size_t i = 0, j = 0;
    while (i < na && j < nb) {
        if (tok_eq(&ta[i], &tb[j])) {
            ka[i] = 1;
            kb[j] = 1;
            i++;
            j++;
        } else if (dp[(i + 1) * w + j] >= dp[i * w + j + 1]) {
            i++;
        } else {
            j++;
        }
    }
    free(dp);
}

/* How much a common token is worth when matching a block. Line breaks come
 * first so that lines stay lined up, then words (whatever their length, so
 * that one long word does not outweigh the structure), then punctuation.
 * blanks only ride along. */
static int32_t tok_weight(const Tok *t) {
    switch (t->cls) {
    case 3: return 8;
    case 0: return 4;
    case 2: return 2;
    default: return 0;
    }
}

/* The bonus for matching a[i-1] right after a[i-2] when they also sit side by
 * side in the other text: worth more between two real tokens than next to a
 * blank. */
static int32_t run_bonus(const Tok *ta, size_t i) {
    if (i < 2) return 0;
    return ta[i - 2].cls != 1 && ta[i - 1].cls != 1 ? 2 : 1;
}

 /* Like match_middle, for blocks: a weighted longest common subsequence in
  * which two matches that sit side by side in both texts earn a bonus, so that
  * runs like "ends." or "*" "/" stay together instead of being matched piece by
  * piece to different places. Among equally good matchings the one whose
  * matches come last wins. */
static void match_middle_weighted(const Tok *ta, size_t na, const Tok *tb, size_t nb, uint8_t *ka,
                                  uint8_t *kb) {
    size_t w = nb + 1, cells;
    if (!checked_mul(na + 1, w, &cells)) return;
    /* f: best score of a[0..i) against b[0..j); g: the same when the last
     * tokens a[i-1] and b[j-1] are matched with each other (-1 if they differ) */
    int32_t *f = xcalloc(cells, sizeof *f);
    int32_t *g = xmalloc(cells * sizeof *g);
    for (size_t c = 0; c < cells; c++) g[c] = -1;
    for (size_t i = 1; i <= na; i++) {
        for (size_t j = 1; j <= nb; j++) {
            int32_t up = f[(i - 1) * w + j], left = f[i * w + j - 1];
            int32_t best = up >= left ? up : left;
            if (tok_eq(&ta[i - 1], &tb[j - 1])) {
                int32_t wt = tok_weight(&ta[i - 1]);
                int32_t gv = f[(i - 1) * w + j - 1] + wt;
                int32_t prev = g[(i - 1) * w + j - 1];
                if (prev >= 0 && prev + wt + run_bonus(ta, i) > gv) gv = prev + wt + run_bonus(ta, i);
                g[i * w + j] = gv;
                if (gv > best) best = gv;
            }
            f[i * w + j] = best;
        }
    }
    size_t i = na, j = nb;
    bool chained = false; /* the match above this cell continued a run: this one must be in it */
    while (i > 0 && j > 0) {
        size_t c = i * w + j;
        if (chained || (g[c] >= 0 && f[c] == g[c])) {
            int32_t wt = tok_weight(&ta[i - 1]);
            ka[i - 1] = 1;
            kb[j - 1] = 1;
            int32_t prev = g[(i - 1) * w + j - 1];
            chained = prev >= 0 && prev + wt + run_bonus(ta, i) == g[c];
            i--;
            j--;
        } else if (f[(i - 1) * w + j] >= f[i * w + j - 1]) {
            i--;
        } else {
            j--;
        }
    }
    free(f);
    free(g);
}

/* Gives up small matches that are surrounded by changes, in both texts, and
 * hold no word: a run of blanks, punctuation or line breaks is not worth
 * keeping apart from the changes around it (it would split one change into
 * pieces).
 * Returns true when it changed anything. */
static bool squash(const Tok *ta, size_t na, uint8_t *ka, const Tok *tb, size_t nb, uint8_t *kb) {
    size_t ca = 0, cb = 0;
    for (size_t i = 0; i < na; i++) ca += ka[i];
    for (size_t j = 0; j < nb; j++) cb += kb[j];
    if (ca != cb || ca == 0) return false;
    size_t *ma = xmalloc(ca * sizeof *ma), *mb = xmalloc(cb * sizeof *mb);
    size_t n = 0;
    for (size_t i = 0; i < na; i++)
        if (ka[i]) ma[n++] = i;
    n = 0;
    for (size_t j = 0; j < nb; j++)
        if (kb[j]) mb[n++] = j;

    bool changed = false;
    size_t k = 0;
    while (k < ca) {
        size_t e = k; /* the run of matches [k, e] that sit side by side in both */
        while (e + 1 < ca && ma[e + 1] == ma[e] + 1 && mb[e + 1] == mb[e] + 1) e++;
        bool word = false;
        for (size_t x = k; x <= e; x++)
            if (ta[ma[x]].cls == 0 || ta[ma[x]].cls == 3) word = true; /* a line break that lines up stays */
        bool before = (ma[k] > 0 && !ka[ma[k] - 1]) || (mb[k] > 0 && !kb[mb[k] - 1]);
        bool after = (ma[e] + 1 < na && !ka[ma[e] + 1]) || (mb[e] + 1 < nb && !kb[mb[e] + 1]);
        if (!word && before && after) {
            for (size_t x = k; x <= e; x++) {
                ka[ma[x]] = 0;
                kb[mb[x]] = 0;
            }
            changed = true;
        }
        k = e + 1;
    }
    free(ma);
    free(mb);
    (void)tb;
    return changed;
}

 /* Marks the tokens the two sequences have in common: the equal start, the
  * equal end, and a longest common subsequence of what lies between. Returns
  * false when the middle was too long to match (its tokens stay unmarked). */
static bool match_tokens(const Tok *ta, size_t na, const Tok *tb, size_t nb, uint8_t *ka,
                         uint8_t *kb, size_t max_middle, bool block) {
    size_t pre = 0;
    while (pre < na && pre < nb && tok_eq(&ta[pre], &tb[pre])) {
        ka[pre] = kb[pre] = 1;
        pre++;
    }
    size_t suf = 0;
    while (suf < na - pre && suf < nb - pre && tok_eq(&ta[na - 1 - suf], &tb[nb - 1 - suf])) {
        ka[na - 1 - suf] = kb[nb - 1 - suf] = 1;
        suf++;
    }
    size_t ma = na - pre - suf, mb = nb - pre - suf;
    if (ma == 0 || mb == 0) return true;
    if (ma > max_middle || mb > max_middle) return false;
    if (block) {
        match_middle_weighted(ta + pre, ma, tb + pre, mb, ka + pre, kb + pre);
        while (squash(ta, na, ka, tb, nb, kb)) {
        } 
    } else {
            match_middle(ta + pre, ma, tb + pre, mb, ka + pre, kb + pre);
    }
    return true;
}

static size_t matched_bytes(const Tok *t, size_t n, const uint8_t *kept) {
    size_t m = 0;
    for (size_t i = 0; i < n; i++)
        if (kept[i]) m += t[i].len;
    return m;
}

static bool blank_gap(const char *s, size_t from, size_t to) {
    for (size_t i = from; i < to; i++)
        if (s[i] != ' ' && s[i] != '\t') return false;
    return true;
}

/* Appends the byte ranges of unmatched tokens, joining neighbours and
 * ranges separated only by blanks. */
static void collect(const Tok *t, size_t n, const uint8_t *kept, Vec *out) {
    size_t first = out->len;
    for (size_t i = 0; i < n; i++) {
        if (kept[i]) continue;
        size_t start = t[i].off, end = t[i].off + t[i].len;
        if (out->len > first) {
            Span *last = vec_at(out, out->len - 1);
            if (start == last->end || blank_gap(t[i].p - t[i].off, last->end, start)) {
                last->end = end;
                continue;
            }
        }
        Span *sp = vec_push(out);
        sp->start = start;
        sp->end = end;
    }
}

static bool spacing_only(const Tok *t, size_t n, const uint8_t *kept, size_t i) {
    if (t[i].cls != 1) return false;
    return (i + 1 == n || t[i + 1].p == NULL) && i > 0 && kept[i - 1];
}


/* Whether each line of a side has something in common with the other side:
 * a word or punctuation mark that was matched. A blank line has when the
 * line break before it was matched (the break after it, for the first line).
 * `has` gets one entry per line, indexed by line - first. */
static void lines_in_common(const Tok *t, size_t n, const uint8_t *kept, size_t first, size_t count,
                            uint8_t *has) {
    uint8_t *words = xcalloc(count ? count : 1, 1);   /* the line has a word or punctuation mark */
    uint8_t *brk_in = xcalloc(count ? count : 1, 1);  /* the break before it was matched */
    uint8_t *brk_out = xcalloc(count ? count : 1, 1); /* the break after it was matched */
    for (size_t i = 0; i < n; i++) {
        size_t l = t[i].line - first;
        if (l >= count) continue;
        if (t[i].p == NULL) {
            if (kept[i]) {
                brk_in[l] = 1;
                if (l > 0) brk_out[l - 1] = 1;
            }
        } else if (t[i].cls != 1) {
            words[l] = 1;
            if (kept[i]) has[l] = 1;
        }
    }
    for (size_t l = 0; l < count; l++) {
        if (words[l]) continue;
        has[l] = brk_in[l] || brk_out[l]; /* blank line */
    }
    free(words);
    free(brk_in);
    free(brk_out);
}

/* A line that starts with a run of punctuation (a comment lead like three slashes) also
 * starts a line on the other side: such a lead is no change, whatever the
 * rest of the line says. Marks the tokens of those leads, and the blanks
 * before and after them, in skip. Only lines that have something in common
 * with the other side are looked at; a run is at least two bytes. */
static void lead_runs(const Tok *t, size_t n, const uint8_t *kept, const uint8_t *has, size_t first,
                      const Tok *o, size_t no, uint8_t *skip) {
    /* the leads of the other side: [start, end) pointers */
    Vec leads;
    vec_init(&leads, sizeof(const char *[2]));
    for (size_t j = 0; j < no; j++) {
        bool line_start = j == 0 || o[j - 1].p == NULL;
        if (!line_start || o[j].p == NULL) continue;
        size_t k = j;
        while (k < no && o[k].p != NULL && o[k].cls == 1) k++;
        size_t b = k;
        while (k < no && o[k].p != NULL && o[k].cls == 2) k++;
        if (k - b >= 2) {
            const char **e = vec_push(&leads);
            e[0] = o[b].p;
            e[1] = o[k - 1].p + o[k - 1].len;
        }
    }
    for (size_t i = 0; i < n; i++) {
        bool line_start = i == 0 || t[i - 1].p == NULL;
        if (!line_start || t[i].p == NULL || !has[t[i].line - first]) continue;
        size_t k = i;
        while (k < n && t[k].p != NULL && t[k].cls == 1) k++;
        size_t b = k;
        while (k < n && t[k].p != NULL && t[k].cls == 2 && !kept[k]) k++;
        if (k - b < 2) continue;
        const char *s = t[b].p, *e = t[k - 1].p + t[k - 1].len;
        bool same = false;
        for (size_t x = 0; x < leads.len && !same; x++) {
            const char *const *l = vec_at(&leads, x);
            same = (size_t)(l[1] - l[0]) == (size_t)(e - s) && memcmp(l[0], s, (size_t)(e - s)) == 0;
        }
        if (!same) continue;
        for (size_t x = i; x < k; x++) skip[x] = 1;
        if (k < n && t[k].p != NULL && t[k].cls == 1) skip[k] = 1;
    }
    vec_free(&leads);
}

/* An indent that is only longer or shorter than the indent of the line it is
 * matched with is no change: marks the leading blanks (in skip) of lines
 * whose first match has a partner that also follows leading blanks. */
static void indent_changes(const Tok *t, size_t n, const uint8_t *kept, const Tok *o, size_t no,
                           const uint8_t *ko, uint8_t *skip) {
    size_t *po = xmalloc((no ? no : 1) * sizeof *po), c = 0;
    for (size_t j = 0; j < no; j++)
        if (ko[j]) po[c++] = j;
    size_t k = 0; /* index of the next kept token of t among the kept ones */
    for (size_t i = 0; i < n; i++) {
        if (!kept[i]) continue;
        size_t my = k++;
        bool first_kept = true; /* the first matched token on its line */
        for (size_t x = i; x > 0 && t[x - 1].p != NULL; x--)
            if (kept[x - 1]) first_kept = false;
        if (!first_kept || my >= c) continue;
        size_t j = po[my];
        bool o_indent = j > 0 && o[j - 1].cls == 1 && o[j - 1].p != NULL && (j == 1 || o[j - 2].p == NULL);
        bool t_indent = i > 0 && t[i - 1].cls == 1 && t[i - 1].p != NULL && (i == 1 || t[i - 2].p == NULL);
        if (o_indent && t_indent && !kept[i - 1]) skip[i - 1] = 1;
    }
    free(po);
}

/* The same for a block: ranges never join across lines, and the line breaks
 * themselves are not marked. Lines with nothing in common are left to
 * the caller (their `has` entry is 0). */
static void collect_block(const Tok *t, size_t n, const uint8_t *kept, const uint8_t *has, size_t first,
                          const uint8_t *skip, Vec *out) {
    for (size_t i = 0; i < n; i++) {
        if (kept[i] || t[i].p == NULL) continue;
        if (!has[t[i].line - first] || skip[i]) continue;
        if (spacing_only(t, n, kept, i)) continue;
        if (t[i].cls == 1 && i > 0 && i + 1 < n && t[i - 1].p != NULL && t[i + 1].p != NULL &&
            kept[i - 1] && kept[i + 1]) { /* only blanks between two matches: a thin line */
            BlockSpan *pt = vec_push(out);
            pt->line = t[i].line;
            pt->span.start = pt->span.end = t[i].off;
            pt->whole = false;
            continue;
        }
        size_t start = t[i].off, end = t[i].off + t[i].len;
        if (out->len > 0) {
            BlockSpan *last = vec_at(out, out->len - 1);
            if (last->line == t[i].line &&
                (start == last->span.end ||
                 blank_gap(t[i].p - t[i].off, last->span.end, start))) {
                last->span.end = end;
                continue;
            }
        }
        BlockSpan *b = vec_push(out);
        b->line = t[i].line;
        b->span.start = start;
        b->span.end = end;
        b->whole = false;
    }
}

/* Lines with nothing in common are one span each; the indent of such a line
 * stays out of it: a different indent is no change. */
static void whole_lines(const Tok *t, size_t n, const BlockLine *lines, size_t first,
                        size_t count, const uint8_t *has, Vec *out) {
    size_t *indent = xcalloc(count ? count : 1, sizeof *indent);
    for (size_t i = 0; i < n; i++) {
        if (t[i].p == NULL || t[i].cls != 1 || (i > 0 && t[i - 1].p != NULL)) continue;
        size_t l = t[i].line - first;
        if (l < count && !has[l]) indent[l] = t[i].off + t[i].len;
    }
    for (size_t l = 0; l < count; l++) {
        if (has[l]) continue;
        BlockSpan *b = vec_push(out);
        b->line = first + l;
        b->span.start = indent[l];
        b->span.end = lines[first + l].len;
        b->whole = indent[l] == 0;
        if (indent[l] != 0) {
            BlockSpan *tl = vec_push(out);
            tl->line = first + l;
            tl->span.start = tl->span.end = SIZE_MAX;
            tl->tail = true;
        }
    }
    free(indent);
}

/* A line break that follows a matched token on both sides is a match too. */
static void pair_breaks(const Tok *ta, size_t na, uint8_t *ka, const Tok *tb, size_t nb, uint8_t *kb) {
    size_t i = 0, j = 0;
    for (;;) {
        while (i < na && !ka[i]) i++;
        while (j < nb && !kb[j]) j++;
        if (i >= na || j >= nb) break;
        if (i + 1 < na && j + 1 < nb && ta[i].p != NULL && tb[j].p != NULL && ta[i + 1].p == NULL &&
            tb[j + 1].p == NULL && !ka[i + 1] && !kb[j + 1]) {
            ka[i + 1] = kb[j + 1] = 1;
        }
        i++;
        j++;
    }
}

/* Lines whose break to the next line has no partner on the other side. */
static void collect_tails(const Tok *t, size_t n, const uint8_t *kept, const uint8_t *has, size_t first,
                          size_t count, Vec *out) {
    for (size_t i = 0; i < n; i++) {
        if (t[i].p != NULL || kept[i] || t[i].line <= first) continue;
        size_t l = t[i].line - first - 1;
        if (l >= count || !has[l]) continue;
        BlockSpan *b = vec_push(out);
        b->line = first + l;
        b->span.start = b->span.end = SIZE_MAX;
        b->whole = false;
        b->tail = true;
    }
}

static bool real_token(const Tok *t) {
    return t->p != NULL && t->cls != 1;
}

/* Thin lines: where two matched tokens sit side by side in `x` but the
 * other text `y` has words between their partners, that is where words
 * were left out of x. The point is the end of the first token, which must
 * be a blank (or the end of the line) for a line to be drawn on it. */
static void collect_points(const Tok *tx, const uint8_t *kx, size_t nx, const Tok *ty, const uint8_t *ky,
                           size_t ny, const uint8_t *has_x, size_t first_x, Vec *out) {
    size_t *mx = xmalloc((nx ? nx : 1) * sizeof *mx), *my = xmalloc((ny ? ny : 1) * sizeof *my);
    size_t cx = 0, cy = 0;
    for (size_t i = 0; i < nx; i++)
        if (kx[i]) mx[cx++] = i;
    for (size_t j = 0; j < ny; j++)
        if (ky[j]) my[cy++] = j;
    if (cx == cy) {
        for (size_t k = 0; k + 1 < cx; k++) {
            const Tok *l = &tx[mx[k]], *r = &tx[mx[k + 1]];
            if (l->p == NULL || r->p == NULL || l->line != r->line || !has_x[l->line - first_x]) continue;
            bool x_gap = false, y_gap = false;
            for (size_t i = mx[k] + 1; i < mx[k + 1]; i++)
                if (real_token(&tx[i]) || tx[i].p == NULL) x_gap = true;
            for (size_t j = my[k] + 1; j < my[k + 1]; j++)
                if (real_token(&ty[j])) y_gap = true;
            if (x_gap || !y_gap) continue;
            BlockSpan *b = vec_push(out);
            b->line = l->line;
            bool inner_blank = l->cls == 1 && mx[k] > 0 && tx[mx[k] - 1].p != NULL; /* not the indent */
            b->span.start = b->span.end = inner_blank ? l->off : l->off + l->len;
            b->whole = false;
        }
    }
    free(mx);
    free(my);
}

static int cmp_block_span(const void *x, const void *y) {
    const BlockSpan *a = x, *b = y;
    if (a->line != b->line) return a->line < b->line ? -1 : 1;
    if (a->span.start != b->span.start) return a->span.start < b->span.start ? -1 : 1;
    return a->span.end < b->span.end ? -1 : a->span.end > b->span.end ? 1 : 0;
}

bool word_diff(const char *a, size_t an, const char *b, size_t bn, Vec *sa, Vec *sb) {
    if (an > WORDDIFF_MAX_LINE || bn > WORDDIFF_MAX_LINE) return false;

    Vec va, vb;
    vec_init(&va, sizeof(Tok));
    vec_init(&vb, sizeof(Tok));
    tokenize(a, an, 0, &va);
    tokenize(b, bn, 0, &vb);
    size_t na = va.len, nb = vb.len;
    const Tok *ta = va.data, *tb = vb.data;
    uint8_t *ka = xcalloc(na ? na : 1, 1);
    uint8_t *kb = xcalloc(nb ? nb : 1, 1);

    match_tokens(ta, na, tb, nb, ka, kb, MAX_MIDDLE, false);
    
    bool ok = true;
    size_t longer = an > bn ? an : bn;
    if (matched_bytes(ta, na, ka) * 10 < longer * 3) { /* under 30% in common: not worth marking */
        ok = false;
    } else {
        collect(ta, na, ka, sa);
        collect(tb, nb, kb, sb);
    }

    free(ka);
    free(kb);
    vec_free(&va);
    vec_free(&vb);
    return ok;
}

bool word_diff_block(const BlockLine *lines, size_t nd, size_t na, Vec *out) {
    if (nd == 0 || na == 0 || nd + na > WORDDIFF_BLOCK_MAX_LINES) return false;
    for (size_t i = 0; i < nd + na; i++)
        if (lines[i].len > WORDDIFF_MAX_LINE) return false;

    Vec va, vb;
    vec_init(&va, sizeof(Tok));
    vec_init(&vb, sizeof(Tok));
    for (size_t i = 0; i < nd; i++) {
        if (i > 0) line_break(&va, i);
        tokenize(lines[i].text, lines[i].len, i, &va);
    }
    for (size_t j = 0; j < na; j++) {
        if (j > 0) line_break(&vb, nd + j);
        tokenize(lines[nd + j].text, lines[nd + j].len, nd + j, &vb);
    }
    size_t n1 = va.len, n2 = vb.len;
    const Tok *ta = va.data, *tb = vb.data;
    uint8_t *ka = xcalloc(n1 ? n1 : 1, 1);
    uint8_t *kb = xcalloc(n2 ? n2 : 1, 1);

    bool ok = match_tokens(ta, n1, tb, n2, ka, kb, MAX_BLOCK_MIDDLE, true);
    if (ok) {
        pair_breaks(ta, n1, ka, tb, n2, kb);
        size_t start = out->len;
        uint8_t *has_a = xcalloc(nd, 1), *has_b = xcalloc(na, 1);
        lines_in_common(ta, n1, ka, 0, nd, has_a);
        lines_in_common(tb, n2, kb, nd, na, has_b);
        uint8_t *skip_a = xcalloc(n1 ? n1 : 1, 1), *skip_b = xcalloc(n2 ? n2 : 1, 1);
        lead_runs(ta, n1, ka, has_a, 0, tb, n2, skip_a);
        lead_runs(tb, n2, kb, has_b, nd, ta, n1, skip_b);
        indent_changes(ta, n1, ka, tb, n2, kb, skip_a);
        indent_changes(tb, n2, kb, ta, n1, ka, skip_b);
        collect_block(ta, n1, ka, has_a, 0, skip_a, out);
        collect_block(tb, n2, kb, has_b, nd, skip_b, out);
        free(skip_a);
        free(skip_b);
        whole_lines(ta, n1, lines, 0, nd, has_a, out);
        whole_lines(tb, n2, lines, nd, na, has_b, out);
        collect_tails(ta, n1, ka, has_a, 0, nd, out);
        collect_tails(tb, n2, kb, has_b, nd, na, out);
        collect_points(ta, ka, n1, tb, kb, n2, has_a, 0, out);
        collect_points(tb, kb, n2, ta, ka, n1, has_b, nd, out);
        if (out->len > start) {
            qsort((BlockSpan *)out->data + start, out->len - start, sizeof(BlockSpan), cmp_block_span);
            size_t w = start; /* drop repeated points */
            for (size_t r = start; r < out->len; r++) {
                const BlockSpan *c = vec_at(out, r);
                if (w > start) {
                    const BlockSpan *p = vec_at(out, w - 1);
                    if (c->line == p->line && c->span.start == p->span.start && c->span.end == p->span.end) continue;
                }
                *(BlockSpan *)vec_at(out, w++) = *c;
            }
            out->len = w;
        }
        free(has_a);
        free(has_b);
    }

    free(ka);
    free(kb);
    vec_free(&va);
    vec_free(&vb);
    return ok;
}
