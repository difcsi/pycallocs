#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "objects.py.h"

struct source { const char *text; size_t at; int broken; };

static struct wsgi_data take(struct source *s, size_t n)
{
    struct wsgi_data d = {malloc(n + 1), n};
    memcpy(d.data, s->text + s->at, n);
    s->at += n;
    return d;
}

static size_t left(struct source *s) { return strlen(s->text + s->at); }

static size_t line(struct source *s, size_t most)
{
    const char *end = strchr(s->text + s->at, '\n');
    const size_t n = end != NULL ? (size_t) (end - s->text - s->at) + 1 : left(s);
    return n < most ? n : most;
}

static struct wsgi_data read_input(void *self, const ssize_t *size)
{
    struct wsgi_data nothing = {NULL, 0};
    if (size != NULL && *size < -1)
    {
        linkpy_raise("no such size");
        return nothing;
    }
    size_t n = left(self);
    return take(self, size != NULL && *size >= 0 && (size_t) *size < n ? (size_t) *size : n);
}

static struct wsgi_data readline_input(void *self, const ssize_t *size)
{
    struct source *s = self;
    if (size != NULL && *size == -3)
        s->broken = 2;
    return take(s, line(s, size != NULL && *size >= 0 ? (size_t) *size : (size_t) -1));
}

static struct wsgi_lines readlines_input(void *self, linkpy_object hint)
{
    struct wsgi_lines lines = {malloc(10 * sizeof *lines.items), 0};
    (void) hint;
    while (left(self) > 0)
    {
        lines.items[lines.len] = take(self, line(self, (size_t) -1));
        lines.len++;
    }
    return lines;
}

static struct wsgi_line next_input(void *self)
{
    struct source *s = self;
    struct wsgi_line l = {LINE_END, {{NULL, 0}}};
    if (s->broken > 0)
    {
        l.kind = LINE_ERROR;
        if (s->broken-- == 2)
            linkpy_raise("broken");
    }
    else if (left(s) > 0)
    {
        l.kind = LINE_DATA;
        l.u.data = take(s, line(s, (size_t) -1));
    }
    return l;
}

static int count(void *self, int step, const _Bool *twice, const double *factor)
{
    const int by = twice != NULL && *twice ? 2 * step : step;
    return *(int *) self += factor != NULL ? (int) (by * *factor) : by;
}

static void reset(void *self) { *(int *) self = 0; }

static struct word next_word(void *self)
{
    static const char *const texts[] = {"a", NULL, "b"};
    int *at = self;
    struct word w = {WORD_END, {NULL}};
    if (*at < 3)
        w = (struct word) {WORD_TEXT, {texts[(*at)++]}};
    return w;
}

static int numbers[4];

static struct counter make(void *self)
{
    (void) self;
    return (struct counter) {count, reset, &numbers[2]};
}

int main(void)
{
    const struct entry entries[] = {
        {{"a", 1}, {count, reset, &numbers[0]}},
        {{"b", 1}, {count, reset, &numbers[1]}},
    };
    const struct counters counters = {entries, 2};
    const struct maker maker = {make, NULL};
    const struct words words = {next_word, reset, &numbers[3]};
    struct answer a;
    int failed = 0;

    for (int which = 0; ; which++)
    {
        struct source source = {"one\ntwo\nthree", 0, 0};
        struct wsgi_input input = {read_input, readline_input, readlines_input, next_input, &source};
        numbers[2] = numbers[3] = 0;
        a = run(which, input, counters, maker, words);
        if (a.kind != ANSWER_INT || a.u.i < 0)
            break;
        failed += a.u.i != 1;
    }
    failed += a.kind != ANSWER_INT;

    numbers[2] = 0;
    a = later();
    failed += a.kind != ANSWER_INT || a.u.i != 1;

    struct wsgi_input incomplete = {read_input, NULL, readlines_input, next_input, NULL};
    failed += run(0, incomplete, counters, maker, words).kind != ANSWER_ERROR;
    if (failed == 0)
        printf("object: ok\n");
    return failed != 0;
}
