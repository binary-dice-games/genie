"""A saw: hurts who touches it. Its *Path Follower* moves it: turn *Playing* on
and drag the end of its line."""
from genie import Behaviour
import scripts.platformer.level as level


class Saw(Behaviour):
    def on_enter(self, other):
        if other.has_tag('hero'):
            level.hero.hurt()
