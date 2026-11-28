"""End-to-end test of the demo project's hub (spec/25_genie_app_and_demos):
a windowed Session plays the hub in a GameShell; clicking the "Lighting"
menu entry (native automation, real pointer events through the game view)
makes the hub's Menu script load the lighting scene in its place.

Opt-in like test_native_automation.py: needs a real or software GPU/GL
context and a baked demo project (cmake --build build). Run with
GENIE_NATIVE_AUTOMATION_TEST=1.
"""

import os
import shutil
import sys
import time
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from genie import Session

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
RESOURCES = os.path.join(REPO, "projects", "demo", "resources")
_RENDERER = os.environ.get("GENIE_NATIVE_AUTOMATION_RENDERER", "sdl3_gpu")


@unittest.skipUnless(os.environ.get("GENIE_NATIVE_AUTOMATION_TEST") == "1",
                     "opt-in: needs a GPU/GL context; set GENIE_NATIVE_AUTOMATION_TEST=1")
class TestDemoHub(unittest.TestCase):
    def test_clicking_a_menu_entry_loads_its_demo(self):
        if not os.path.isfile(os.path.join(RESOURCES, "scenes", "hub.scene")):
            self.skipTest("demo project not baked")
        with Session(renderer=_RENDERER, title="demo hub test", width=1280, height=720) as s:
            shutil.copytree(RESOURCES, s.resource_dir, dirs_exist_ok=True)
            s.load_scene("scenes/hub.scene", "hub")
            shell = s.instantiate("GameShell")
            try:
                shell.set({"scene": "hub"})
                for _ in range(10):
                    s.screenshot()  # let scripts start (Menu.on_start)
                scripts = s.find_manager("script_manager")

                def lighting_running():
                    # The lighting scene's controller script is running.
                    return "scripts/demos/lights.py" in scripts.call("status").to_json()

                self.assertIn("scripts/common/menu.py", scripts.call("status").to_json())
                self.assertFalse(lighting_running(), "the hub is not the lighting scene yet")
                # "Lighting" is entry 1: camera-relative y = -92 + 16, at 2x.
                x, y = 640.0, 360.0 + 2 * (-92 + 16)
                s.mouse_move(x, y)
                s.screenshot()
                s.mouse_button(0, True)
                s.screenshot()
                s.mouse_button(0, False)
                deadline = time.time() + 10
                loaded = False
                while time.time() < deadline and not loaded:
                    s.screenshot()
                    loaded = lighting_running()
                self.assertTrue(loaded, "the lighting scene replaced the hub")
            finally:
                shell.release()


if __name__ == "__main__":
    unittest.main()
