#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.py.h"

static void add(struct text *t, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    t->len += vsprintf((char *) t->data + t->len, format, args);
    va_end(args);
}
static void add_part(struct text *t, struct part p)
{
    for (size_t i = 0; i < p.len; i++)
        add(t, "%c", p.data[i] ? p.data[i] : '.');
}

/* What was in the message, as text. */
static struct text describe(void *self, struct message m)
{
    (void) self;
    struct text t = {malloc(1000), 0};
    add(&t, "%.*s", (int) m.type.len, m.type.data);
    if (m.status != NULL)
        add(&t, " status=%d", *m.status);
    if (m.headers != NULL && m.headers->len == 0)
        add(&t, " none");
    for (size_t i = 0; m.headers != NULL && i < m.headers->len; i++) {
        add(&t, " ");
        add_part(&t, m.headers->items[i]._0);
        add(&t, ":");
        add_part(&t, m.headers->items[i]._1);
    }
    if (m.extra != NULL)
        poke(m.extra);
    if (m.body != NULL) {
        add(&t, " body=");
        add_part(&t, *m.body);
    }
    if (m.more_body != NULL)
        add(&t, " more=%d", *m.more_body);
    if (m.text != NULL)
        add(&t, " text=%s", m.text);
    if (m.extra != NULL)
        add(&t, " extra");
    return t;
}
static int move_to(void *self, struct point p, linkpy_object last) { (void) self; (void) last; return p.x + p.y; }

int main(void)
{
    const struct sender send = {describe, NULL};
    const struct mover move = {move_to, NULL};
    if (run(send, move) != 1)
        return 1;
    printf("messages: ok\n");
    return 0;
}
