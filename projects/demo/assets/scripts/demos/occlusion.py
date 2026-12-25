"""Light occlusion demo (spec/50_light_occlusion): a torch circles the
courtyard but its light stops at the stone-wall tiles, the tree footprints,
the crate and barrel (image occluders) and a door that opens and closes."""
import math
import genie
from genie import Behaviour, Param, vec2


class Occlusion(Behaviour):
    torch_speed: float = Param(0.5, 'Orbit Speed', hint='Degrees per second.', category='Torch',
                               angle=True)
    torch_radius: float = Param(130.0, 'Orbit Radius', hint='World units.', category='Torch',
                                range=(0, 500))
    door_period: float = Param(3.0, 'Door Period', hint='Seconds the door stays open, then closed.',
                               range=(0.1, 30))

    def on_start(self):
        torch = genie.scene.find('Torch')
        self.center = torch.pose.position.xy if torch else vec2(0.0, 0.0)
        self.open = False

    def on_tick(self, dt):
        t = genie.time.time
        torch = genie.scene.find('Torch')
        if torch:
            a = t * self.torch_speed
            torch.pose.position = self.center + vec2(math.cos(a) * self.torch_radius,
                                                     math.sin(a) * self.torch_radius * 0.6)
        door = genie.scene.find('Door')
        if door:
            now_open = int(t / self.door_period) % 2 == 1
            if now_open != self.open:
                self.open = now_open
                door.occluder.enabled = not now_open
                door.visible = not now_open
