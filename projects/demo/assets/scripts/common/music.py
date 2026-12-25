"""Starts a scene's music track (crossfading from whatever played before)."""
import genie
from genie import Behaviour, Param


class Music(Behaviour):
    track: str = Param('', 'Track', hint='Music file, such as audio/music/title.wav. Empty: none.')
    volume: float = Param(0.7, 'Volume', range=(0, 1))

    def on_start(self):
        if self.track:
            genie.audio.crossfade_to(self.track, self.volume, 800)
