"""Smoothed follow camera, clamped to the scene's playable area."""
import genie
from genie import Behaviour, Param, vec2


class Follow(Behaviour):
    target: str = Param('Hero', 'Target', hint='Name of the object to follow.')
    smoothing: float = Param(6.0, 'Smoothing',
                             hint='How fast the camera catches up; higher is tighter.', range=(0, 30))
    min_x: float = Param(-10000.0, 'Min X', hint='Left limit of the camera center.',
                         category='Bounds', step=1)
    min_y: float = Param(-10000.0, 'Min Y', hint='Top limit of the camera center.',
                         category='Bounds', step=1)
    max_x: float = Param(10000.0, 'Max X', hint='Right limit of the camera center.',
                         category='Bounds', step=1)
    max_y: float = Param(10000.0, 'Max Y', hint='Bottom limit of the camera center.',
                         category='Bounds', step=1)

    def on_late_tick(self, dt):
        t = genie.scene.find(self.target)
        if not t:
            return
        goal = t.pose.position
        p = self.object.pose.position
        k = min(1.0, dt * self.smoothing)
        x = genie.clamp(p.x + (goal.x - p.x) * k, self.min_x, self.max_x)
        y = genie.clamp(p.y + (goal.y - p.y) * k, self.min_y, self.max_y)
        self.object.pose.position = vec2(x, y)
