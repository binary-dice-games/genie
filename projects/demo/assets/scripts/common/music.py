"""Starts a scene's music track (crossfading from whatever played before)."""
import genie
from genie import Behaviour


class Music(Behaviour):
    track: str = ''
    volume: float = 0.7

    def on_start(self):
        if self.track:
            genie.audio.crossfade_to(self.track, self.volume, 800)
