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

    def test_get_tree_returns_widgets_list(self):
        with self._windowed_session() as s:
            tree = s.get_tree()
            self.assertIn("widgets", tree)
            self.assertIsInstance(tree["widgets"], list)

    def test_screenshot_returns_png_bytes(self):
        with self._windowed_session() as s:
            png = s.screenshot()
            self.assertGreaterEqual(len(png), 8)
            self.assertEqual(png[:8], b"\x89PNG\r\n\x1a\n")

    def test_get_logs_returns_list(self):
        with self._windowed_session() as s:
            logs = s.get_logs()
            self.assertIsInstance(logs, list)

    def test_click_and_type_on_instantiated_window(self):
        with self._windowed_session() as s:
            window = s.instantiate(
                "Window",
                ns_name="wish",
                params={
                    "title": "Automation Fixture",
                    "children": {
                        "name_input": {"type": "InputText"},
                        "ok": {"type": "Button", "label": "OK"},
                    },
                },
            )
            try:
                s.wait_for(lambda sess: sess.get_widget("ok") is not None and sess.get_widget("ok")["rect"] is not None)

                s.type_text("name_input", "Ada Lovelace")
                widget = s.get_widget("name_input")
                self.assertIsNotNone(widget)
                self.assertEqual(widget.get("value") or widget.get("text"), "Ada Lovelace")

                s.click("ok")  # smoke test: real widgets exist at their reported rects
            finally:
                window.release()

    def test_headless_session_has_no_automation_support(self):
        with Session() as s:  # headless -- no renderer, no automation backend
            with self.assertRaises(GenieError) as ctx:
                s.get_tree()
            self.assertEqual(ctx.exception.code, _n.GENIE_ERR_NOT_FOUND)


if __name__ == "__main__":
    unittest.main()
