"""Smoothed follow camera, clamped to the scene's playable area."""
import genie
from genie import Behaviour, vec2


class Follow(Behaviour):
    target: str = 'Hero'
    smoothing: float = 6.0
    min_x: float = -10000.0
    min_y: float = -10000.0
    max_x: float = 10000.0
    max_y: float = 10000.0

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
