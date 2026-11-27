/* MIT License © 2026 Binary Dice Games */
/**
 * @file pocketpy_sandbox.h
 * @brief VM-internal sandbox helpers for PocketPy (spec/23_scripting/
 *        DESIGN.md section 5.2).
 *
 * Implemented in C (pocketpy_sandbox.c) because they need PocketPy's
 * internal VM structures (module tree, type table, watchdog state), which
 * the public `pocketpy.h` API does not expose. Every function acts on the
 * *current* VM (`py_switchvm`).
 */
#ifndef GENIE_POCKETPY_SANDBOX_H
#define GENIE_POCKETPY_SANDBOX_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Enforce the module and built-in allowlists on the current VM.
 *
 * - Every registered module not in @p allowed_modules (other than
 *   `builtins`/`__main__`) has its dict cleared, so importing it yields an
 *   empty module.
 * - Every type defined by such a module, plus PocketPy's `stdc` raw-memory
 *   types, has its type dict cleared and is marked final, so an instance or
 *   type object reached indirectly is inert.
 * - `type.__subclasses__` is removed (it would otherwise enumerate every
 *   type in the VM, including the ones above).
 * - Every built-in name not in @p allowed_builtins is deleted.
 * - Each of @p denied_lazy_modules (PocketPy's embedded pure-Python libraries
 *   that are not allowed) is pre-registered as an empty module, so a later
 *   `import` finds the empty module instead of loading the library.
 *
 * @return Number of modules scrubbed.
 */
int genie_pk_scrub(const char* const* allowed_modules,
                   int n_allowed_modules,
                   const char* const* allowed_builtins,
                   int n_allowed_builtins,
                   const char* const* denied_lazy_modules,
                   int n_denied_lazy_modules);

/**
 * @brief Arm the current VM's watchdog so the next bytecode raises
 *        `TimeoutError`. Safe to call from allocator/trace hooks.
 */
void genie_pk_force_timeout(void);

/**
 * @brief Visit every registered module path of the current VM.
 * @param fn Callback receiving each module path and @p ctx.
 */
void genie_pk_for_each_module(void (*fn)(const char* path, void* ctx), void* ctx);

#ifdef __cplusplus
}
#endif

#endif /* GENIE_POCKETPY_SANDBOX_H */
