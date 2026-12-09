#include <stdio.h>
#include "mymod.py.h"

// boom raises: a C host has no way to take the error, so the call prints the
// traceback and aborts, naming the function, rather than return a value.
int main(void)
{
    printf("Result: %d\n", boom(1));
    return 0;
}
