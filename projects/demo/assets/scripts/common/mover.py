"""Moves an object from the Move action and plays the matching
walk/run/idle animation (`<action>-<direction>`) of its AnimatedSprite.
Demo scaffolding, not a player controller: no combat, no state machine.
Uses the RigidbodyComponent when there is one, so walls block it. Passing
in front of or behind props is the World layer's YSort
(spec/27_sprite_sorting), not this script's business."""
import genie
from genie import Behaviour, Param, vec2


class Mover(Behaviour):
    speed: float = Param(70.0, 'Walk Speed', hint='World units per second.', range=(0, 500))
    run_speed: float = Param(130.0, 'Run Speed', hint='World units per second, while Run is held.',
                             range=(0, 500))
    action: str = Param('Move', 'Move Action', hint='2D input action that moves the object.')
    view_relative: bool = Param(False, 'View Relative',
                                hint='Up on the stick moves up the screen even when the camera is turned.')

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
            if self.view_relative:
                x, y = genie.camera.view_to_world(x, y)
        else:
            x, y = 0.0, 0.0
        body = self.object.get_component('RigidbodyComponent')
        if body:
            body.set_linear_velocity(x=x, y=y)
        else:
            p = self.object.pose.position
            self.object.pose.position = vec2(p.x + x * dt, p.y + y * dt)
        name = ('run' if running else 'walk') + '-' + self.facing if moving else 'idle-' + self.facing
        if name != self.anim_name:
            self.anim_name = name
            self.object.anim.animation = name
