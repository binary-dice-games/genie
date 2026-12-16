"""A menu button of the UI demo: opens a panel, closes the top one or loads a
scene when clicked (`on_click` of the button's own object)."""
import genie
from genie import Behaviour


class UiButton(Behaviour):
    open: str = ''    # name of the panel object to open
    close: bool = False  # close the panel on top
    scene: str = ''   # scene to load

    def on_click(self, event):
        if self.open:
            genie.ui.open(genie.scene.find(self.open))
        elif self.close:
            genie.ui.back()
        elif self.scene:
            genie.scene.load(self.scene)
