/* MIT License © 2026 Binary Dice Games */
/**
 * @file pocketpy_debug.h
 * @brief VM-internal helpers for the script debugger
 *        (spec/58_script_debugger/DESIGN.md sections 3.3, 4.3 and 4.6).
 *
 * Implemented in C (pocketpy_debug.c) for the same reason as
 * pocketpy_sandbox.h: they read PocketPy's internal frame, exception and VM
 * structures, which the public `pocketpy.h` API does not expose. Every
 * function acts on the *current* VM (`py_switchvm`). Frames are passed as
 * `py_Frame*` (an opaque type in the public header).
 */
#ifndef GENIE_POCKETPY_DEBUG_H
#define GENIE_POCKETPY_DEBUG_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @name Debugger-private VM registers
 * PocketPy gives each VM user registers (`py_getreg(i)`), unreachable from
 * Python. The script debugger keeps the built-in `eval`/`exec` (captured
 * before the sandbox scrub deletes them) and its variable-reference list in
 * these. No other genie code uses registers.
 * @{
 */
#define GENIE_PK_REG_DEBUG_EVAL 9
#define GENIE_PK_REG_DEBUG_EXEC 10
#define GENIE_PK_REG_DEBUG_VARS 11
#define GENIE_PK_REG_DEBUG_HELPERS 12
#define GENIE_PK_REG_DEBUG_SAVED_EXC 13
/** @} */

typedef struct py_Frame py_Frame;

/** @brief The frame that called @p frame, or NULL for an outermost frame. */
py_Frame* genie_pk_dbg_frame_back(py_Frame* frame);

/**
 * @brief Name of the function @p frame runs, or `"<module>"` for module-level
 *        code and `"<string>"`-style names for dynamic code.
 */
const char* genie_pk_dbg_frame_name(py_Frame* frame);

/** @brief 1 if @p frame runs module-level code (its locals are its globals). */
int genie_pk_dbg_frame_is_module(py_Frame* frame);

/** @brief 1 if an exception is propagating in the current VM. */
int genie_pk_dbg_exc_pending(void);

/** @brief Type (`py_Type`) of the propagating exception; 0 if none. */
int genie_pk_dbg_exc_type(void);

/**
 * @brief Identity of the propagating exception object (NULL if none), used
 *        to report one stop per exception while it unwinds several frames.
 */
const void* genie_pk_dbg_exc_identity(void);

/**
 * @brief Visit the frames an exception recorded while unwinding (innermost
 *        first): source file, line and function name (may be NULL).
 * @param exc An exception object (`py_Ref`), or NULL for the propagating one.
 */
void genie_pk_dbg_exc_frames(
    void* exc,
    void (*fn)(const char* file, int line, const char* name, void* ctx),
    void* ctx);

/**
 * @brief Interpreter state the debugger must not disturb while it runs code
 *        during a stop: the pending exception, the last return value, the
 *        value-stack top and the tracer's previous line.
 */
typedef struct genie_pk_dbg_state genie_pk_dbg_state;

/**
 * @brief Save the state above and clear the pending exception, so code can
 *        be evaluated. Pair with genie_pk_dbg_restore().
 */
genie_pk_dbg_state* genie_pk_dbg_save(void);

/** @brief Restore and free a state from genie_pk_dbg_save(). */
void genie_pk_dbg_restore(genie_pk_dbg_state* state);

#ifdef __cplusplus
}
#endif

#endif /* GENIE_POCKETPY_DEBUG_H */
