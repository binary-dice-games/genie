"""Wall shadows demo (spec/33_2d_shadows section 5.3): an upright wall
tilemap casting shadows. The sun circles the sky, a torch circles the
courtyard; T switches between them."""
import math
import genie
from genie import Behaviour, Param, vec2
from scripts.common.demo import Buttons

MODES = ['Sun', 'Torch']


class WallShadows(Behaviour):
    sun_speed: float = Param(0.35, 'Sun Speed', hint='Degrees per second.', angle=True)
    torch_speed: float = Param(0.8, 'Orbit Speed', hint='Degrees per second.', category='Torch',
                               angle=True)
    torch_radius: float = Param(120.0, 'Orbit Radius', hint='World units.', category='Torch',
                                range=(0, 500))

    def on_start(self):
        self.buttons = Buttons('Toggle')
        self.mode = 0
        torch = genie.scene.find('Torch')
        self.center = torch.pose.position.xy if torch else vec2(0.0, 0.0)
        self.apply()

    def apply(self):
        sun = genie.scene.find('Sun')
        torch = genie.scene.find('Torch')
        amb = genie.scene.find('Ambient')
        day = MODES[self.mode] == 'Sun'
        if sun:
            sun.light.intensity = 0.9 if day else 0.0
        if torch:
            torch.light.intensity = 0.0 if day else 2.2
        if amb:
            amb.light.intensity = 0.45 if day else 0.12
        info = genie.scene.find('Status')
        if info:
            info.text.text = 'Light: ' + MODES[self.mode] + '   (T: switch)'

    def on_tick(self, dt):
        if self.buttons.pressed('Toggle'):
            self.mode = (self.mode + 1) % len(MODES)
            self.apply()
        t = genie.time.time
        sun = genie.scene.find('Sun')
        if sun:
            sun.pose.rotation = t * self.sun_speed
        torch = genie.scene.find('Torch')
        if torch:
            a = t * self.torch_speed
            torch.pose.position = self.center + vec2(math.cos(a) * self.torch_radius,
                                                     math.sin(a) * self.torch_radius * 0.6)
