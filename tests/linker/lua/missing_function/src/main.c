#include <stdio.h>
#include "mytest.lua.h"

// divide() stays referenced, so libinit.so stays a load-time dependency, but is
// never called: the test is that the program gets here at all.
int main(int argc, char **argv)
{
    (void)argv;
    printf("Hello from main!\n");
    if (argc > 1)
        printf("Result: %f\n", divide(6, 3));
    return 0;
}
