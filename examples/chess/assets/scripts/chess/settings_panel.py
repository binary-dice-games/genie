"""The settings, shared by the menu and the game. Sliders and check boxes are
bound to the engine's settings in the editor; this shows the chosen looks and
opens the screen to change them."""
import genie
from genie import Behaviour
import scripts.chess.looks as looks


class SettingsPanel(Behaviour):
    def on_start(self):
        for what in looks.CHOICES:
            self.subscribe('clicked_Choose' + what, self.on_choose)
        self.subscribe('clicked_SettingsBack', lambda e: genie.ui.close(self.object))
        self.subscribe('looks_changed', self.refresh)
        self.refresh(None)

    def on_choose(self, event):
        genie.send(genie.scene.find('PickerPanel'), 'show', event['params']['button'][len('Choose'):])

    def refresh(self, event):
        for what in looks.CHOICES:
            name = looks.chosen(what)
            genie.scene.find(what + 'Picture').get_component('SpriteComponent').image = looks.preview(what, name)
            genie.scene.find(what + 'Name').text.text = looks.title(name)
