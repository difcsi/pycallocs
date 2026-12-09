#include <stdio.h>
#include <string.h>
#include "mymod.py.h"

// Each call fails in Python or on the way back: a C host has no way to take
// the error, so the call prints the traceback and aborts, naming the
// function, rather than return a value. argv[1] picks the call.
int main(int argc, char **argv)
{
    const char *which = argc > 1 ? argv[1] : "boom";
    if (strcmp(which, "boom") == 0)
        printf("Result: %d\n", boom(1));
    else if (strcmp(which, "notint") == 0)
        printf("Result: %d\n", notint());
    else if (strcmp(which, "toobig") == 0)
        printf("Result: %d\n", toobig());
    else if (strcmp(which, "negative") == 0)
        printf("Result: %u\n", negative());
    else if (strcmp(which, "toobigf") == 0)
        printf("Result: %ld\n", toobigf());
    return 0;
}
