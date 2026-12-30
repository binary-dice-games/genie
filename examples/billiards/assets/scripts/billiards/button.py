"""Any button: tells whoever listens that it was clicked. The event is named
after the button, so a button called `Resume` publishes `clicked_Resume`."""
import genie
from genie import Behaviour
import scripts.billiards.pointer as pointer


class Button(Behaviour):
    def on_click(self, event):
        genie.publish('clicked_' + self.object.name, button=self.object.name)

    def on_ui_state_changed(self, event):
        if event['state'] in ('Hover', 'Pressed'):
            pointer.enter(self.object)
        else:
            pointer.leave(self.object)

    def on_disable(self):
        pointer.leave(self.object)
