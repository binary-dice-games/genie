"""Moves an object from the Move action and plays the matching
walk/run/idle animation (`<action>-<direction>`) of its AnimatedMesh.
Demo scaffolding, not a player controller: no combat, no state machine.
Uses the RigidbodyComponent when there is one, so walls block it."""
import genie
from genie import Behaviour, vec2


class Mover(Behaviour):
    speed: float = 70.0
    run_speed: float = 130.0
    action: str = 'Move'
    # Depth from screen y, so the mover passes in front of a prop when below
    # it and behind it when above (same mapping as the scene bootstrap's
    # world_depth(): y_min..y_max -> 0.80..0.12).
    depth_from_y: bool = True
    y_min: float = -400.0
    y_max: float = 400.0
    feet_offset: float = 28.0  # pose (sprite centre) to the feet, in pixels

    def on_start(self):
        self.facing = 'down'
        self.anim_name = ''

    def on_tick(self, dt):
        v = genie.input.action_value2d(self.action)
        x, y = v.x, v.y
        moving = abs(x) > 0.01 or abs(y) > 0.01
        running = bool(genie.input.action_pressed('Run'))
        if moving:
            if abs(x) > abs(y):
                self.facing = 'right' if x > 0 else 'left'
            else:
                self.facing = 'down' if y > 0 else 'up'
            n = (x * x + y * y) ** 0.5
            speed = self.run_speed if running else self.speed
            x, y = x / n * speed, y / n * speed
        else:
            x, y = 0.0, 0.0
        body = self.object.get_component('RigidbodyComponent')
        if body:
            body.set_linear_velocity(x=x, y=y)
        else:
            p = self.object.pose.position
            self.object.pose.position = vec2(p.x + x * dt, p.y + y * dt)
        if self.depth_from_y:
            y_now = self.object.pose.position.y + self.feet_offset
            t = genie.clamp((y_now - self.y_min) / (self.y_max - self.y_min), 0.0, 1.0)
            self.object.pose.depth = 0.80 - 0.68 * t
        name = ('run' if running else 'walk') + '-' + self.facing if moving else 'idle-' + self.facing
        if name != self.anim_name:
            self.anim_name = name
            self.object.anim.animation = name
