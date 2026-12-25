"""A clickable hub menu entry: forwards hover and click to the Menu."""
import genie
from genie import Behaviour, Param


class MenuItem(Behaviour):
    index: int = Param(0, 'Index', hint='Position of this entry in the menu, from 0.')
    menu: str = Param('Menu', 'Menu Object', hint='Name of the object that runs the menu script.')

    def on_pointer_enter(self, event):
        m = genie.scene.find(self.menu)
        if m:
            genie.send(m, 'hover', self.index)

    def on_click(self, event):
        m = genie.scene.find(self.menu)
        if m:
            genie.send(m, 'click', self.index)
