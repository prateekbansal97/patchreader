#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "history.h"
#include "input.h"
#include "model.h"
#include "nav.h"
#include "patch.h"
#include "render.h"
#include "term.h"
#include "text.h"
#include "util.h"

#define PR_VERSION "1.1.0"

static void usage(FILE *out) {
    fputs("usage: patchreader [options] <patch-file | ->\n"
          "\n"
          "Read-only terminal viewer for .patch / .diff files.\n"
          "\n"
          "options:\n"
          "  --no-color     draw without colors (also set by NO_COLOR)\n"
          "  --list         print one summary line per file and exit\n"
          "  --no-history   do not read or write ~/.patchreader_history (earlier searches)\n"
          "  --no-mouse     do not use the mouse (the terminal selects text itself)\n"
          "  --dump         print every file's rows as plain text and exit\n"
          "  -h, --help     show this help\n"
          "  -V, --version  show version\n",
          out);
}

static void dump_file(const Patch *patch, const FileDiff *f) {
    Model m;
    model_build(&m, patch, f);
    printf("=== %c %s\n", diffstatus_letter(f->status), filediff_path(f));
    Buf line;
    buf_init(&line);
    for (size_t k = 0; k < m.rows.len; k++) {
        const Row *r = vec_at(&m.rows, k);
        if (r->kind == ROW_WAVE) continue;
        buf_clear(&line);
        text_window(&line, r->text, r->len, 0, SIZE_MAX);
        if (r->kind == ROW_HUNK || r->kind == ROW_NOTE) {
            printf("%s\n", line.data);
            continue;
        }
        char sign = (char)(r->kind == ROW_ADD ? '+' : r->kind == ROW_DEL ? '-' : ' ');
        if (r->old_no) printf("%*zu ", (int)m.old_w, r->old_no);
        else printf("%*s ", (int)m.old_w, "");
        if (r->new_no) printf("%*zu ", (int)m.new_w, r->new_no);
        else printf("%*s ", (int)m.new_w, "");
        printf("%c %s%s\n", sign, line.data, r->no_eol ? "  [no newline]" : "");
    }
    buf_free(&line);
    model_free(&m);
}

static bool want_truecolor(void) {
    const char *c = getenv("COLORTERM");
    return c && (strstr(c, "truecolor") || strstr(c, "24bit"));
}

/* Adds the newest search to the history file. The file is read again first so
 * that searches made in other windows are kept. Failing is fine: a history
 * that cannot be written must not stop the viewer. */
static void remember(const char *path, const Nav *n) {
    History disk;
    history_init(&disk);
    history_load(&disk, path);
    history_add(&disk, n->query, n->query_len);
    history_save(&disk, path);
}

/* Sends the selected text to the terminal's clipboard (the OSC 52 escape). */
static void copy_selection(const Model *m, Nav *n) {
    enum { MAX_COPY = 60000 }; /* many terminals ignore longer clipboard requests */
    Buf text;
    buf_init(&text);
    if (n->title_sel) buf_puts(&text, filediff_path(m->file));
    else render_selection_text(m, &n->sel, &text);
    if (text.len == 0) {
        snprintf(n->status, sizeof n->status, "Nothing to copy");
    } else if (text.len > MAX_COPY) {
        snprintf(n->status, sizeof n->status, "Selection too large to copy (%zu bytes)", text.len);
    } else {
        Buf seq;
        buf_init(&seq);
        buf_puts(&seq, "\x1b]52;c;");
        buf_base64(&seq, text.data, text.len);
        buf_putc(&seq, '\a');
        term_write(seq.data, seq.len);
        buf_free(&seq);
        snprintf(n->status, sizeof n->status, "Copied %zu bytes to the clipboard", text.len);
    }
    buf_free(&text);
}

static int run_ui(const Patch *patch, bool mono, bool keep_history, bool use_mouse) {
    Model m;
    model_build(&m, patch, vec_at(&patch->files, 0));
    if (!term_init()) {
        fprintf(stderr, "patchreader: cannot open the terminal\n");
        model_free(&m);
        return 1;
    }

    Nav nav;
    nav_init(&nav, patch->files.len);
    nav.patch = patch;
    nav.mouse = use_mouse;
    bool mouse_on = use_mouse;
    term_mouse(use_mouse);
    History hist;
    history_init(&hist);
    char hpath[1024];
    bool persist = keep_history && history_path(hpath, sizeof hpath);
    if (persist) history_load(&hist, hpath);
    nav.hist = &hist;
    RenderView v;
    memset(&v, 0, sizeof v);
    v.file_count = patch->files.len;
    v.truecolor = want_truecolor();
    v.mono = mono;
    v.patch = patch;

    Buf frame;
    buf_init(&frame);
    bool clear = true;
    while (!nav.quit) {
        term_size(&v.rows, &v.cols);
        size_t wrap_cols = nav.wrap ? render_wrap_cols(&m, nav.split, v.cols) : 0;
        if (nav.split != m.split || wrap_cols != m.wrap) { /* keep the same text at the top */
            size_t row = model_row_of_view(&m, nav.top);
            model_set_layout(&m, nav.split, wrap_cols);
            nav.top = model_view_of_row(&m, row);
        }
        if (nav.mouse != mouse_on) {
            mouse_on = nav.mouse;
            term_mouse(mouse_on);
        }
        v.sel = &nav.sel;
        v.title_sel = nav.title_sel;
        nav_clamp(&nav, &m, v.rows, v.cols);
        v.model = &m;
        v.file_idx = nav.file;
        v.top = nav.top;
        v.left = nav.left;
        v.picker = nav.mode == NAV_PICK;
        v.pick = nav.pick;
        v.pick_top = nav.pick_top;
        v.help = nav.mode == NAV_HELP;
        v.typing = nav.mode == NAV_SEARCH;
        v.typing_all = nav.typing_all;
        v.input = nav.input;
        v.input_len = nav.input_len;
        v.query = nav.query;
        v.query_len = nav.query_len;
        v.status = nav.status;

        buf_clear(&frame);
        if (clear) {
            buf_puts(&frame, "\x1b[2J");
            clear = false;
        }
        render_frame(&frame, &v);
        term_write(frame.data, frame.len);

        Key k = term_read_key_for(nav_tick_ms(&nav));
        if (k.type == KEY_NONE) { /* a drag held past the edge of the text scrolls on */
            nav_tick(&nav, &m, v.rows, v.cols);
            continue;
        }
        nav.now_ms = term_now_ms();
        if (k.type == KEY_RESIZE) clear = true;
        if (nav_key(&nav, k, &m, v.rows, v.cols)) {
            model_free(&m);
            model_build(&m, patch, vec_at(&patch->files, nav.file));
            model_set_layout(&m, nav.split, nav.wrap ? render_wrap_cols(&m, nav.split, v.cols) : 0);
            if (nav.top_is_row) nav.top = model_view_of_row(&m, nav.top);
            nav.top_is_row = false;
        }
        if (nav.copy) {
            nav.copy = false;
            copy_selection(&m, &nav);
        }
        if (nav.hist_dirty) {
            nav.hist_dirty = false;
            if (persist) remember(hpath, &nav);
        }
    }
    term_restore();
    buf_free(&frame);
    model_free(&m);
    return 0;
}

int main(int argc, char **argv) {
    bool list = false;
    bool dump = false;
    bool keep_history = true;
    bool use_mouse = true;
    const char *no_color_env = getenv("NO_COLOR");
    bool mono = no_color_env != NULL && no_color_env[0] != '\0';
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--list") == 0) {
            list = true;
            continue;
        }
        if (strcmp(a, "--no-color") == 0) {
            mono = true;
            continue;
        }
        if (strcmp(a, "--no-history") == 0) {
            keep_history = false;
            continue;
        }
        if (strcmp(a, "--no-mouse") == 0) {
            use_mouse = false;
            continue;
        }
        if (strcmp(a, "--dump") == 0) {
            dump = true;
            continue;
        }
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            usage(stdout);
            return 0;
        }
        if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            puts("patchreader " PR_VERSION);
            return 0;
        }
        if (strcmp(a, "--") == 0) {
            i++;
            break;
        }
        if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "patchreader: unknown option '%s'\n", a);
            usage(stderr);
            return 2;
        }
        break;
    }
    if (i != argc - 1) {
        usage(stderr);
        return 2;
    }
    const char *path = argv[i];

    Buf buf;
    buf_init(&buf);
    ReadStatus st = strcmp(path, "-") == 0 ? read_stream(stdin, &buf, PR_MAX_INPUT)
                                           : read_path(path, &buf, PR_MAX_INPUT);
    if (st == READ_IO) {
        fprintf(stderr, "patchreader: cannot read '%s': %s\n", path, strerror(errno));
        buf_free(&buf);
        return 1;
    }
    if (st == READ_TOO_BIG) {
        fprintf(stderr, "patchreader: '%s' is too large\n", path);
        buf_free(&buf);
        return 1;
    }

    Patch patch;
    ParseError perr;
    if (patch_parse(&patch, buf.data, buf.len, &perr) != 0) {
        if (perr.line)
            fprintf(stderr, "patchreader: %s:%zu: %s\n", path, perr.line, perr.msg);
        else
            fprintf(stderr, "patchreader: %s: %s\n", path, perr.msg);
        patch_free(&patch);
        buf_free(&buf);
        return 1;
    }
    if (!dump && !list && isatty(STDOUT_FILENO)) {
        int rc = run_ui(&patch, mono, keep_history, use_mouse);
        patch_free(&patch);
        buf_free(&buf);
        return rc;
    }
    for (size_t k = 0; k < patch.files.len; k++) {
        const FileDiff *f = vec_at(&patch.files, k);
        if (dump) {
            dump_file(&patch, f);
            continue;
        }
        printf("%c %s  +%zu -%zu  %zu hunk(s)%s\n", diffstatus_letter(f->status),
               filediff_path(f), f->adds, f->dels, f->hunks.len,
               f->is_binary ? "  [binary]" : "");
    }
    patch_free(&patch);

    buf_free(&buf);
    return 0;
}
