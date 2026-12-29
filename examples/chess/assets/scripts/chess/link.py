"""A web address that opens in the browser when it is clicked."""
import genie
from scripts.chess.button import Button


class Link(Button):
    def on_click(self, event):
        genie.open_url('https://' + self.object.text.text)
