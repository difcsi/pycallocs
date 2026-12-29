#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "strs.py.h"

// A string on the heap, passed by name and through a function pointer. Compiled by
// alaska it is a handle: the shim gets it by name, and its address by pointer.
int main()
{
    int (*volatile fp)(const char *) = length;
    char *volatile s = malloc(6);
    strcpy(s, "hello");
    int named = length(s), pointed = fp(s);
    printf("length returned: %d, through a pointer: %d\n", named, pointed);
    free(s);
    return (named == 5 && pointed == 5) ? 0 : 1;
}
