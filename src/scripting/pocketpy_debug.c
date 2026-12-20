/* MIT License © 2026 Binary Dice Games */
/**
 * @file pocketpy_debug.c
 * @brief VM-internal script debugger helpers (see pocketpy_debug.h).
 */
#include "src/scripting/pocketpy_debug.h"

#include "pocketpy/interpreter/frame.h"
#include "pocketpy/interpreter/vm.h"
#include "pocketpy/objects/exception.h"
#include "pocketpy/pocketpy.h"

struct genie_pk_dbg_state {
  py_TValue last_retval;
  py_TValue* sp;
  SourceLocation prev_loc;
  int had_exc;
};

py_Frame* genie_pk_dbg_frame_back(py_Frame* frame) {
  return frame != NULL ? frame->f_back : NULL;
}

int genie_pk_dbg_frame_is_module(py_Frame* frame) {
  /* Module code runs with special locals and no locals object (pk_exec);
   * eval/exec with explicit locals has a dict, a function call has fast
   * locals (is_locals_special false). */
  return frame != NULL && frame->is_locals_special &&
      (frame->locals == NULL || py_isnil(frame->locals));
}

const char* genie_pk_dbg_frame_name(py_Frame* frame) {
  if (frame == NULL || frame->co == NULL || frame->co->name == NULL)
    return "<unknown>";
  if (genie_pk_dbg_frame_is_module(frame))
    return "<module>";
  return frame->co->name->data;
}

int genie_pk_dbg_exc_pending(void) {
  return !py_isnil(&pk_current_vm->unhandled_exc);
}

int genie_pk_dbg_exc_type(void) {
  py_TValue* exc = &pk_current_vm->unhandled_exc;
  return py_isnil(exc) ? 0 : (int)exc->type;
}

const void* genie_pk_dbg_exc_identity(void) {
  py_TValue* exc = &pk_current_vm->unhandled_exc;
  if (py_isnil(exc) || !exc->is_ptr)
    return NULL;
  return exc->_obj;
}

void genie_pk_dbg_exc_frames(
    void* exc,
    void (*fn)(const char* file, int line, const char* name, void* ctx),
    void* ctx) {
  py_Ref ref = exc != NULL ? (py_Ref)exc : &pk_current_vm->unhandled_exc;
  if (ref == NULL || py_isnil(ref) || !py_issubclass(ref->type, tp_BaseException))
    return;
  BaseException* ud = py_touserdata(ref);
  for (int i = 0; i < ud->stacktrace.length; i++) {
    BaseExceptionFrame* f = c11__at(BaseExceptionFrame, &ud->stacktrace, i);
    fn(f->src != NULL ? f->src->filename->data : "<unknown>",
       f->lineno,
       f->name != NULL ? f->name->data : NULL,
       ctx);
  }
}

genie_pk_dbg_state* genie_pk_dbg_save(void) {
  VM* vm = pk_current_vm;
  genie_pk_dbg_state* state = PK_MALLOC(sizeof(genie_pk_dbg_state));
  state->last_retval = vm->last_retval;
  state->sp = vm->stack.sp;
  state->prev_loc = vm->trace_info.prev_loc;
  if (state->prev_loc.src != NULL)
    PK_INCREF(state->prev_loc.src);
  /* The pending exception is parked in a register (a GC root) while code
   * runs, so nothing that code raises or clears can lose it. */
  state->had_exc = !py_isnil(&vm->unhandled_exc);
  if (state->had_exc) {
    *py_getreg(GENIE_PK_REG_DEBUG_SAVED_EXC) = vm->unhandled_exc;
    py_newnil(&vm->unhandled_exc);
  }
  return state;
}

void genie_pk_dbg_restore(genie_pk_dbg_state* state) {
  VM* vm = pk_current_vm;
  vm->last_retval = state->last_retval;
  vm->stack.sp = state->sp;
  if (vm->trace_info.prev_loc.src != NULL)
    PK_DECREF(vm->trace_info.prev_loc.src);
  vm->trace_info.prev_loc = state->prev_loc; /* keeps the reference taken */
  if (state->had_exc) {
    vm->unhandled_exc = *py_getreg(GENIE_PK_REG_DEBUG_SAVED_EXC);
    py_newnil(py_getreg(GENIE_PK_REG_DEBUG_SAVED_EXC));
  } else {
    py_newnil(&vm->unhandled_exc);
  }
  PK_FREE(state);
}
