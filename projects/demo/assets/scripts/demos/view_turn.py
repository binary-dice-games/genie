"""View directions demo (spec/53_view_directions): a house painted on a
volume tilemap, seen from all four sides. T turns the camera a quarter turn;
walls of both grid axes stay joined under the perspective. Also the isometric
view demo (spec/61_isometric_view): the same house, another camera."""
import genie
from genie import Behaviour, vec2
from scripts.common.demo import Buttons

DIRECTIONS = ['North', 'East', 'South', 'West']
# Screen-placed texts, children of the camera.
HUD = ['Title', 'Help', 'Status']


class ViewTurn(Behaviour):

    def on_start(self):
        self.buttons = Buttons('Toggle')
        # Where each text sits on screen: its offset in the unturned scene.
        self.hud = {}
        for name in HUD:
            obj = genie.scene.find(name)
            if obj:
                p = obj.pose.position
                self.hud[name] = (p.x, p.y)

    def on_tick(self, dt):
        direction = genie.camera.direction
        if self.buttons.pressed('Toggle'):
            index = (DIRECTIONS.index(direction) + 1) % len(DIRECTIONS)
            genie.scene.find('Main Camera').camera.view_direction = DIRECTIONS[index]
        # The same screen offset is another world offset in a turned view.
        for name in self.hud:
            x, y = self.hud[name]
            if genie.camera.pitch == 'Isometric':
                y *= 2 # the ground's depth is drawn at half its size
            genie.scene.find(name).pose.position = vec2(*genie.camera.view_to_world(x, y))
        status = genie.scene.find('Status')
        if status:
            status.text.text = 'Looking ' + direction + '   (T: turn)'
