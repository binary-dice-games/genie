"""Visibility demo (spec/52_visibility): aims the hero's eyes at the mouse (or
where the hero walks) and opens and closes the door."""
import math
import genie
from genie import Behaviour, Param, vec2


class Visibility(Behaviour):
    door_period: float = Param(4.0, 'Door Period', hint='Seconds the door stays open, then closed.',
                               range=(0.1, 30))
    glance_hold: int = Param(20, 'Hold', hint='Ticks the hero looks right at the start.',
                             category='First Glance', range=(0, 120))
    glance_turn: int = Param(16, 'Turn', hint='Ticks the hero then takes to look up.',
                             category='First Glance', range=(1, 120))

    def on_start(self):
        self.open = False
        self.aim = vec2(0.0, -1.0)
        self.ticks = 0
        self.anchor = None
        self.aiming = False

    def on_tick(self, dt):
        hero = genie.scene.find('Hero')
        eyes = genie.scene.find('Eyes')
        if hero and eyes:
            p = hero.pose.position
            pointer = genie.camera.pointer_world()
            move = genie.input.action_value2d('Move')
            self.ticks += 1
            # A glance to the right that turns upwards, until the player aims.
            glance_ticks = self.glance_hold + self.glance_turn
            if self.ticks <= glance_ticks:
                turned = max(self.ticks - self.glance_hold, 0) / self.glance_turn
                angle = -math.pi / 2 * turned
                self.aim = vec2(math.cos(angle), math.sin(angle))
            # The mouse takes over once it really moves after the glance: a
            # resting one is left alone.
            if pointer is not None and self.ticks > glance_ticks:
                if self.anchor is None:
                    self.anchor = (pointer[0], pointer[1])
                elif not self.aiming:
                    moved = abs(pointer[0] - self.anchor[0]) + abs(pointer[1] - self.anchor[1])
                    self.aiming = moved > 8.0
                if self.aiming:
                    self.aim = vec2(pointer[0] - p.x, pointer[1] - p.y)
            if abs(move.x) > 0.01 or abs(move.y) > 0.01:
                self.aim = vec2(move.x, move.y)
            eyes.pose.rotation = math.atan2(self.aim.y, self.aim.x) + math.pi / 2
        door = genie.scene.find('Door')
        if door:
            now_open = int(genie.time.time / self.door_period) % 2 == 1
            if now_open != self.open:
                self.open = now_open
                door.occluder.enabled = not now_open
                door.visible = not now_open
