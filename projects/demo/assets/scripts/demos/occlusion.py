"""Light occlusion demo (spec/50_light_occlusion): a torch circles the
courtyard but its light stops at the stone-wall tiles, the tree footprints,
the crate and barrel (image occluders) and a door that opens and closes."""
import math
import genie
from genie import Behaviour, vec2


class Occlusion(Behaviour):
    torch_speed: float = 0.5
    torch_radius: float = 130.0
    door_period: float = 3.0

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
                door.sprite.visible = not now_open if hasattr(door.sprite, 'visible') else True
