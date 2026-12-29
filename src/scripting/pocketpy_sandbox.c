/* MIT License © 2026 Binary Dice Games */
/**
 * @file pocketpy_sandbox.c
 * @brief VM-internal sandbox helpers (see pocketpy_sandbox.h).
 */
#include "src/scripting/pocketpy_sandbox.h"

#include "pocketpy/interpreter/typeinfo.h"
#include "pocketpy/interpreter/vm.h"
#include "pocketpy/pocketpy.h"

#include <stdio.h>
#include <string.h>

#define GENIE_MAX_DENIED 128

static int in_list(const char* name, const char* const* list, int n) {
  for (int i = 0; i < n; i++) {
    if (strcmp(name, list[i]) == 0)
      return 1;
  }
  return 0;
}

typedef struct scrub_ctx {
  const char* const* allowed;
  int n_allowed;
  void* denied[GENIE_MAX_DENIED];
  int n_denied;
} scrub_ctx;

static void
walk_modules(BinTree* node, void (*fn)(BinTree*, void*), void* ctx) {
  if (node == NULL)
    return;
  walk_modules(node->left, fn, ctx);
  fn(node, ctx);
  walk_modules(node->right, fn, ctx);
}

static void scrub_module(BinTree* node, void* vctx) {
  scrub_ctx* ctx = (scrub_ctx*)vctx;
  const char* path = (const char*)node->key;
  if (path == NULL || path[0] == '\0' || py_isnil(&node->value))
    return;
  if (strcmp(path, "builtins") == 0 || strcmp(path, "__main__") == 0)
    return;
  if (in_list(path, ctx->allowed, ctx->n_allowed))
    return;
  py_cleardict(&node->value);
  if (ctx->n_denied < GENIE_MAX_DENIED)
    ctx->denied[ctx->n_denied++] = node->value._obj;
}

typedef struct names_ctx {
  py_Name names[512];
  int n;
  const char* const* allowed;
  int n_allowed;
} names_ctx;

static bool collect_denied_builtin(py_Name name, py_Ref val, void* vctx) {
  (void)val;
  names_ctx* ctx = (names_ctx*)vctx;
  const char* s = py_name2str(name);
  if (!in_list(s, ctx->allowed, ctx->n_allowed) && ctx->n < 512)
    ctx->names[ctx->n++] = name;
  return true;
}

int genie_pk_scrub(
    const char* const* allowed_modules,
    int n_allowed_modules,
    const char* const* allowed_builtins,
    int n_allowed_builtins,
    const char* const* denied_lazy_modules,
    int n_denied_lazy_modules) {
  VM* vm = pk_current_vm;

  /* 1. Pre-register denied embedded libraries as empty modules first, so
   *    step 2 records them as denied too. */
  for (int i = 0; i < n_denied_lazy_modules; i++) {
    if (py_getmodule(denied_lazy_modules[i]) == NULL)
      py_newmodule(denied_lazy_modules[i]);
  }

  /* 2. Empty every non-allowlisted module. */
  scrub_ctx ctx;
  memset(&ctx, 0, sizeof(ctx));
  ctx.allowed = allowed_modules;
  ctx.n_allowed = n_allowed_modules;
  walk_modules(&vm->modules, scrub_module, &ctx);

  /* 3. Neutralize types defined by denied modules, and stdc's types. */
  for (int i = 1; i < vm->types.length; i++) {
    py_TypeInfo* ti = pk_typeinfo((py_Type)i);
    if (ti == NULL)
      continue;
    int deny = (i >= tp_stdc_Memory && i <= tp_stdc_Bool);
    if (!deny && ti->module != NULL && !py_isnil(ti->module)) {
      for (int d = 0; d < ctx.n_denied; d++) {
        if (ti->module->_obj == ctx.denied[d]) {
          deny = 1;
          break;
        }
      }
    }
    if (deny) {
      py_cleardict(&ti->self);
      ti->is_final = true;
    }
  }

  /* 4. type.__subclasses__ enumerates the whole type table. */
  py_deldict(py_tpobject(tp_type), py_name("__subclasses__"));

  /* 5. Built-ins allowlist. */
  names_ctx nctx;
  nctx.n = 0;
  nctx.allowed = allowed_builtins;
  nctx.n_allowed = n_allowed_builtins;
  py_applydict(vm->builtins, collect_denied_builtin, &nctx);
  for (int i = 0; i < nctx.n; i++)
    py_deldict(vm->builtins, nctx.names[i]);

  return ctx.n_denied;
}

void genie_pk_force_timeout(void) {
  /* Not while an exception is on its way to its handler: raising a second one
     there sends the VM back to the same handler, forever. The next source line
     arms it again. */
  if (pk_current_vm != NULL && py_isnil(&pk_current_vm->unhandled_exc))
    pk_current_vm->watchdog_info.max_reset_time = 1;
}

typedef struct visit_ctx {
  void (*fn)(const char*, void*);
  void* ctx;
} visit_ctx;

static void visit_module(BinTree* node, void* vctx) {
  visit_ctx* v = (visit_ctx*)vctx;
  const char* path = (const char*)node->key;
  if (path == NULL || path[0] == '\0' || py_isnil(&node->value))
    return;
  v->fn(path, v->ctx);
}

void genie_pk_for_each_module(
    void (*fn)(const char* path, void* ctx),
    void* ctx) {
  visit_ctx v = {fn, ctx};
  walk_modules(&pk_current_vm->modules, visit_module, &v);
}

const char* genie_pk_module_of_code(const struct py_Frame* frame) {
  /* py_exec() runs a module's code with no locals; a function's frame keeps
     its locals on the stack, exec() and eval() pass theirs. */
  if (!frame->is_locals_special || !py_isnil(frame->locals) || frame->globals != frame->module)
    return NULL;
  return ((py_ModuleInfo*)py_touserdata(frame->module))->path->data;
}

/* The link to the entry of `path`, or to where it would go. */
static BinTree** module_link(const char* path) {
  /* The root entry is part of the VM and has an empty name. */
  BinTree** link = &pk_current_vm->modules.right;
  while (*link != NULL) {
    int cmp = strcmp(path, (const char*)(*link)->key);
    if (cmp == 0)
      break;
    link = cmp < 0 ? &(*link)->left : &(*link)->right;
  }
  return link;
}

void genie_pk_forget_module(const char* path) {
  BinTree** link = module_link(path);
  BinTree* node = *link;
  if (node == NULL)
    return;
  /* Unlink the entry by moving links only: its address must not change. */
  if (node->left == NULL) {
    *link = node->right;
  } else if (node->right == NULL) {
    *link = node->left;
  } else {
    BinTree** next_link = &node->right;
    while ((*next_link)->left != NULL)
      next_link = &(*next_link)->left;
    BinTree* next = *next_link;
    *next_link = next->right;
    next->left = node->left;
    next->right = node->right;
    *link = next;
  }
  node->left = NULL;
  node->right = NULL;
  /* '#' cannot be part of a module name. The module owns the key. */
  char name[96];
  int n = 0;
  do {
    snprintf(name, sizeof(name), "%.63s#%d", path, n++);
  } while (*module_link(name) != NULL);
  py_ModuleInfo* info = (py_ModuleInfo*)py_touserdata(&node->value);
  c11_string__delete(info->path);
  info->path = c11_string__new(name);
  node->key = info->path->data;
  *module_link(name) = node;
}
