"""Input demo: the live value of every action, the last gesture event, and
action-map switching (T toggles between the Player and Menu maps)."""
import genie
from genie import Behaviour
from scripts.common.demo import Buttons

BUTTONS = ['Run', 'Action', 'Interact', 'Next', 'Toggle', 'Help']


class InputView(Behaviour):
    def on_start(self):
        self.buttons = Buttons('Toggle')
        self.player_map = True
        self.last_gesture = '(none: try a touch pinch or pan)'
        self.subscribe('demo_pinch', self.on_gesture)
        self.subscribe('demo_pan', self.on_gesture)

    def on_gesture(self, event):
        self.last_gesture = str(event)

    def on_tick(self, dt):
        if self.player_map and self.buttons.pressed('Toggle'):
            self.player_map = False
            genie.input.disable_action_map('Player')
            genie.input.enable_action_map('Menu')
        elif not self.player_map and genie.input.action_pressed('MenuBack'):
            self.player_map = True
            genie.input.disable_action_map('Menu')
            genie.input.enable_action_map('Player')
            self.buttons = Buttons('Toggle')
        lines = []
        if self.player_map:
            v = genie.input.action_value2d('Move')
            lines.append('Map: Player (T: switch to Menu)')
            lines.append('Move   x ' + fmt(v.x) + '  y ' + fmt(v.y))
            for b in BUTTONS:
                lines.append(b + ('  [down]' if genie.input.action_pressed(b) else ''))
        else:
            lines.append('Map: Menu (Esc: back to Player)')
            for b in ['MenuUp', 'MenuDown', 'MenuConfirm', 'MenuBack']:
                lines.append(b + ('  [down]' if genie.input.action_pressed(b) else ''))
        lines.append('Gesture: ' + self.last_gesture[:60])
        t = genie.scene.find('Readout')
        if t:
            t.text.text = '\n'.join(lines)


def fmt(x):
    """Signed, two decimals (PocketPy's % has no '+' flag)."""
    r = round(x * 100) / 100.0
    return ('+' if r >= 0 else '') + str(r)
