"""End-to-end test of the demo's game UI menu (spec/44_game_ui PLAN step 13):
a windowed Session plays scenes/ui.scene in a GameShell and drives it with
real pointer events through the game view (native automation): Options
opens from the title menu, a click on the Music slider writes the
``audio.music_volume`` setting through its binding, and the Language
selector on the Game tab switches the game language and redraws the
labels.

The pointer, not the keyboard: injected key events reach ImGui but not
``input_manager``, which polls SDL's keyboard state (keyboard and gamepad
navigation are covered by the C++ ui_navigation tests).

Opt-in like test_native_automation.py: needs a real or software GPU/GL
context and a baked demo project (cmake --build build). Run with
GENIE_NATIVE_AUTOMATION_TEST=1.
"""

import io
import json
import os
import shutil
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from genie import Session

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
RESOURCES = os.path.join(REPO, "projects", "demo", "resources")
_RENDERER = os.environ.get("GENIE_NATIVE_AUTOMATION_RENDERER", "sdl3_gpu")

# Window points at 1280x720 (the 640x360 canvas at 2x).
OPTIONS_BUTTON = (640, 378)
MUSIC_SLIDER_MIDDLE = (757, 306)  # the track spans x 608..906
GAME_TAB = (862, 200)
LANGUAGE_NEXT = (947, 256)
BACK_BUTTON_BOX = (544, 540, 736, 576)


@unittest.skipUnless(os.environ.get("GENIE_NATIVE_AUTOMATION_TEST") == "1",
                     "opt-in: needs a GPU/GL context; set GENIE_NATIVE_AUTOMATION_TEST=1")
class TestDemoUi(unittest.TestCase):
    def test_options_menu_drives_settings_and_language(self):
        if not os.path.isfile(os.path.join(RESOURCES, "scenes", "ui.scene")):
            self.skipTest("demo project not baked")
        with Session(renderer=_RENDERER, title="demo ui test", width=1280, height=720) as s:
            shutil.copytree(RESOURCES, s.resource_dir, dirs_exist_ok=True)
            scene = s.load_scene("scenes/ui.scene", "ui")
            shell = s.instantiate("GameShell")
            ui = s.find_manager("ui_manager")
            settings = s.find_manager("settings_store")
            l10n = s.find_manager("localization_manager")
            try:
                shell.set({"scene": "ui"})

                def frames(n=4):
                    return [s.screenshot() for _ in range(n)][-1]

                def name_of(method):
                    # The id is a hash_t: the result's JSON writes it (and
                    # the "value" key) as "#<decimal hash>".
                    (text,) = json.loads(ui.call(method).to_json()).values()
                    obj_id = int(str(text).lstrip("#"))
                    obj = s.find_object(scene, obj_id) if obj_id else None
                    return obj.get()["name"] if obj else None

                def click(point):
                    s.mouse_move(*point)
                    frames(1)
                    s.mouse_button(0, True)
                    frames(1)
                    s.mouse_button(0, False)
                    frames()

                def setting(key):
                    (text,) = json.loads(settings.call("get_json", {"key": key}).to_json()).values()
                    return json.loads(text)

                def stored_keys():
                    (text,) = json.loads(settings.call("keys_json").to_json()).values()
                    return json.loads(text)

                def back_label_pixels():
                    from PIL import Image
                    return Image.open(io.BytesIO(frames(6))).convert("RGB").crop(BACK_BUTTON_BOX).tobytes()

                # The string tables load from the copied resources.
                l10n.call("set_language", {"language": "en"})
                frames(10)
                self.assertEqual(name_of("top_panel"), "Title")

                click(OPTIONS_BUTTON)
                self.assertEqual(name_of("top_panel"), "Options")

                # Unset, the setting reads the music bus's volume (1).
                self.assertEqual(setting("audio.music_volume"), 1.0)
                click(MUSIC_SLIDER_MIDDLE)
                self.assertAlmostEqual(setting("audio.music_volume"), 0.5, delta=0.05)
                self.assertNotIn("audio.master_volume", stored_keys(), "untouched settings stay unset")

                click(GAME_TAB)
                english = back_label_pixels()
                self.assertEqual(setting("locale.language"), "en")
                click(LANGUAGE_NEXT)
                lang = l10n.call("language")["value"]
                self.assertNotEqual(lang, "en", "the selector switched the language")
                self.assertEqual(setting("locale.language"), lang)
                self.assertNotEqual(back_label_pixels(), english, "the Back label is redrawn in " + lang)
            finally:
                shell.release()


if __name__ == "__main__":
    unittest.main()
