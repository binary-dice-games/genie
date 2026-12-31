"""The main menu and its panels: level selection, settings and credits."""
import genie
from genie import Behaviour, Param


class MainMenu(Behaviour):
    drift: float = Param(14.0, hint='How fast the landscape behind the menu moves, in units a second')
    first: float = Param(230.0, 'From', hint='Where the camera starts')
    last: float = Param(1800.0, 'To', hint='Where it turns back')

    def on_start(self):
        genie.time.scale = 1.0
        self.subscribe('clicked_Play', lambda e: self.open('LevelsPanel'))
        self.subscribe('clicked_Settings', lambda e: self.open('SettingsPanel'))
        self.subscribe('clicked_Credits', lambda e: self.open('CreditsPanel'))
        self.subscribe('clicked_Back', lambda e: genie.ui.back())
        self.subscribe('clicked_Quit', lambda e: genie.app.quit())
        self.camera = genie.scene.find('Camera')

    def open(self, name):
        genie.ui.open(genie.scene.find(name))

    def on_tick(self, dt):
        p = self.camera.pose.position
        x = p.x + self.drift * dt
        if x > self.last or x < self.first:
            self.drift = -self.drift
        self.camera.pose.set_position(genie.clamp(x, self.first, self.last), p.y, p.z)
