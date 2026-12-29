#include <pthread.h>
#include <stdio.h>
#include "locals.py.h"

static void *three(void *ok)
{
    *(int *) ok = bump() == 1 && bump() == 2 && bump() == 3;
    return NULL;
}

int main(void)
{
    int ok = bump() == 1 && bump() == 2;
    for (int i = 0; i < 3; i++)
    {
        pthread_t t;
        int thread_ok = 0;
        pthread_create(&t, NULL, three, &thread_ok);
        pthread_join(t, NULL);
        ok = ok && thread_ok && dropped() == i + 1;
    }
    ok = ok && bump() == 3;
    printf("thread_local: %s\n", ok ? "ok" : "lost");
    return !ok;
}
