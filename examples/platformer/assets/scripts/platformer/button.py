"""Any button: tells whoever listens that it was clicked. The event is named after the
button, so a button called `Resume` publishes `clicked_Resume`. While it is pressed or
chosen with the keys it changes its look."""
import genie
from genie import Behaviour, Param


class Button(Behaviour):
    sink: float = Param(2.0, hint='How far the caption goes down with the pressed button')

    def on_create(self):
        self.down = False

    def on_ui_click(self, event):
        genie.publish('clicked_' + self.object.name, button=self.object.name)

    def on_ui_state_changed(self, event):
        down = event['state'] == 'Pressed'
        if down != self.down:
            self.down = down
            if down:
                genie.publish("button_pressed")
