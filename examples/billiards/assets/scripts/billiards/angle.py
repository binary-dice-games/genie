"""The arc below the large ball: how far the cue is raised."""
import math
import genie
from genie import Behaviour
import scripts.billiards.pointer as pointer
import scripts.billiards.table as table


class Angle(Behaviour):
    def on_start(self):
        self.held = False
        self.subscribe('table_shoot', self.on_button)

    def on_button(self, event):
        p = pointer.place()
        self.held = event['params']['pressed'] and table.state == 'aiming' and genie.time.scale > 0 \
            and p is not None and table.tool_at(p) == 'angle'

    def on_tick(self, dt):
        p = pointer.place() if self.held else None
        if p is not None and table.state == 'aiming':
            x, y = p.x - table.ANGLE[0], table.ANGLE[1] - p.y
            tilt = genie.clamp(math.atan2(max(y, 0.0), max(x, 0.01)), 0.0, table.STEEPEST)
            table.tilt = 0.0 if tilt < 0.05 else tilt
        self.object.pose.set_position(table.ANGLE[0] + table.ANGLE[2] * math.cos(table.tilt),
                                      table.ANGLE[1] - table.ANGLE[2] * math.sin(table.tilt))
