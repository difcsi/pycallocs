#include "linkpy_dlfcn.h"
struct text { enum { TEXT_ERROR, TEXT } kind; union { linkpy_str text; } u; };
typedef struct text get(void);
