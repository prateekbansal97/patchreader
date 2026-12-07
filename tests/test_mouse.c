/* Mouse reports from the terminal (SGR mode) and the Base64 text of a copy. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "fuzz.h"
#include "input.h"
#include "util.h"

/* Exact-size heap copy so ASan flags any read past n. */
static unsigned char *heap(const char *s, size_t n) {
    unsigned char *p = xmalloc(n ? n : 1);
    if (n) memcpy(p, s, n);
    return p;
}

static size_t parse(const char *s, size_t n, Key *k) {
    unsigned char *p = heap(s, n);
    size_t used = key_parse(p, n, k);
    free(p);
    return used;
}

#define MOUSE(lit, ev, px, py)                                   \
    do {                                                         \
        Key k_;                                                  \
        size_t used_ = parse(lit, sizeof(lit) - 1, &k_);         \
        CHECK(used_ == sizeof(lit) - 1);                         \
        CHECK(k_.type == KEY_MOUSE);                             \
        CHECK(k_.ch == (uint32_t)(ev));                          \
        CHECK(k_.x == (px) && k_.y == (py));                     \
    } while (0)

#define IGNORED(lit)                                             \
    do {                                                         \
        Key k_;                                                  \
        size_t used_ = parse(lit, sizeof(lit) - 1, &k_);         \
        CHECK(used_ == sizeof(lit) - 1);                         \
        CHECK(k_.type == KEY_NONE);                              \
    } while (0)

#define INCOMPLETE(lit)                                          \
    do {                                                         \
        Key k_;                                                  \
        CHECK(parse(lit, sizeof(lit) - 1, &k_) == 0);            \
    } while (0)

static void test_events(void) {
    MOUSE("\x1b[<0;10;5M", MOUSE_PRESS, 10, 5);
    MOUSE("\x1b[<0;10;5m", MOUSE_RELEASE, 10, 5);
    MOUSE("\x1b[<32;11;6M", MOUSE_DRAG, 11, 6);
    MOUSE("\x1b[<64;3;4M", MOUSE_WHEEL_UP, 3, 4);
    MOUSE("\x1b[<65;3;4M", MOUSE_WHEEL_DOWN, 3, 4);
    MOUSE("\x1b[<0;1;1M", MOUSE_PRESS, 1, 1);
    MOUSE("\x1b[<0;250;300M", MOUSE_PRESS, 250, 300); /* wider than the old byte-sized reports */
    MOUSE("\x1b[<0;1000;2000m", MOUSE_RELEASE, 1000, 2000);
    /* modifier bits (shift 4, alt 8, ctrl 16) do not change which button it is */
    MOUSE("\x1b[<4;5;5M", MOUSE_PRESS, 5, 5);
    MOUSE("\x1b[<16;5;5M", MOUSE_PRESS, 5, 5);
    MOUSE("\x1b[<68;5;5M", MOUSE_WHEEL_LEFT, 5, 5);  /* Shift + wheel: sideways */
    MOUSE("\x1b[<69;5;5M", MOUSE_WHEEL_RIGHT, 5, 5);
    MOUSE("\x1b[<66;5;5M", MOUSE_WHEEL_LEFT, 5, 5);  /* a sideways wheel */
    MOUSE("\x1b[<67;5;5M", MOUSE_WHEEL_RIGHT, 5, 5);
    MOUSE("\x1b[<80;5;5M", MOUSE_WHEEL_UP, 5, 5);    /* Ctrl + wheel: still up */
}

static void test_other_buttons_ignored(void) {
    IGNORED("\x1b[<1;5;5M");   /* middle button */
    IGNORED("\x1b[<2;5;5M");   /* right button */
    IGNORED("\x1b[<35;5;5M");  /* motion with no button */
}

/* Reports that are not well formed: never a mouse event, and something is always consumed. */
#define BROKEN(lit)                                              \
    do {                                                         \
        Key k_;                                                  \
        size_t used_ = parse(lit, sizeof(lit) - 1, &k_);         \
        CHECK(used_ >= 1 && used_ <= sizeof(lit) - 1);           \
        CHECK(k_.type == KEY_NONE);                              \
    } while (0)

static void test_malformed(void) {
    IGNORED("\x1b[<0;5M");     /* too few numbers */
    IGNORED("\x1b[<0;5;5X");   /* wrong final byte */
    BROKEN("\x1b[<0;5;5;7M");  /* too many numbers: stops at the extra ';' */
    BROKEN("\x1b[<a;5;5M");
    BROKEN("\x1b[<0;5;x5M");
    /* a number that is missing counts as 0 */
    MOUSE("\x1b[<;5;5M", MOUSE_PRESS, 5, 5);
    MOUSE("\x1b[<0;;M", MOUSE_PRESS, 0, 0);
    /* huge numbers do not overflow */
    MOUSE("\x1b[<0;99999999999999999999;1M", MOUSE_PRESS, 999999, 1); /* stops growing once past 100000 */
}

static void test_incomplete(void) {
    INCOMPLETE("\x1b[<");
    INCOMPLETE("\x1b[<0");
    INCOMPLETE("\x1b[<0;");
    INCOMPLETE("\x1b[<0;10;5");
    INCOMPLETE("\x1b[<0;10;");
}

static void test_in_a_stream(void) {
    /* several reports and keys in a row are taken one at a time */
    const char s[] = "\x1b[<0;2;3M\x1b[<32;4;5Mq\x1b[<0;4;5m";
    size_t n = sizeof s - 1;
    unsigned char *p = heap(s, n);
    size_t at = 0;
    Key k;
    size_t u = key_parse(p + at, n - at, &k);
    CHECK(u > 0 && k.type == KEY_MOUSE && k.ch == MOUSE_PRESS);
    at += u;
    u = key_parse(p + at, n - at, &k);
    CHECK(u > 0 && k.type == KEY_MOUSE && k.ch == MOUSE_DRAG && k.x == 4 && k.y == 5);
    at += u;
    u = key_parse(p + at, n - at, &k);
    CHECK(u == 1 && k.type == KEY_CHAR && k.ch == 'q');
    at += u;
    u = key_parse(p + at, n - at, &k);
    CHECK(u > 0 && k.type == KEY_MOUSE && k.ch == MOUSE_RELEASE);
    at += u;
    CHECK(at == n);
    free(p);
}

static void test_arrow_keys_unchanged(void) {
    Key k;
    CHECK(parse("\x1b[A", 3, &k) == 3 && k.type == KEY_UP);
    CHECK(parse("\x1b[5~", 4, &k) == 4 && k.type == KEY_PGUP);
    CHECK(parse("\x1b[Z", 3, &k) == 3 && k.type == KEY_BTAB);
    CHECK(parse("\x1b[1;5C", 6, &k) == 6); /* a modified arrow is still consumed whole */
    /* ordinary keys leave the mouse position at zero */
    CHECK(parse("a", 1, &k) == 1 && k.x == 0 && k.y == 0);
}

static void test_describe(void) {
    char buf[32];
    Key k = {KEY_MOUSE, MOUSE_PRESS, 1, 1};
    key_describe(k, buf, sizeof buf);
    CHECK(strcmp(buf, "mouse") == 0);
}

/* Any bytes at all: never read past the input, never consume more than was given. */
static void test_random_bytes(void) {
    g_rng = 777u;
    static const char alphabet[] = "\x1b[<;0123456789MmAB~ q";
    for (int iter = 0; iter < 30000; iter++) {
        size_t n = rnd() % 24;
        unsigned char *p = xmalloc(n ? n : 1);
        for (size_t i = 0; i < n; i++) {
            p[i] = rnd() % 3 == 0 ? (unsigned char)(rnd() & 0xff) : (unsigned char)alphabet[rnd() % (sizeof alphabet - 1)];
        }
        Key k;
        size_t used = key_parse(p, n, &k);
        CHECK(used <= n);
        if (k.type == KEY_MOUSE) {
            CHECK(used > 0);
            CHECK(k.ch <= MOUSE_WHEEL_RIGHT);
            CHECK(k.x >= 0 && k.y >= 0);
        }
        free(p);
    }
}

/* ---- Base64 (RFC 4648 test vectors) ---- */

static void b64(const char *in, size_t n, const char *want) {
    Buf b;
    buf_init(&b);
    buf_base64(&b, in, n);
    CHECK(strcmp(b.data, want) == 0);
    CHECK(b.len == strlen(want));
    buf_free(&b);
}

static void test_base64(void) {
    b64("", 0, "");
    b64("f", 1, "Zg==");
    b64("fo", 2, "Zm8=");
    b64("foo", 3, "Zm9v");
    b64("foob", 4, "Zm9vYg==");
    b64("fooba", 5, "Zm9vYmE=");
    b64("foobar", 6, "Zm9vYmFy");
    b64("\x00\xff\xfe", 3, "AP/+");
    b64("\xfb\xff", 2, "+/8=");
    b64("a\nb", 3, "YQpi");

    /* appends to what is there */
    Buf b;
    buf_init(&b);
    buf_puts(&b, "\x1b]52;c;");
    buf_base64(&b, "hi", 2);
    buf_putc(&b, '\a');
    CHECK(strcmp(b.data, "\x1b]52;c;aGk=\a") == 0);
    buf_free(&b);

    /* the length is always a multiple of four, whatever the size */
    for (size_t n = 0; n < 200; n++) {
        char *p = xmalloc(n ? n : 1);
        for (size_t i = 0; i < n; i++) p[i] = (char)(i * 7);
        Buf r;
        buf_init(&r);
        buf_base64(&r, p, n);
        CHECK(r.len == (n + 2) / 3 * 4);
        for (size_t i = 0; i < r.len; i++) {
            char c = r.data[i];
            CHECK((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/' || c == '=');
        }
        buf_free(&r);
        free(p);
    }
}

int main(void) {
    printf("test_mouse\n");
    test_events();
    test_other_buttons_ignored();
    test_malformed();
    test_incomplete();
    test_in_a_stream();
    test_arrow_keys_unchanged();
    test_describe();
    test_random_bytes();
    test_base64();
    TEST_DONE();
}
