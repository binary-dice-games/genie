"""The settings, shared by the menu and the game. Sliders and the check box are bound to
the engine's settings in the editor; this does the choices of the game itself."""
import genie
from genie import Behaviour
import scripts.billiards.cloth_color as cloth_color

# button -> (setting, value)
CHOICES = {'ClothGreen': ('billiards.cloth', 'green'), 'ClothBlue': ('billiards.cloth', 'blue'),
           'ClothRed': ('billiards.cloth', 'red'), 'ClothGrey': ('billiards.cloth', 'grey'),
           'PreviewFull': ('billiards.preview', 'full'), 'PreviewLine': ('billiards.preview', 'line'),
           'PreviewOff': ('billiards.preview', 'off')}


class SettingsPanel(Behaviour):
    def on_start(self):
        for name in CHOICES:
            self.subscribe('clicked_' + name, self.on_choice)
        self.subscribe('clicked_SettingsBack', lambda e: genie.ui.close(self.object))
        self.refresh()

    def on_choice(self, event):
        key, value = CHOICES[event['params']['button']]
        genie.settings.set(key, value)
        genie.publish('cloth_chosen')
        self.refresh()

    def refresh(self):
        now = {'billiards.cloth': cloth_color.chosen(), 'billiards.preview': genie.settings.get('billiards.preview', 'full')}
        for name, choice in CHOICES.items():
            genie.scene.find(name).get_component('UiButtonComponent').normal_image = \
                'textures/ui.atlas#button-' + ('chosen' if now[choice[0]] == choice[1] else 'normal')
