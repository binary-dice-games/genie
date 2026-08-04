"""Tests for genie's SDL3 native automation (get_tree/screenshot/click/...
on a windowed ``Session``, see ``include/genie_client_c.h``'s "Automation"
section and ``CLAUDE.md``'s "SDL3 native automation" section).

Opt-in: these open a real SDL3 window backed by a real (or software) GPU/GL
context, which is not guaranteed to be available in every environment --
skipped by default unless ``GENIE_NATIVE_AUTOMATION_TEST=1`` is set. Set
``GENIE_NATIVE_AUTOMATION_RENDERER`` to ``sdl3_gpu`` (default) or ``sdl3_gl``
to pick which backend to exercise.

Build ``genie_client_dll`` with automation enabled first, then run from the
repository root::

    cmake -B build -DWISH_ENABLE_AUTOMATION=ON
    cmake --build build --target genie_client_dll
    GENIE_NATIVE_AUTOMATION_TEST=1 python -m pytest bindings/python/tests/test_native_automation.py -v
"""

import contextlib
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from genie import GenieError, Session
from genie.session import _n

_RENDERER = os.environ.get("GENIE_NATIVE_AUTOMATION_RENDERER", "sdl3_gpu")


@unittest.skipUnless(
    os.environ.get("GENIE_NATIVE_AUTOMATION_TEST") == "1",
    "opt-in: needs a real (or software) GPU/GL context; set GENIE_NATIVE_AUTOMATION_TEST=1 to run",
)
class TestNativeAutomation(unittest.TestCase):
    def _windowed_session(self) -> Session:
        return Session(renderer=_RENDERER, title="genie automation test", width=320, height=240)

    @contextlib.contextmanager
    def _windowed_session_with_content(self, params=None):
        """A windowed Session with one real Window instantiated.

        genie_automation_get_tree()/screenshot() (include/genie_client_c.h's
        "Automation" section) each call genie::standalone::request_render()
        before blocking on their result, guaranteeing the render loop draws
        a few more frames even though nothing here otherwise marks the
        session dirty (a plain instantiate() with no further activity settles
        back to idle) -- so, unlike wish's own native automation, no
        wait_for()/polling is needed here before the very first automation
        call: the C ABI's own request_render() already covers that.

        A plain contextmanager (not unittest's addCleanup, which only runs
        *after* the whole test method -- including any `with` block around
        the Session -- has already returned): the window handle must be
        released *before* Session.destroy() runs, not after, or releasing it
        reaches into an already-destroyed session's freed state.
        """
        with self._windowed_session() as s:
            window = s.instantiate("Window", ns_name="wish", params=params or {"title": "Automation Fixture"})
            try:
                yield s
            finally:
                window.release()

    def test_get_tree_returns_widgets_list(self):
        with self._windowed_session_with_content() as s:
            tree = s.get_tree()
            self.assertIn("widgets", tree)
            self.assertIsInstance(tree["widgets"], list)  # empty: the bare Window has no named children

    def test_screenshot_returns_png_bytes(self):
        with self._windowed_session_with_content() as s:
            png = s.screenshot()
            self.assertGreaterEqual(len(png), 8)
            self.assertEqual(png[:8], b"\x89PNG\r\n\x1a\n")

    def test_get_logs_returns_list(self):
        with self._windowed_session_with_content() as s:
            logs = s.get_logs()
            self.assertIsInstance(logs, list)

    def test_inject_input_does_not_raise(self):
        # Exercises the raw injection primitives (mouse_move/mouse_button/
        # key_event/text_input) end-to-end through the C ABI -- click()/
        # type_text() build on these plus _widget_center(), which needs a
        # real widget rect to target; see this file's own findings on why a
        # bare instantiate()'d Window/Button isn't a reliable source of one
        # in this environment (tracked separately from this feature).
        with self._windowed_session_with_content() as s:
            s.mouse_move(10.0, 10.0)
            s.mouse_button(0, True)
            s.mouse_button(0, False)
            s.key_event(ord("A"), True)
            s.key_event(ord("A"), False)
            s.text_input("hi")

    def test_headless_session_has_no_automation_support(self):
        with Session() as s:  # headless -- no renderer, no automation backend
            with self.assertRaises(GenieError) as ctx:
                s.get_tree()
            self.assertEqual(ctx.exception.code, _n.GENIE_ERR_NOT_FOUND)


if __name__ == "__main__":
    unittest.main()
