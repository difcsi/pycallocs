/* Test extension: the transition experiments.
 *
 * Each call_native* function is Python-callable and reaches c_function()
 * through a different kind of "transition": a native frame whose frame
 * information describes the calling *Python* frame as its caller.
 *
 *   call_native_cpython the patched CPython's own entry point,
 *                       _Py_CallNativeFromPython         <- what linkpy uses
 *   call_native_split   the same shim standing alone: truthful .eh_frame +
 *                       Python-view .debug_frame, P stashed in the frame
 *   call_native         asm shim, rules in .eh_frame, P stashed in the frame
 *   call_native_tlsvar  rules attached inline to this compiled C function,
 *                       P read from a thread-local of this module
 *   call_native_tls     asm shim, P read from the thread state via fs_base
 *   call_native_inline  inline rules, P via fs_base
 *                       (the two fs_base variants need a gdb that maps DWARF
 *                       register 58; stock gdb 17.1 does not)
 *
 * P is the current _PyInterpreterFrame*.  The shims here only describe the
 * step from native code to the first Python frame; the rules for Python
 * frames themselves, and their names, come from the patched CPython.
 */
#define _GNU_SOURCE
#include <Python.h>
#include <execinfo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>

#include "cfi_gen.h"   /* PY_SHIM_TLS_CFI_ASM, PY_SHIM_TLSVAR_CFI_ASM */

/* The native function the debugger stops in.  With PYSHIM_BACKTRACE set it
 * also prints what the in-process unwinder (glibc backtrace) sees; with
 * PYSHIM_SLEEP=N it prints its pid, lets any process trace it, and sleeps N
 * seconds, for tools that look at a running process (eu-stack -p). */
__attribute__((noinline)) void c_function(void)
{
    const char *nap = getenv("PYSHIM_SLEEP");
    if (nap) {
        prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY, 0, 0, 0);
        printf("%d\n", (int)getpid());
        fflush(stdout);
        sleep((unsigned)atoi(nap));
    }
    if (getenv("PYSHIM_BACKTRACE")) {
        void *pcs[64];
        int n = backtrace(pcs, 64);
        fprintf(stderr, "glibc backtrace(): %d frames\n", n);
        for (int i = 0; i < n; i++) {
            fprintf(stderr, "  #%d %p\n", i, pcs[i]);
        }
    }
}

/* ---- transitions ----------------------------------------------------------- */

/* From the patched CPython (Include/internal/pycore_unwind.h). */
void _Py_CallNativeFromPython(void (*thunk)(void *), void *env);
void _PyCode_RegisterNames(void);

static void thunk_c_function(void *env) { c_function(); }
static PyObject *call_native_cpython(PyObject *self, PyObject *noargs)
{
    _Py_CallNativeFromPython(thunk_c_function, NULL);
    Py_RETURN_NONE;
}

void shim_call(void (*fn)(void), struct _PyInterpreterFrame *P);
static PyObject *call_native(PyObject *self, PyObject *noargs)
{
    _PyCode_RegisterNames();
    shim_call(c_function, PyThreadState_Get()->current_frame);
    Py_RETURN_NONE;
}

/* The retrofit shape for a generated wrapper: call through a shim that has a
 * truthful .eh_frame and a Python-view .debug_frame. */
void linkpy_transition(void (*thunk)(void *), void *env, struct _PyInterpreterFrame *P);
static PyObject *call_native_split(PyObject *self, PyObject *noargs)
{
    _PyCode_RegisterNames();
    linkpy_transition(thunk_c_function, NULL, PyThreadState_Get()->current_frame);
    Py_RETURN_NONE;
}

/* The transition attached to a call site inside ordinary compiled code: the
 * compiler lays out this frame; we only add rules around the call.
 * volatile: the only reader is the debugger, so the store must survive. */
__thread struct _PyInterpreterFrame *volatile pyshim_frame;
static PyObject *call_native_tlsvar(PyObject *self, PyObject *noargs)
{
    _PyCode_RegisterNames();
    pyshim_frame = PyThreadState_Get()->current_frame;
    __asm__ volatile(".cfi_remember_state\n" PY_SHIM_TLSVAR_CFI_ASM);
    c_function();
    __asm__ volatile(".cfi_restore_state");
    Py_RETURN_NONE;
}

void shim_call_tls(void (*fn)(void));
static PyObject *call_native_tls(PyObject *self, PyObject *noargs)
{
    _PyCode_RegisterNames();
    shim_call_tls(c_function);
    Py_RETURN_NONE;
}

static PyObject *call_native_inline(PyObject *self, PyObject *noargs)
{
    _PyCode_RegisterNames();
    __asm__ volatile(".cfi_remember_state\n" PY_SHIM_TLS_CFI_ASM);
    c_function();
    __asm__ volatile(".cfi_restore_state");
    Py_RETURN_NONE;
}

static PyMethodDef methods[] = {
    {"call_native_cpython", call_native_cpython, METH_NOARGS, "CPython's _Py_CallNativeFromPython."},
    {"call_native", call_native, METH_NOARGS, "asm shim, rules in .eh_frame."},
    {"call_native_split", call_native_split, METH_NOARGS, "asm shim, split .eh_frame/.debug_frame."},
    {"call_native_tlsvar", call_native_tlsvar, METH_NOARGS, "inline rules, P from a module thread-local."},
    {"call_native_tls", call_native_tls, METH_NOARGS, "asm shim, P via fs_base."},
    {"call_native_inline", call_native_inline, METH_NOARGS, "inline rules, P via fs_base."},
    {NULL, NULL, 0, NULL},
};
static struct PyModuleDef mod = {PyModuleDef_HEAD_INIT, "pyshim", NULL, -1, methods};
PyMODINIT_FUNC PyInit_pyshim(void) { return PyModule_Create(&mod); }
