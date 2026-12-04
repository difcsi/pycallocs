/* A C program that calls into Python: main() -> run_plugin() -> the Python
 * function plugin.handle(), which calls back into C (host.report).
 * Stopped in report_impl(), a debugger shows the C program's own frames on
 * both sides of the Python ones.  "host direct" makes the call back without
 * the transition, which is what a debugger shows today.  See run.sh. */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <stdio.h>
#include <string.h>

/* From the patched CPython (Include/internal/pycore_unwind.h). */
void _Py_CallNativeFromPython(void (*thunk)(void *), void *env);

/* The C function Python calls back: the debugger stops here. */
__attribute__((noinline)) void report_impl(long value)
{
    printf("report: %ld\n", value);
}

static void report_thunk(void *env) { report_impl(*(long *)env); }
static int direct;      /* "host direct": call back without the transition */

static PyObject *host_report(PyObject *self, PyObject *arg)
{
    long value = PyLong_AsLong(arg);
    if (value == -1 && PyErr_Occurred()) return NULL;
    if (direct)
        report_impl(value);                                 /* as today */
    else
        _Py_CallNativeFromPython(report_thunk, &value);     /* the transition */
    Py_RETURN_NONE;
}

static PyMethodDef host_methods[] = {
    {"report", host_report, METH_O, "Hand a number back to the C program."},
    {NULL, NULL, 0, NULL}
};
static struct PyModuleDef host_module = {
    PyModuleDef_HEAD_INIT, "host", NULL, -1, host_methods
};
static PyObject *PyInit_host(void) { return PyModule_Create(&host_module); }

/* C calls into Python here. */
__attribute__((noinline)) static int run_plugin(PyObject *handle, long n)
{
    PyObject *result = PyObject_CallFunction(handle, "l", n);
    if (!result) { PyErr_Print(); return 1; }
    Py_DECREF(result);
    return 0;
}

int main(int argc, char **argv)
{
    direct = argc > 1 && strcmp(argv[1], "direct") == 0;
    PyImport_AppendInittab("host", PyInit_host);
    Py_Initialize();
    PyObject *plugin = PyImport_ImportModule("plugin");
    if (!plugin) { PyErr_Print(); return 1; }
    PyObject *handle = PyObject_GetAttrString(plugin, "handle");
    int status = run_plugin(handle, 3);
    Py_DECREF(handle);
    Py_DECREF(plugin);
    return Py_FinalizeEx() < 0 ? 1 : status;
}
