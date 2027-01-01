"""One level: prepares the paths of its monsters."""
import genie
from genie import Behaviour


class Level(Behaviour):
    def on_start(self):
        genie.nav.bake_async(self.scene)
