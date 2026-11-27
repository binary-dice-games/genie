# Keeps a text label up to date with the script frame counter and clicks.
import genie
from genie import Behaviour


class Status(Behaviour):
    def on_create(self):
        self.clicks = 0

    def on_tick(self, dt):
        if genie.time.frame % 10 == 0:
            self.refresh()

    def show_clicks(self, clicks):
        self.clicks = clicks
        self.refresh()

    def refresh(self):
        self.object.text.text = ('Scripts running - frame ' + str(genie.time.frame) +
                                 ' - clicks ' + str(self.clicks))
