/* MIT License © 2026 Binary Dice Games */
/**
 * @file pocketpy_heap.c
 * @brief PocketPy's garbage collected heap with a sweep that can be spread
 *        over many frames (spec/23_scripting/DESIGN.md section 5.5).
 *
 * Built instead of PocketPy's `heap.c` and `objectpool.c`, which it includes
 * with the replaced functions renamed. Marking still stops the world: an
 * incremental mark would need a write barrier in every PocketPy function that
 * stores a reference. Freeing does not: what the mark did not reach stays
 * unreachable.
 *
 * `begin_sweep()` moves the arenas and large objects of the heap to a
 * `lazy_sweep`, still carrying their marks. New objects therefore never share
 * an arena with unswept ones, and no mark is ever ambiguous. An arena goes
 * back to its pool once it is swept, from `genie_pk_gc_step()` or because its
 * pool ran out of free blocks. The next mark first finishes a pending sweep,
 * because it relies on every mark being clear.
 *
 * Destructors may thus run inside any object allocation. They must not run
 * scripts or allocate Python objects, which PocketPy never allowed either.
 */
#include "pocketpy/interpreter/heap.h"
#include "pocketpy/interpreter/objectpool.h"
#include "pocketpy/interpreter/vm.h"

#define MultiPool__alloc upstream_MultiPool__alloc
#include "extern/pocketpy/src/interpreter/objectpool.c"
#undef MultiPool__alloc

#define ManagedHeap__dtor upstream_ManagedHeap__dtor
#define ManagedHeap__collect upstream_ManagedHeap__collect
#define ManagedHeap__collect_hint upstream_ManagedHeap__collect_hint
#include "extern/pocketpy/src/interpreter/heap.c"
#undef ManagedHeap__dtor
#undef ManagedHeap__collect
#undef ManagedHeap__collect_hint

enum {
  kMaxHeaps = 16,      /* PocketPy's limit on VMs */
  kArenasPerRefill = 4 /* arenas an allocation may sweep before it gets a new one */
};

/** A sweep in progress. Only touched by the thread that runs the VM. */
typedef struct lazy_sweep {
  ManagedHeap* heap; /* NULL: unused slot */
  c11_vector /* PoolArena* */ arenas[kMultiPoolCount];
  int original_count[kMultiPoolCount]; /* arenas when the sweep began */
  int cursor[kMultiPoolCount];         /* next block of the last arena */
  c11_vector /* PyObject* */ large;
  int large_cursor;
  int freed;
  bool adjust_threshold; /* started by PocketPy's own trigger */
} lazy_sweep;

static lazy_sweep g_sweeps[kMaxHeaps];

static lazy_sweep* find_sweep(const ManagedHeap* heap) {
  for (int i = 0; i < kMaxHeaps; i++) {
    if (g_sweeps[i].heap == heap)
      return &g_sweeps[i];
  }
  return NULL;
}

/* ── Arenas ───────────────────────────────────────────────────────────── */

static void swap_arenas(Pool* pool, int a, int b) {
  PoolArena** p = pool->arenas.data;
  PoolArena* tmp = p[a];
  p[a] = p[b];
  p[b] = tmp;
}

/** Give a swept arena back to its pool, or free it if the pool has room. */
static void return_arena(lazy_sweep* s, int index, PoolArena* arena) {
  Pool* pool = &s->heap->small_objects.pools[index];
  const bool has_room = pool->available_index < pool->arenas.length;
  if (arena->unused_length == arena->block_count && has_room &&
      pool->arenas.length + s->arenas[index].length >= s->original_count[index] / 2) {
    PK_FREE(arena);
    return;
  }
  c11_vector__push(PoolArena*, &pool->arenas, arena);
  /* Full arenas come first, and empty ones last so that they can be freed. */
  if (arena->unused_length < arena->block_count)
    swap_arenas(pool, pool->available_index, pool->arenas.length - 1);
  if (arena->unused_length == 0)
    pool->available_index++;
}

/** Sweep up to @p blocks blocks of the last arena of pool @p index. */
static int sweep_arena(lazy_sweep* s, int index, int blocks) {
  PoolArena* arena = c11_vector__back(PoolArena*, &s->arenas[index]);
  const int begin = s->cursor[index];
  const int end = c11__min(begin + blocks, arena->block_count);
  if (begin == 0)
    arena->unused_length = 0;
  for (int i = begin; i < end; i++) {
    PyObject* obj = (PyObject*)(arena->data + i * arena->block_size);
    if (obj->type != 0) {
      if (obj->gc_marked & 0b01) {
        obj->gc_marked &= 0b10;
        continue;
      }
      PyObject__dtor(obj);
      obj->type = 0;
      s->freed++;
    }
    arena->unused[arena->unused_length++] = i;
  }
  s->cursor[index] = end;
  if (end == arena->block_count) {
    s->cursor[index] = 0;
    c11_vector__pop(&s->arenas[index]);
    return_arena(s, index, arena);
  }
  return end - begin;
}

void* MultiPool__alloc(MultiPool* self, int size) {
  const int index = (size - 1) >> 5;
  if (index < kMultiPoolCount) {
    Pool* pool = &self->pools[index];
    if (pool->available_index >= pool->arenas.length) {
      /* small_objects is the first member of its heap. */
      lazy_sweep* s = find_sweep((const ManagedHeap*)self);
      for (int i = 0; s && i < kArenasPerRefill && s->arenas[index].length > 0 &&
           pool->available_index >= pool->arenas.length;
           i++)
        sweep_arena(s, index, kPoolArenaSize);
    }
  }
  return upstream_MultiPool__alloc(self, size);
}

/* ── Sweep ────────────────────────────────────────────────────────────── */

static void begin_sweep(ManagedHeap* heap, bool adjust_threshold) {
  lazy_sweep* s = find_sweep(NULL);
  if (s == NULL) { /* more heaps than VMs: cannot happen */
    ManagedHeap__sweep(heap, NULL);
    return;
  }
  memset(s, 0, sizeof(*s));
  s->heap = heap;
  s->adjust_threshold = adjust_threshold;
  for (int i = 0; i < kMultiPoolCount; i++) {
    Pool* pool = &heap->small_objects.pools[i];
    s->arenas[i] = pool->arenas;
    s->original_count[i] = pool->arenas.length;
    c11_vector__ctor(&pool->arenas, sizeof(PoolArena*));
    pool->available_index = 0;
  }
  s->large = heap->large_objects;
  c11_vector__ctor(&heap->large_objects, sizeof(PyObject*));
}

static void end_sweep(lazy_sweep* s) {
  ManagedHeap* heap = s->heap;
  for (int i = 0; i < kMultiPoolCount; i++)
    c11_vector__dtor(&s->arenas[i]);
  c11_vector__dtor(&s->large);
  if (s->adjust_threshold) {
    /* The rule of upstream's ManagedHeap__collect_hint(). */
    heap->freed_ma[0] = heap->freed_ma[1];
    heap->freed_ma[1] = heap->freed_ma[2];
    heap->freed_ma[2] = s->freed;
    const int average = (heap->freed_ma[0] + heap->freed_ma[1] + heap->freed_ma[2]) / 3;
    const float wanted = 1.5f * (float)heap->gc_threshold * (float)heap->gc_threshold / (float)c11__max(average, 1);
    const float lower = PK_GC_MIN_THRESHOLD / 2, upper = PK_GC_MIN_THRESHOLD * 8;
    heap->gc_threshold = (int)c11__min(c11__max(wanted, lower), upper);
  }
  s->heap = NULL;
}

/** Sweep about @p blocks blocks; true while work remains. */
static bool step_sweep(lazy_sweep* s, int blocks) {
  for (int i = 0; i < kMultiPoolCount; i++) {
    while (s->arenas[i].length > 0) {
      if (blocks <= 0)
        return true;
      blocks -= sweep_arena(s, i, blocks);
    }
  }
  while (s->large_cursor < s->large.length) {
    if (blocks-- <= 0)
      return true;
    PyObject* obj = c11__getitem(PyObject*, &s->large, s->large_cursor);
    s->large_cursor++;
    if (obj->gc_marked & 0b01) {
      obj->gc_marked &= 0b10;
      c11_vector__push(PyObject*, &s->heap->large_objects, obj);
    } else {
      s->heap->large_total_size -= decode_size_8b(obj->size_8b);
      PyObject__dtor(obj);
      PK_FREE(obj);
      s->freed++;
    }
  }
  end_sweep(s);
  return false;
}

static void finish_sweep(ManagedHeap* heap) {
  lazy_sweep* s = find_sweep(heap);
  while (s && step_sweep(s, 1 << 20)) {
  }
}

/* ── Replaced heap functions ──────────────────────────────────────────── */

void ManagedHeap__dtor(ManagedHeap* self) {
  finish_sweep(self);
  upstream_ManagedHeap__dtor(self);
}

int ManagedHeap__collect(ManagedHeap* self) {
  finish_sweep(self);
  return upstream_ManagedHeap__collect(self);
}

int ManagedHeap__collect_hint(ManagedHeap* self) {
  if (self->gc_counter < self->gc_threshold)
    return 0;
  finish_sweep(self);
  if (!py_isnone(&self->debug_callback))
    return upstream_ManagedHeap__collect_hint(self);
  self->gc_counter = 0;
  ManagedHeap__mark(self);
  begin_sweep(self, true);
  return 0;
}

/* ── genie's interface (pocketpy_hooks.h) ─────────────────────────────── */

void genie_pk_gc_start(void) {
  ManagedHeap* heap = &pk_current_vm->heap;
  finish_sweep(heap);
  heap->gc_counter = 0;
  ManagedHeap__mark(heap);
  begin_sweep(heap, false);
}

int genie_pk_gc_step(int blocks) {
  lazy_sweep* s = find_sweep(&pk_current_vm->heap);
  return s != NULL && step_sweep(s, blocks);
}

int genie_pk_gc_pending(void) {
  const lazy_sweep* s = find_sweep(&pk_current_vm->heap);
  return s == NULL ? 0 : s->adjust_threshold ? 2 : 1;
}
