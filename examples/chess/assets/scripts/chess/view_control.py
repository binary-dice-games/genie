"""The camera: from above or isometric, flat (2D) or in perspective (3D), and
from whose side of the table."""
import math

import genie
from genie import Behaviour, vec2
import scripts.chess.table as table

PERSPECTIVE = 0.24
# (view, depth) -> half the height of the view in world units, and how far
# down the screen the board sits, which makes room for the bar at the top.
FRAMING = {
    ('Top', '2d'): (180.0, 14.0),
    ('Top', '3d'): (196.0, 2.0),
    ('Isometric', '2d'): (180.0, 10.0),
    ('Isometric', '3d'): (180.0, 6.0),
}
# On a phone the bar's buttons are beside the board (phone.py), which gets the room.
PHONE = {
    ('Top', '2d'): (150.0, 6.0),
    ('Top', '3d'): (178.0, -4.0),
    ('Isometric', '2d'): (172.0, 6.0),
    ('Isometric', '3d'): (172.0, 4.0),
}
BUTTONS = {'ViewTop': ('chess.view', 'Top'), 'ViewIso': ('chess.view', 'Isometric'),
           'Depth2D': ('chess.depth', '2d'), 'Depth3D': ('chess.depth', '3d')}


class ViewControl(Behaviour):
    def on_start(self):
        self.camera = self.object.get_component('CameraComponent')
        self.shown = None
        self.side = 'white'
        self.light = genie.scene.find('Light')
        self.light_angle = self.light.pose.rotation
        for name in BUTTONS:
            self.subscribe('clicked_' + name, self.on_button)
        self.subscribe('turn_changed', self.on_turn_changed)

    def on_button(self, event):
        key, value = BUTTONS[event['params']['button']]
        genie.settings.set(key, value)

    def on_turn_changed(self, event):
        side = 'black' if table.mine == 'black' else 'white'
        if table.mine == 'both' and genie.settings.get('chess.turn_board', False):
            side = table.turn()
        if side != self.side:
            self.side = side
            self.start(self.turn(side, 0.0 if table.mine != 'both' else 0.7))

    def turn(self, side, delay):
        if delay:
            yield genie.wait_seconds(delay)     # let the move finish first
        if side == self.side:
            self.camera.view_direction = 'South' if side == 'black' else 'North'
            # The light comes from the player's side of the table: a piece with
            # the light behind it is dark.
            self.light.pose.rotation = self.light_angle + (math.pi if side == 'black' else 0.0)
            # The coordinates stand the right way up for whoever looks.
            genie.scene.find('Coordinates').visible = side == 'white'
            genie.scene.find('CoordinatesBlack').visible = side == 'black'
            self.shown = None

    def on_tick(self, dt):
        view = genie.settings.get('chess.view', 'Top')
        depth = genie.settings.get('chess.depth', '2d')
        if (view, depth) != self.shown:
            self.shown = (view, depth)
            size, down = (PHONE if genie.platform.mobile else FRAMING)[self.shown]
            self.camera.view_pitch = view
            self.camera.orthographic_size = size
            # Down the screen depends on where the camera looks.
            sign = -1.0 if self.camera.view_direction == 'South' else 1.0
            if view == 'Isometric':
                self.object.pose.position = vec2(-down * sign, -down * sign)
            else:
                self.object.pose.position = vec2(0.0, -down * sign)
            for name in BUTTONS:
                key, value = BUTTONS[name]
                on = value in self.shown
                genie.scene.find(name).get_component('UiButtonComponent').normal_image = \
                    'textures/ui.atlas#button-chosen' if on else 'textures/ui.atlas#button-normal'
        # The ground tilts smoothly.
        goal = PERSPECTIVE if depth == '3d' else 0.0
        if self.camera.perspective != goal:
            self.camera.perspective = genie.move_towards(self.camera.perspective, goal, dt * 0.8)
