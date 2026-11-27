# Counts clicks on its object and reports them on the status label.
import genie
from genie import Behaviour


class Clicker(Behaviour):
    def on_create(self):
        self.clicks = 0

    def on_click(self, event):
        self.clicks += 1
        genie.send(genie.scene.find('ScriptStatus'), 'show_clicks', self.clicks)
