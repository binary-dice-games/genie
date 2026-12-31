"""Ball in hand: the cue ball follows the mouse, wherever it may stand, and a click places
it. A finger drags it and places it when it lets go."""
import genie
from genie import Behaviour
import scripts.billiards.pointer as pointer
import scripts.billiards.table as table


class Placement(Behaviour):
    def on_start(self):
        self.finger = False         # is one on the table?
        self.subscribe('table_shoot', self.on_button)

    def touched(self, x, y):
        if table.state == 'placing':
            self.finger = genie.input.action_pressed('Shoot')
            if not self.finger:     # a quick tap: it is gone already
                self.place()

    def pointer(self):
        """The mouse, if it is over the table."""
        p = pointer.place()
        if p is None or genie.time.scale == 0 or genie.ui.is_pointer_over_ui():
            return None
        if abs(p.x) > table.HALF[0] + 8 or abs(p.y) > table.HALF[1] + 8:
            return None
        return p

    def on_button(self, event):
        ready = not event['params']['pressed'] and self.finger if genie.platform.touch else event['params']['pressed']
        self.finger = False
        if ready and table.state == 'placing':
            self.place()

    def place(self):
        if self.pointer() is not None:
            self.follow()
            genie.send(self.object, 'placed')

    def on_tick(self, dt):
        if table.state == 'placing' and (self.finger or not genie.platform.touch):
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
