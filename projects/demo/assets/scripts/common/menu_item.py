"""A clickable hub menu entry: forwards hover and click to the Menu."""
import genie
from genie import Behaviour


class MenuItem(Behaviour):
    index: int = 0
    menu: str = 'Menu'

    def on_pointer_enter(self, event):
        m = genie.scene.find(self.menu)
        if m:
            genie.send(m, 'hover', self.index)

    def on_click(self, event):
        m = genie.scene.find(self.menu)
        if m:
            genie.send(m, 'click', self.index)
