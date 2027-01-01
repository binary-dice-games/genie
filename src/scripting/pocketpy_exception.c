/* MIT License © 2026 Binary Dice Games */
/**
 * @file pocketpy_exception.c
 * @brief PocketPy's exceptions with fully initialized traceback entries
 *        (spec/23_scripting/DESIGN.md section 5.5).
 *
 * Built instead of PocketPy's `PyException.c`, which it includes with the
 * replaced function renamed. PocketPy sets the `locals` and `globals` of a
 * traceback entry only while its own debugger is attached, but its garbage
 * collector always marks them: an exception alive during a collection made it
 * follow whatever the memory held before.
 */
#include "pocketpy/interpreter/vm.h"
#include "pocketpy/objects/error.h"
#include "pocketpy/objects/exception.h"

#define py_BaseException__stpush upstream_py_BaseException__stpush
#include "extern/pocketpy/src/public/PyException.c"
#undef py_BaseException__stpush

void py_BaseException__stpush(py_Frame* frame, py_Ref self, SourceData_ src, int lineno, const char* func_name) {
  const c11_vector* entries = &((BaseException*)py_touserdata(self))->stacktrace;
  const int before = entries->length;
  upstream_py_BaseException__stpush(frame, self, src, lineno, func_name);
  if (entries->length > before && py_debugger_status() != 1) {
    BaseExceptionFrame* entry = c11__at(BaseExceptionFrame, entries, before);
    py_newnil(&entry->locals);
    py_newnil(&entry->globals);
  }
}
