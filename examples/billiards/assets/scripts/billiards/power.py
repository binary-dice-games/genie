"""Touch screens: the strength bar is a slider. Up is stronger, letting go shoots, and
back at the bottom the shot is cancelled. strength.py draws the bar, aim.py shoots."""
import genie
from genie import Behaviour
import scripts.billiards.table as table

LEAST = 0.04                    # below this the shot is cancelled


class Power(Behaviour):
    def on_start(self):
        self.slider = self.object.get_component('UiSliderComponent')
        self.slider.interactable = genie.platform.touch

    def on_value_changed(self, value):
        # The finger may already be gone when this arrives.
        if not genie.input.action_pressed('Shoot') or table.state not in ('aiming', 'pulling'):
            return
        if table.game.on_the_eight() and table.called is None:
            return
        table.state, table.pull = 'pulling', 0.0 if value < LEAST else value

    def on_tick(self, dt):
        if table.state != 'pulling' and self.slider.value > 0 and not genie.input.action_pressed('Shoot'):
            self.slider.value = 0.0
