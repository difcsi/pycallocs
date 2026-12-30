#ifndef LINKPY_DLFCN_H
#define LINKPY_DLFCN_H

/* <dlfcn.h>, also for Python modules: a name that ends in .py is a module's.
 * To be included by a stub header, with the types of the functions:
 *
 *     typedef struct reply handler(struct request r);
 *
 *     void *module = dlopen("wsgi.py", RTLD_NOW);
 *     handler *application = dlsym(module, "application");
 *     if (application == NULL)
 *         fprintf(stderr, "%s\n", dlerror());
 *
 * The module's own header, wsgi.py.h, says `extern handler application;`, and linkpytypes
 * makes wsgi.py-types.so of it. RTLD_LAZY opens a module without that, for linkpy_cast.
 */
#include <dlfcn.h>
#include <string.h>
#include "linkpy.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Before anything else of LinkPy's: the interpreter that it will start has this home,
 * a virtual environment or the directory of an installation, and ignores PYTHONPATH and
 * the like. -1 if it has started; dlerror() says so. That the home is no good shows in
 * the first dlopen of a module. */
int linkpy_python_home(const char *home);

void *linkpy_module_open(const char *name, int flags);
int linkpy_module_close(void *handle);
/* Whether LinkPy made this handle, or it is NULL after an error of LinkPy's
 * that this thread has not read. */
int linkpy_is_handle(void *handle);
void *linkpy_symbol(void *handle, const char *name);
void *linkpy_cast_symbol(void *symbol, const char *type);
char *linkpy_error(void);

#ifdef __cplusplus
}
#endif

/* In the program itself, whose RUNPATH and place in the search order count. */
static inline void *linkpy_dlopen(const char *name, int flags)
{
    const size_t len = name != NULL ? strlen(name) : 0;
    return len > 3 && strcmp(name + len - 3, ".py") == 0 ? linkpy_module_open(name, flags) : dlopen(name, flags);
}
static inline void *linkpy_dlsym(void *handle, const char *name)
{
    return linkpy_is_handle(handle) ? linkpy_symbol(handle, name) : dlsym(handle, name);
}
static inline int linkpy_dlclose(void *handle)
{
    return linkpy_is_handle(handle) ? linkpy_module_close(handle) : dlclose(handle);
}
static inline char *linkpy_dlerror(void)
{
    char *error = linkpy_error();
    return error != NULL ? error : dlerror();
}

#undef dlopen
#undef dlsym
#undef dlclose
#undef dlerror
#define dlopen(name, flags) linkpy_dlopen(name, flags)
#define dlsym(handle, name) linkpy_dlsym(handle, name)
#define dlclose(handle) linkpy_dlclose(handle)
#define dlerror() linkpy_dlerror()

/* A function of the type `type`, a typedef of a stub header, that calls the
 * symbol. NULL if it cannot be called; dlerror() says why. */
#define linkpy_cast(symbol, type) ((type *) linkpy_cast_symbol(symbol, #type))

#endif
