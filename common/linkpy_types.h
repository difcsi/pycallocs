#ifndef LINKPY_TYPES_H
#define LINKPY_TYPES_H

/* What a type library, which linkpytypes makes from a Python module's header, exports
 * as `const struct linkpy_types linkpy_types`. */
#define LINKPY_TYPES_VERSION 1

struct linkpy_declared {
    const char *name;
    const char *description;    /* equal for the same type */
    const char *type;           /* for messages */
    int is_struct;              /* of methods, else a function */
};

struct linkpy_types {
    int version;
    const struct linkpy_declared *names;    /* up to one without a name */
};

#endif
