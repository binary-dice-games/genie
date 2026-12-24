"""The hub's menu: Up/Down (keyboard, gamepad) or the mouse select an
entry, Confirm or a click loads its scene."""
import genie
from genie import Behaviour
from scripts.common.demo import Buttons

ENTRIES = [
    ('Sprites & depth', 'scenes/sprites.scene'),
    ('Lighting', 'scenes/lighting.scene'),
    ('Particles', 'scenes/particles.scene'),
    ('Animation', 'scenes/animation.scene'),
    ('Physics', 'scenes/physics.scene'),
    ('Triggers', 'scenes/triggers.scene'),
    ('Audio', 'scenes/audio.scene'),
    ('Input', 'scenes/input.scene'),
    ('Navigation', 'scenes/navigation.scene'),
    ('Scripting', 'scenes/scripting.scene'),
    ('Prefabs', 'scenes/prefabs.scene'),
    ('Camera', 'scenes/camera.scene'),
    ('Text & UI', 'scenes/text_ui.scene'),
    ('Video', 'scenes/video.scene'),
    ('Tilemaps', 'scenes/tilemap.scene'),
    ('Game UI', 'scenes/ui.scene'),
    ('Worlds', 'scenes/world_village.scene'),
]


class Menu(Behaviour):
    def on_start(self):
        self.index = 0
        self.buttons = Buttons('MenuUp', 'MenuDown', 'MenuConfirm', 'Back')
        genie.audio.play_music('audio/music/title.wav', 0.7, 0)
        # Prepared in the background, dormant until a demo is opened.
        genie.scene.load_async('scenes/loading.scene', 'loading')
        self.refresh()

    def refresh(self):
        for i in range(len(ENTRIES)):
            item = genie.scene.find('Item' + str(i))
            if item:
                sel = i == self.index
                item.text.color = [1.0, 0.86, 0.4, 1.0] if sel else [0.75, 0.78, 0.9, 1.0]
                label = ENTRIES[i][0]
                item.text.text = ('> ' + label) if sel else ('  ' + label)

    def select(self, i):
        if i != self.index:
            self.index = i % len(ENTRIES)
            self.refresh()

    def on_tick(self, dt):
        if self.buttons.pressed('MenuUp'):
            self.select((self.index - 1) % len(ENTRIES))
        if self.buttons.pressed('MenuDown'):
            self.select((self.index + 1) % len(ENTRIES))
        if self.buttons.pressed('MenuConfirm'):
            self.open(self.index)
        if self.buttons.pressed('Back'):
            genie.app.quit()

    def open(self, i):
        genie.scene.load_async(ENTRIES[i][1], loading_scene='loading')

    def on_message(self, name, args, kwargs):
        # MenuItem scripts forward hover/click: ('hover', i) / ('click', i).
        if name == 'hover':
            self.select(args[0])
        elif name == 'click':
            self.open(args[0])
