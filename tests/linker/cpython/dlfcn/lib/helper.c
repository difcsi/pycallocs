int dlfcn_helper(void) { return 42; }

/* Loaded last, this library ends after LinkPy's, and Python with that. */
static void (*at_end)(void);
void dlfcn_at_end(void (*fn)(void)) { at_end = fn; }
__attribute__((destructor)) static void end(void)
{
    if (at_end)
        at_end();
}
