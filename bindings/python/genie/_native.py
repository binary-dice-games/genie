"""ctypes bindings for the ``genie_client`` shared library (``genie_client_c.h``).

genie's ABI is layered directly on bison's, the same way wish's is: the
``genie_client_dll`` CMake target embeds ``bison_c.h``/``rmi_c.h`` alongside
``genie_client_c.h`` in one shared object (see
spec/05_server/DESIGN.md#the-host-application-interface-a-bison-abi-dynamic-library),
so this module locates that one library and reuses
:func:`bison._native._setup_signatures` to bind every ``bison_*``/``rmi_*``
entry point (including ``bison_set_key``/``bison_get_key``/
``bison_add_field_key``, bison's own support for ``bison::key_t``-typed
fields such as every scene object's ``"id"`` -- see
:meth:`bison.Dynamic.set_key`), then layers the ``genie_*`` entry points on
top of the same handle. This is also why ``bison.Dynamic`` works unmodified
against genie's ``bison_handle`` values -- they are the exact same C ABI
type, exported from the exact same library (see :mod:`genie.session` for how
``genie_object_handle`` -- a plain ``rmi_proxy_handle`` reused for its
thread-safe, session-queued dispatch, never anything remote/serialized --
is wrapped instead).
"""

import ctypes
import os
import sys
import threading
from typing import Optional

# Make the sibling `bison` package importable regardless of CWD: it lives at
# extern/wish/extern/bison/bindings/python relative to the genie repo root
# (genie -> extern/wish -> extern/bison, mirroring how genie_client_dll's own
# CMakeLists.txt reaches bison_c.h/rmi_c.h).
_here = os.path.dirname(os.path.abspath(__file__))
_genie_repo_root = os.path.dirname(os.path.dirname(os.path.dirname(_here)))  # bindings/python/genie -> repo root
_bison_bindings = os.path.join(_genie_repo_root, "extern", "wish", "extern", "bison", "bindings", "python")
if os.path.isdir(_bison_bindings) and _bison_bindings not in sys.path:
    sys.path.insert(0, _bison_bindings)

from bison import _native as _bison_native  # noqa: E402

# ─── Shared C type aliases ─────────────────────────────────────────────────

SessionHandle = ctypes.c_void_p  # genie_handle
Hash = ctypes.c_uint32  # genie_hash / bison_hash
Error = ctypes.c_int  # genie_error

# genie_object_handle is a plain rmi_proxy_handle (see genie_client_c.h's top
# comment); reuse bison's own ctypes alias rather than redefining it.
ObjectHandle = _bison_native.ProxyHandle
Handle = _bison_native.Handle  # bison_handle

# ─── genie_error codes ──────────────────────────────────────────────────────

GENIE_OK = 0
GENIE_ERR_NULL = -1
GENIE_ERR_NOT_FOUND = -2
GENIE_ERR_EXCEPTION = -3

GENIE_ERROR_MESSAGES = {
    GENIE_ERR_NULL: "Null handle or pointer",
    GENIE_ERR_NOT_FOUND: "Unknown manager name, or nothing to find",
    GENIE_ERR_EXCEPTION: "Internal C++ exception",
}

# ─── Library loading ────────────────────────────────────────────────────────


def _find_library() -> str:
    """Locate ``libgenie_client`` via ``GENIE_LIB``, the ``build/`` dir, or
    the system library search path."""
    env_path = os.environ.get("GENIE_LIB")
    if env_path:
        return env_path

    # Layout: <repo>/bindings/python/genie/_native.py -> <repo>/build/...
    candidates = [
        os.path.join(_genie_repo_root, "build", "libgenie_client.so"),
        os.path.join(_genie_repo_root, "build", "libgenie_client.dylib"),
        os.path.join(_genie_repo_root, "build", "Release", "genie_client.dll"),
        os.path.join(_genie_repo_root, "build", "Debug", "genie_client.dll"),
        os.path.join(_genie_repo_root, "build", "genie_client.dll"),
    ]
    for path in candidates:
        if os.path.isfile(path):
            return path

    raise OSError(
        "libgenie_client not found. Build it first "
        "(cmake --build build --target genie_client_dll) and/or set the GENIE_LIB "
        "environment variable to the full path of "
        "libgenie_client.so/.dylib/genie_client.dll."
    )


_lib_lock = threading.Lock()
_lib: Optional[ctypes.CDLL] = None


def get_lib() -> ctypes.CDLL:
    """Return the loaded ``genie_client`` library (singleton, thread-safe).

    Also adopted as bison's own library (via ``BISON_LIB``) so that
    ``bison._native.get_lib()`` -- and therefore ``bison.Dynamic`` -- resolve
    against this exact same shared object; see the module docstring.
    """
    global _lib
    if _lib is None:
        with _lib_lock:
            if _lib is None:
                path = _find_library()
                os.environ.setdefault("BISON_LIB", path)
                lib = _bison_native.get_lib()  # binds every bison_*/rmi_* signature
                _setup_genie_signatures(lib)
                _lib = lib
    return _lib


def _setup_genie_signatures(lib: ctypes.CDLL) -> None:
    P = ctypes.POINTER

    lib.genie_key.restype = Hash
    lib.genie_key.argtypes = [ctypes.c_char_p]

    # ── Session lifecycle ───────────────────────────────────────────────────
    lib.genie_create.restype = SessionHandle
    lib.genie_create.argtypes = []

    lib.genie_create_windowed.restype = SessionHandle
    lib.genie_create_windowed.argtypes = [
        ctypes.c_char_p,
        ctypes.c_char_p,
        ctypes.c_int,
        ctypes.c_int,
        ctypes.c_int,
    ]

    lib.genie_destroy.restype = None
    lib.genie_destroy.argtypes = [SessionHandle]

    lib.genie_last_error.restype = ctypes.c_char_p
    lib.genie_last_error.argtypes = [SessionHandle]

    lib.genie_resource_dir.restype = ctypes.c_char_p
    lib.genie_resource_dir.argtypes = [SessionHandle]

    # ── Generic object model ────────────────────────────────────────────────
    lib.genie_instantiate.restype = ObjectHandle
    lib.genie_instantiate.argtypes = [SessionHandle, Hash, Hash, Handle]

    lib.genie_find_manager.restype = ObjectHandle
    lib.genie_find_manager.argtypes = [SessionHandle, ctypes.c_char_p]

    lib.genie_object_get.restype = Error
    lib.genie_object_get.argtypes = [ObjectHandle, Handle, P(Handle), ctypes.c_int64]

    lib.genie_object_set.restype = Error
    lib.genie_object_set.argtypes = [ObjectHandle, Handle, ctypes.c_int64]

    lib.genie_object_call.restype = Error
    lib.genie_object_call.argtypes = [ObjectHandle, Hash, Handle, P(Handle), ctypes.c_int64]

    lib.genie_object_release.restype = None
    lib.genie_object_release.argtypes = [ObjectHandle]

    lib.genie_object_id.restype = Hash
    lib.genie_object_id.argtypes = [ObjectHandle]

    lib.genie_object_ref.restype = ObjectHandle
    lib.genie_object_ref.argtypes = [SessionHandle, Handle, Hash]

    # ── Scene lifecycle ─────────────────────────────────────────────────────
    lib.genie_load_scene.restype = Error
    lib.genie_load_scene.argtypes = [SessionHandle, ctypes.c_char_p, ctypes.c_char_p, P(ObjectHandle)]

    lib.genie_unload_scene.restype = Error
    lib.genie_unload_scene.argtypes = [SessionHandle, ctypes.c_char_p]

    lib.genie_save_scene.restype = Error
    lib.genie_save_scene.argtypes = [SessionHandle, ctypes.c_char_p, ctypes.c_char_p]

    lib.genie_find_scene.restype = Error
    lib.genie_find_scene.argtypes = [SessionHandle, ctypes.c_char_p, P(ObjectHandle)]

    lib.genie_find_object.restype = Error
    lib.genie_find_object.argtypes = [SessionHandle, ObjectHandle, Hash, P(ObjectHandle)]

    # ── Automation ───────────────────────────────────────────────────────────
    lib.genie_automation_get_tree.restype = Error
    lib.genie_automation_get_tree.argtypes = [SessionHandle, ctypes.c_char_p, P(ctypes.c_char_p)]

    lib.genie_automation_get_logs.restype = Error
    lib.genie_automation_get_logs.argtypes = [SessionHandle, P(ctypes.c_char_p)]

    lib.genie_automation_screenshot.restype = Error
    lib.genie_automation_screenshot.argtypes = [SessionHandle, P(ctypes.c_char_p), P(ctypes.c_size_t)]

    lib.genie_automation_mouse_move.restype = Error
    lib.genie_automation_mouse_move.argtypes = [SessionHandle, ctypes.c_float, ctypes.c_float]

    lib.genie_automation_mouse_button.restype = Error
    lib.genie_automation_mouse_button.argtypes = [SessionHandle, ctypes.c_int, ctypes.c_int]

    lib.genie_automation_key_event.restype = Error
    lib.genie_automation_key_event.argtypes = [SessionHandle, ctypes.c_int, ctypes.c_int]

    lib.genie_automation_text_input.restype = Error
    lib.genie_automation_text_input.argtypes = [SessionHandle, ctypes.c_char_p]
