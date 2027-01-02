/* MIT License © 2026 Binary Dice Games */
/**
 * @file pocketpy_hooks.h
 * @brief Allocator and clock hooks force-included into every PocketPy
 *        translation unit (spec/23_scripting/DESIGN.md sections 5.1, 5.5).
 *
 * **Clock.** PocketPy's watchdog compares `clock()` against a deadline
 * (`ceval.c`). `clock()` measures process CPU time across every thread and,
 * with a 32-bit `clock_t` (wasm32), wraps after ~36 minutes -- both wrong for
 * a per-callback budget. `clock` is therefore redirected to
 * `genie_pk_clock()`, a monotonic wall clock relative to an epoch that
 * script_vm resets at the start of every top-level VM entry, so values stay
 * small and positive.
 *
 * **Heap.**
 * Force-included into every PocketPy translation unit (see the root
 * CMakeLists.txt's genie_pocketpy target) so that PocketPy's own
 * `PK_MALLOC`/`PK_REALLOC`/`PK_FREE` macros (extern/pocketpy/include/
 * pocketpy/config.h, guarded by `#ifndef PK_MALLOC`) route through genie's
 * allocator. Every block carries a small header recording its size and the
 * VM index that allocated it, so `genie_pk_alloc_bytes()` reports a live
 * per-VM total even though PocketPy itself has one process-global allocator.
 */
#ifndef GENIE_POCKETPY_HOOKS_H
#define GENIE_POCKETPY_HOOKS_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Allocate @p size bytes, charged to the current accounting VM. */
void* genie_pk_malloc(size_t size);
/** @brief Resize a block from genie_pk_malloc(); NULL behaves as malloc. */
void* genie_pk_realloc(void* ptr, size_t size);
/** @brief Free a block from genie_pk_malloc(); NULL is a no-op. */
void genie_pk_free(void* ptr);

/**
 * @brief Select which VM index (0-15) new allocations are charged to.
 *        Called by script_vm whenever it switches the current PocketPy VM.
 */
void genie_pk_alloc_set_vm(int index);
/** @brief Bytes currently allocated by VM @p index (0-15). */
int64_t genie_pk_alloc_bytes(int index);
/** @brief The same with genie's block headers: what the VM costs the process. */
int64_t genie_pk_alloc_footprint(int index);
/**
 * @brief Hard cap for VM @p index in bytes (0 = unlimited). An allocation
 *        that pushes the VM past its cap still succeeds (PocketPy has no
 *        allocation-failure path) but forces a pending timeout so the
 *        running script stops at its next bytecode.
 */
void genie_pk_alloc_set_cap(int index, int64_t cap_bytes);
/** @brief True once VM @p index exceeded its cap; cleared by set_cap(). */
int genie_pk_alloc_cap_hit(int index);

/**
 * @brief Mark the current VM's heap and leave its garbage to be freed by
 *        genie_pk_gc_step(). The mark stops the world. Frees what an earlier
 *        collection left over first.
 */
void genie_pk_gc_start(void);
/**
 * @brief Free garbage of the current VM, looking at about @p blocks objects.
 * @return Non-zero while the collection has work left.
 */
int genie_pk_gc_step(int blocks);
/**
 * @brief Whether a collection of the current VM has work left: 0 no, 1 one
 *        from genie_pk_gc_start(), 2 one that PocketPy started in a script.
 */
int genie_pk_gc_pending(void);

/**
 * @brief Monotonic wall clock in `CLOCKS_PER_SEC` units since the last
 *        genie_pk_clock_reset(), offset by 2 so it is always > 1 (the value
 *        genie_pk_force_timeout() arms the watchdog with).
 *
 * PocketPy asks after every bytecode, and a browser takes longer to tell the
 * time than to run one: see genie_pk_sampled_ns().
 */
clock_t genie_pk_clock(void);
/**
 * @brief The monotonic time in nanoseconds, read from the real clock on the
 *        first call after genie_pk_clock_reset() and every 256th after that:
 *        up to 255 calls old. Only for the thread that runs the VM.
 */
int64_t genie_pk_sampled_ns(void);
/** @brief Restart genie_pk_clock()'s epoch (start of a VM entry); the next time is read anew. */
void genie_pk_clock_reset(void);

#ifdef __cplusplus
}
#endif

#ifndef __cplusplus
#define clock genie_pk_clock
#endif

#ifndef PK_MALLOC
#define PK_MALLOC(size) genie_pk_malloc(size)
#define PK_REALLOC(ptr, size) genie_pk_realloc((ptr), (size))
#define PK_FREE(ptr) genie_pk_free(ptr)
#endif

#endif /* GENIE_POCKETPY_HOOKS_H */
