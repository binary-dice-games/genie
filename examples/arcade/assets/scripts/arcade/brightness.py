"""The player's own brightness, from the settings. Import it; it is no component."""
import genie


def apply(camera):
    camera.get_component('CameraComponent').exposure = genie.settings.get('game.brightness', 1.0)
