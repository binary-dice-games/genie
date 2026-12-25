"""A menu button of the UI demo: opens a panel, closes the top one or loads a
scene when clicked (`on_click` of the button's own object)."""
import genie
from genie import Behaviour, Param


class UiButton(Behaviour):
    open: str = Param('', 'Open Panel', hint='Name of the panel object to open.')
    close: bool = Param(False, 'Close Panel',
                        hint='Close the panel on top. Ignored when Open Panel is set.')
    scene: str = Param('', 'Load Scene',
                       hint='Scene file to load, when the button does not open or close a panel.')

    def on_click(self, event):
        if self.open:
            genie.ui.open(genie.scene.find(self.open))
        elif self.close:
            genie.ui.back()
        elif self.scene:
            genie.scene.load(self.scene)
