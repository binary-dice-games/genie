"""Any button: tells whoever listens that it was clicked. The event is named after the
button, so a button called `Resume` publishes `clicked_Resume`."""
import genie
from genie import Behaviour


class Button(Behaviour):
    def on_ui_click(self, event):
        genie.publish('clicked_' + self.object.name)
