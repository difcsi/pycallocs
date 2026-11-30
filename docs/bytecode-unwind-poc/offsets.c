/* Print the layout constants gencfi.py needs (see constants.sh).
 *   cc -I$BUILD -I$BUILD/Include -I$BUILD/Include/internal -o offsets offsets.c && ./offsets
 * ts_current_frame is the second number of tls= . */
#define Py_BUILD_CORE 1
#include "Python.h"
#include "pycore_interpframe_structs.h"
#include "pycore_code.h"
#include <stdio.h>
int main(void){
  printf("previous=%zu instr_ptr=%zu owner=%zu interp=%d code_hdr=%zu codeunit=%zu ts_current_frame=%zu\n",
    offsetof(struct _PyInterpreterFrame, previous), offsetof(struct _PyInterpreterFrame, instr_ptr),
    offsetof(struct _PyInterpreterFrame, owner), FRAME_OWNED_BY_INTERPRETER,
    offsetof(PyCodeObject, co_code_adaptive), sizeof(_Py_CODEUNIT), offsetof(PyThreadState, current_frame));
  return 0; }
