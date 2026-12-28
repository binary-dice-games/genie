"""The settings, shared by the menu and the game. Sliders and check boxes are
bound to the engine's settings in the editor; this handles the two choices of
looks and their preview."""
import genie
from genie import Behaviour
from scripts.chess.board import piece_image

CHOICES = {
    'Board': ('chess.board', ['wood', 'marble', 'garden']),
    'Pieces': ('chess.pieces', ['classic', 'royal']),
}


class SettingsPanel(Behaviour):
    def on_start(self):
        for name in CHOICES:
            self.subscribe('clicked_' + name + 'Prev', self.on_choice)
            self.subscribe('clicked_' + name + 'Next', self.on_choice)
        self.subscribe('clicked_SettingsBack', lambda e: genie.ui.close(self.object))
        self.refresh()

    def on_choice(self, event):
        button = event['params']['button']  # such as 'BoardNext'
        key, options = CHOICES[button[:-4]]
        step = 1 if button.endswith('Next') else -1
        i = options.index(genie.settings.get(key, options[0]))
        genie.settings.set(key, options[(i + step) % len(options)])
        self.refresh()

    def refresh(self):
        for name in CHOICES:
            key, options = CHOICES[name]
            value = genie.settings.get(key, options[0])
            genie.scene.find(name + 'Name').text.text = value[0].upper() + value[1:]
        genie.scene.find('PreviewBoard').get_component('SpriteComponent').image = \
            'textures/boards.atlas#' + genie.settings.get('chess.board', 'wood')
        for letter in 'KQn':
            genie.scene.find('Preview' + letter).get_component('SpriteComponent').image = piece_image(letter)
