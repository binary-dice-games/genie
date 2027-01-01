"""The stairs down. Who is on them is through, safe, and waits below for the others."""
import genie
from genie import Behaviour


class Stairs(Behaviour):
    def on_enter(self, other):
        if other.has_tag('hero'):
            genie.send(other, 'go_below')
