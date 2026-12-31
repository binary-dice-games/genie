"""The cloth under a finger. A finger does not hover, so on a touch screen the press
itself says where it is; aim.py and placement.py follow it from there."""
import genie
from genie import Behaviour


class Touch(Behaviour):
    def on_click(self, event):
        if genie.platform.touch and genie.time.scale > 0:
            genie.send(genie.scene.find('Match'), 'touched', event['x'], event['y'])
