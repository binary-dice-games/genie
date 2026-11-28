"""Camera demo: Tab cycles zoom (orthographic size, pixel snapped), T
switches to the overview camera (a higher priority), E cycles colour
treatments (gamma/exposure/filter)."""
import genie
from genie import Behaviour
from scripts.common.demo import Buttons

SIZES = [180.0, 120.0, 90.0, 240.0]
MODES = [('Normal', 1.0, 1.0, [1.0, 1.0, 1.0]), ('Underwater', 1.0, 0.9, [0.55, 0.8, 1.0]),
         ('Night', 0.8, 0.6, [0.6, 0.65, 1.0]), ('Sepia', 1.0, 1.1, [1.0, 0.85, 0.6])]


class CameraDemo(Behaviour):
    def on_start(self):
        self.buttons = Buttons('Next', 'Toggle', 'Interact')
        self.size = 0
        self.mode = 0
        self.overview = False
        self.apply()

    def apply(self):
        cam = genie.scene.find('Main Camera')
        over = genie.scene.find('Overview')
        name, gamma, exposure, filt = MODES[self.mode]
        for c in (cam, over):
            if c:
                c.camera.gamma = gamma
                c.camera.exposure = exposure
                c.camera.color_filter = filt
        if cam:
            cam.camera.orthographic_size = SIZES[self.size]
        if over:
            over.camera.priority = 10 if self.overview else -1
        s = genie.scene.find('Status')
        if s:
            s.text.text = ('Overview camera' if self.overview else 'Follow camera, size ' + str(int(SIZES[self.size]))) + \
                '   look: ' + name

    def on_tick(self, dt):
        if self.buttons.pressed('Next'):
            self.size = (self.size + 1) % len(SIZES)
            self.apply()
        if self.buttons.pressed('Toggle'):
            self.overview = not self.overview
            self.apply()
        if self.buttons.pressed('Interact'):
            self.mode = (self.mode + 1) % len(MODES)
            self.apply()
