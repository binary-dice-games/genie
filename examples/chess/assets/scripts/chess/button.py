"""Any button: tells whoever listens that it was clicked. The event is named
after the button, so a button called `Resign` publishes `clicked_Resign`."""
import genie
from genie import Behaviour


class Button(Behaviour):
    def on_click(self, event):
        genie.publish('clicked_' + self.object.name, button=self.object.name)
