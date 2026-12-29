#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "wsgi.py.h"

struct answer { char head[64]; char body[64]; size_t len; int failed; };

/* What start_response and write get as self. */
struct context { struct answer *a; };

static void append(struct answer *a, const unsigned char *data, size_t len)
{
    if (a->len + len < sizeof a->body)
        memcpy(a->body + a->len, data, len);
    a->len += len;
}

static void write_body(void *self, struct wsgi_bytes data)
{
    append(((struct context *) self)->a, data.data, data.len);
}

static struct wsgi_write start_response(void *self, struct wsgi_str status, struct wsgi_headers headers,
                                        linkpy_object exc_info)
{
    struct answer *a = ((struct context *) self)->a;
    struct wsgi_write write = {write_body, self};
    if (a == NULL)
    {
        linkpy_raise("start_response() is called outside of WSGI request processing");
        return write;
    }
    int n = snprintf(a->head, sizeof a->head, "%.*s", (int) status.len, status.data);
    for (size_t i = 0; i < headers.len; i++)
    {
        const struct wsgi_header h = headers.items[i];
        n += snprintf(a->head + n, sizeof a->head - n, "|%.*s: %.*s", (int) h.name.len, h.name.data,
                      (int) h.value.len, h.value.data);
    }
    snprintf(a->head + n, sizeof a->head - n, "%s", exc_info != NULL ? "|exc_info" : "");
    return write;
}

/* The whole of a server's side. */
static struct answer serve(int app)
{
    static _Thread_local struct context context;
    struct answer a = {{0}, {0}, 0, 0};
    struct unit_wsgi_meta meta = {"GET", "/index"};
    context.a = &a;
    struct unit_wsgi_response r = py_call(app, meta, (struct wsgi_start_response) {start_response, &context});

    if (r.kind == WSGI_BYTES)
    {
        append(&a, r.u.body.data, r.u.body.len);
        free(r.u.body.data);
    }
    else if (r.kind == WSGI_ITER)
    {
        struct unit_wsgi_chunk c;
        while ((c = r.u.next()).kind == CHUNK_DATA)
        {
            append(&a, c.u.data.data, c.u.data.len);
            free(c.u.data.data);
        }
        a.failed = c.kind == CHUNK_ERROR;
        linkpy_release(r.u.next);
    }
    else
        a.failed = 1;
    context.a = NULL;
    return a;
}

static int gives(int app, const char *head, const char *body, int failed)
{
    struct answer a = serve(app);
    if (strcmp(a.head, head) == 0 && strcmp(a.body, body) == 0 && a.failed == failed)
        return 1;
    printf("app %d: '%s' '%s' failed=%d, expected '%s' '%s' failed=%d\n", app, a.head, a.body, a.failed,
           head, body, failed);
    return 0;
}

static int hello(void)
{
    return gives(0, "200 OK|Content-Type: text/plain|X-Name: \xe9", "hello world", 0);
}

static void *once(void *ok)
{
    *(int *) ok = hello();
    return NULL;
}

static void *fifty(void *ok)
{
    *(int *) ok = 1;
    for (int i = 0; i < 50; i++)
        *(int *) ok &= gives(1, "200 OK", "GET /index", 0) & gives(5, "201 Created", "first then this", 0);
    return NULL;
}

int main(void)
{
    int ok = hello() & gives(1, "200 OK", "GET /index", 0) & gives(2, "200 OK", "plain", 0)
             & gives(3, "", "", 1) & gives(4, "200 OK", "part", 1) & gives(5, "201 Created", "first then this", 0)
             & gives(6, "", "", 1) & gives(7, "500 Oops|exc_info", "sorry", 0) & gives(8, "200 OK", "plain", 0)
             & start_late();

    int thread_ok[3] = {0, 0, 0};
    pthread_t t[3];
    pthread_create(&t[0], NULL, once, &thread_ok[0]);
    pthread_join(t[0], NULL);

    const int before = ticks();
    pthread_create(&t[1], NULL, fifty, &thread_ok[1]);
    pthread_create(&t[2], NULL, fifty, &thread_ok[2]);
    pthread_join(t[1], NULL);
    pthread_join(t[2], NULL);
    struct timespec pause = {0, 50 * 1000 * 1000};
    nanosleep(&pause, NULL);
    const int ticked = ticks() - before;

    printf("wsgi_return: apps %d, threads %d %d %d, python thread ticked %d times\n",
           ok, thread_ok[0], thread_ok[1], thread_ok[2], ticked);
    return ok && thread_ok[0] && thread_ok[1] && thread_ok[2] && ticked > 0 ? 0 : 1;
}
