"""Text & UI demo: rotating text, a typewriter dialog line, a live clock."""
import genie
from genie import Behaviour, Param

LINE = 'Text boxes wrap at their width and keep their size at any zoom. This line types itself out.'


class Spin(Behaviour):
    speed: float = Param(0.8, 'Speed', hint='Degrees per second.', angle=True)

    def on_tick(self, dt):
        self.object.pose.set_rotation(genie.time.time * self.speed)


class Typewriter(Behaviour):
    def on_start(self):
        self.start(self.type())

    def type(self):
        while True:
            for i in range(len(LINE) + 1):
                self.object.text.text = LINE[:i]
                yield genie.wait_seconds(0.04)
            yield genie.wait_seconds(2.0)
