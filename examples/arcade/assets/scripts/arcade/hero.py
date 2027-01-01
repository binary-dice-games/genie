"""A hero: walks as its player wants. Every hero has this script; `player` tells them apart."""
import math
import genie
from genie import Behaviour, Param

CELL = 16


class Hero(Behaviour):
    player: int = Param(1, hint='The local player who moves it')
    kind: str = Param('knight', hint='Its picture: archer, knight or mage')
    speed: float = Param(5.0, hint='Cells a second')

    def on_start(self):
        self.body = self.object.rigidbody
        self.show('idle')

    def become(self, player, kind):
        """Said by who makes the hero."""
        self.player = player
        self.kind = kind
        self.show('idle')

    def show(self, animation):
        image = 'textures/' + self.kind + '.atlas#' + self.kind
        if self.object.anim.image != image:
            self.object.anim.image = image
        if self.object.anim.animation != animation:
            self.object.anim.animation = animation

    def on_tick(self, dt):
        move = genie.input.action_value2d('Move', self.player)
        x, y = move.x, move.y
        length = math.sqrt(x * x + y * y)
        if length > 1:              # two keys at once are not faster than one
            x, y = x / length, y / length
        self.body.set_linear_velocity(x * self.speed * CELL, y * self.speed * CELL)
        self.object.pose.face(x, y)
        self.show('walk' if length > 0 else 'idle')
