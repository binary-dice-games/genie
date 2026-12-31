"""Phones: the ball and the arc at the right are larger where the screen has room for it."""
import genie
from genie import Behaviour, vec2
import scripts.billiards.table as table

EDGE = 81.0                     # where the frame of the table ends
WIDE = 10.5                     # what the tools need beside it
MIDDLE = 3.0                    # y between the two
LARGEST = 1.9


class Tools(Behaviour):
    def on_start(self):
        self.size = 1.0
        self.first = (table.SPOT, table.ANGLE)

    def on_disable(self):
        table.SPOT, table.ANGLE = self.first

    def on_tick(self, dt):
        if not genie.platform.mobile:
            return
        right = -genie.camera.screen_to_world(0, 0)[0]      # the camera looks at x 0
        size = genie.clamp((right - EDGE) / WIDE, 1.0, LARGEST)
        if abs(size - self.size) > 0.01:                    # also when the phone is turned
            self.size = size
            self.resize(size)

    def resize(self, size):
        spot, angle = self.first
        table.SPOT = (EDGE + (spot[0] - EDGE) * size, MIDDLE + (spot[1] - MIDDLE) * size, spot[2] * size)
        table.ANGLE = (EDGE + (angle[0] - EDGE) * size, MIDDLE + (angle[1] - MIDDLE) * size, angle[2] * size)
        half = angle[2] / 2 * size
        self.place('Spot', table.SPOT[0], table.SPOT[1], 9.0 * size)
        self.place('Arc', table.ANGLE[0] + half, table.ANGLE[1] - half, 9.143 * size)
        self.place('Angle', table.ANGLE[0] + table.ANGLE[2], table.ANGLE[1], 2.2 * size)

    def place(self, name, x, y, size):
        thing = genie.scene.find(name)
        thing.pose.set_position(x, y)
        sprite = thing.get_component('SpriteComponent')
        sprite.width = sprite.height = size
