"""One piece on the board: moves to its square and forwards clicks. board.py
tells it what to do; it knows no rules."""
import genie
from genie import Behaviour, vec3
import scripts.chess.pointer as pointer

SLIDE = 0.24        # seconds a move takes
HOP = 26.0          # how high a knight jumps


class Piece(Behaviour):
    def on_create(self):
        self.square = -1

    def set_up(self, square, image):
        self.square = square
        self.show(image)

    def show(self, image):
        self.object.get_component('SpriteComponent').image = image

    def on_click(self, event):
        genie.send(genie.scene.find('Board'), 'piece_clicked', self.square, event['x'], event['y'])

    def on_pointer_enter(self, event):
        pointer.enter_piece(self.square)

    def on_pointer_exit(self, event):
        pointer.leave_piece(self.square)

    def go(self, square, x, y, hop, image):
        """Move to a square; `image` is what it looks like once there."""
        self.square = square
        self.start(self.slide(x, y, hop, image))

    def slide(self, x, y, hop, image):
        start = self.object.pose.position
        t = 0.0
        while t < 1.0:
            t = min(1.0, t + genie.time.dt / SLIDE)
            k = t * t * (3 - 2 * t)
            height = HOP * 4 * t * (1 - t) if hop else 0.0
            self.object.pose.position = vec3(genie.lerp(start.x, x, k), genie.lerp(start.y, y, k), height)
            yield genie.next_frame()
        self.show(image)

    def be_captured(self):
        self.square = -1
        self.start(self.vanish())

    def vanish(self):
        yield genie.wait_seconds(SLIDE * 0.7)   # until the other piece arrives
        sprite = self.object.get_component('SpriteComponent')
        t = 0.0
        while t < 1.0:
            t = min(1.0, t + genie.time.dt / 0.15)
            sprite.color = [1.0, 1.0, 1.0, 1.0 - t]
            yield genie.next_frame()
        genie.scene.destroy(self.object)
