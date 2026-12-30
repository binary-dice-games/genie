"""Shows a ball: gives the shader its picture and how it is turned. By itself it
rolls as far as its object moves, for the large balls of the menu and the result."""
import genie
from genie import Behaviour, Param
import scripts.billiards.turning as turning

# The number is a quarter of the way around the picture, on the ball's left.
NUMBER_UP = (0.0, 0.70710678, 0.0, 0.70710678)


class BallSkin(Behaviour):
    number: int = Param(8, 'Number', hint='0 is the cue ball', range=(0, 15))
    still: bool = Param(False, 'Number Up', hint='Does not roll: the number (or the red dot) stays towards the viewer')

    def on_create(self):
        self.sprite = self.object.get_component('SpriteComponent')
        self.shown = None
        self.last = None

    def on_start(self):
        self.wear(self.number)

    def wear(self, number):
        """Becomes the ball with this number."""
        self.number = number
        self.sprite.shader_textures.ball_map = 'textures/balls/ball_' + str(number) + '.png'
        self.turn = NUMBER_UP if self.still else turning.anyhow()

    def show(self, number):
        """For genie.send: be this ball, with its number up."""
        self.still = True
        self.wear(number)

    def roll(self, number):
        """For genie.send: be this ball, and roll from here, beginning with its number up."""
        self.still, self.last = False, None
        self.wear(number)
        self.turn = NUMBER_UP

    def spinning(self, dt):
        """The spin now: that of a ball which rolls where the object goes."""
        if self.still:
            return (0.0, 0.0, 0.0)
        here = self.object.pose.position.xy
        last, self.last = self.last, here
        if last is None or dt <= 0:
            return (0.0, 0.0, 0.0)
        radius = self.sprite.width * self.object.pose.scale.x / 2
        return (-(here.y - last.y) / dt / radius, (here.x - last.x) / dt / radius, 0.0)

    def on_late_tick(self, dt):
        self.turn = turning.turned(self.turn, self.spinning(dt), dt)
        if self.turn != self.shown:
            self.shown = self.turn
            self.sprite.shader_params.orientation = [self.turn[0], self.turn[1], self.turn[2], self.turn[3]]
