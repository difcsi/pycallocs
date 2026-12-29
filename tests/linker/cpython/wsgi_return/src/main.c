#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "wsgi.py.h"

struct answer { char body[64]; size_t len; int failed; };

static void append(struct answer *a, unsigned char *data, size_t len)
{
    if (a->len + len < sizeof a->body)
        memcpy(a->body + a->len, data, len);
    a->len += len;
    free(data);
}

/* The whole of a server's side. */
static struct answer serve(int app)
{
    struct answer a = {{0}, 0, 0};
    struct unit_wsgi_meta meta = {"GET", "/index"};
    struct unit_wsgi_response r = py_call(app, meta);

    if (r.kind == WSGI_BYTES)
        append(&a, r.u.body.data, r.u.body.len);
    else if (r.kind == WSGI_ITER)
    {
        struct unit_wsgi_chunk c;
        while ((c = r.u.next()).kind == CHUNK_DATA)
            append(&a, c.u.data.data, c.u.data.len);
        a.failed = c.kind == CHUNK_ERROR;
        linkpy_release(r.u.next);
    }
    else
        a.failed = 1;
    return a;
}

static int gives(int app, const char *body, int failed)
{
    struct answer a = serve(app);
    if (strcmp(a.body, body) == 0 && a.failed == failed)
        return 1;
    printf("app %d: '%s' failed=%d, expected '%s' failed=%d\n", app, a.body, a.failed, body, failed);
    return 0;
}

static void *once(void *ok)
{
    *(int *) ok = gives(0, "hello world", 0);
    return NULL;
}

static void *fifty(void *ok)
{
    *(int *) ok = 1;
    for (int i = 0; i < 50; i++)
        *(int *) ok &= gives(1, "GET /index", 0);
    return NULL;
}

int main(void)
{
    int ok = gives(0, "hello world", 0) & gives(1, "GET /index", 0) & gives(2, "plain", 0)
             & gives(3, "", 1) & gives(4, "part", 1);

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
