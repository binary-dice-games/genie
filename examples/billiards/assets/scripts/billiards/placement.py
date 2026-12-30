"""Ball in hand: the cue ball follows the mouse, wherever it may stand."""
import genie
from genie import Behaviour
import scripts.billiards.pointer as pointer
import scripts.billiards.table as table


class Placement(Behaviour):
    def on_start(self):
        self.subscribe('table_shoot', self.on_button)

    def pointer(self):
        """The mouse, if it is over the table."""
        p = pointer.place()
        if p is None or genie.time.scale == 0 or genie.ui.is_pointer_over_ui():
            return None
        if abs(p.x) > table.HALF[0] + 8 or abs(p.y) > table.HALF[1] + 8:
            return None
        return p

    def on_button(self, event):
        if event['params']['pressed'] and table.state == 'placing' and self.pointer() is not None:
            self.follow()
            genie.send(self.object, 'placed')

    def on_tick(self, dt):
        if table.state == 'placing':
            self.follow()

    def follow(self):
        p = self.pointer()
        if p is None:
            return
        right = table.HEAD if table.hand == 'head' else table.HALF[0] - table.BALL
        x = genie.clamp(p.x, table.BALL - table.HALF[0], right)
        y = genie.clamp(p.y, table.BALL - table.HALF[1], table.HALF[1] - table.BALL)
        here = table.balls[0].place()
        if (x != here.x or y != here.y) and table.is_free(x, y):
            table.balls[0].put(x, y)
