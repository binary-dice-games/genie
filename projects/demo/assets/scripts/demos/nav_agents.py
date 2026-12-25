"""Navigation demo: the grid is baked from the scene's static bodies and
terrain zones; clicking the floor sends every agent along a weighted A*
path, shown as dots. Paths are searched on the navigation worker thread
(genie.nav.request_path) and collected when ready (genie.nav.take_path),
so a long search never stalls a frame. T toggles the door (a
NavBlockingComponent)."""
import genie
from genie import Behaviour, Param, vec2
from scripts.common.demo import Buttons


class Navigator(Behaviour):
    def on_start(self):
        genie.nav.bake(self.scene)
        self.buttons = Buttons('Toggle')
        self.dots = []
        self.pending = {}  # ticket -> agent waiting for its path

    def on_tick(self, dt):
        for ticket, agent in list(self.pending.items()):
            res = genie.nav.take_path(ticket)
            if res.status == 'pending':
                continue
            del self.pending[ticket]
            if res.status == 'ready':
                self.arrived(agent, res)
        if self.buttons.pressed('Toggle'):
            door = genie.scene.find('Door')
            if door:
                block = door.get_component('NavBlockingComponent')
                block.blocking = not block.blocking
                door.anim.animation = 'open'
                door.anim.playing = True
                if block.blocking:
                    door.anim.playing = False
                say('Door ' + ('closed' if block.blocking else 'open') + ': paths ' +
                    ('go around' if block.blocking else 'go through'))

    def go(self, target):
        for d in self.dots:
            genie.scene.destroy(d)
        self.dots = []
        for ticket in self.pending:
            genie.nav.cancel_path(ticket)
        self.pending = {}
        for agent in genie.scene.find_by_tag('agent'):
            p = agent.pose.position
            ticket = genie.nav.request_path(self.scene, p.x, p.y, target.x, target.y)
            if ticket:
                self.pending[ticket] = agent

    def arrived(self, agent, res):
        if not res.found:
            say('No path for ' + agent.name)
            return
        # Lists of vec2 cannot cross genie.send(): send the engine's array.
        genie.send(agent, 'follow', res.points)
        for q in to_vecs(res.points)[::2]:
            self.dots.append(genie.scene.spawn('Dot', at=q, components={
                'SpriteComponent': {'width': 6.0, 'height': 6.0, 'emissive': 1.0},
                'AnimatedSpriteComponent': {'image': 'textures/fx.atlas#sparkle', 'animation': 'twinkle',
                                          'frame_rate': 6.0}}))


class Floor(Behaviour):
    def on_click(self, event):
        nav = genie.scene.find('Navigator')
        if nav:
            genie.send(nav, 'go', vec2(event['x'], event['y']))


class Agent(Behaviour):
    speed: float = Param(60.0, 'Walk Speed', hint='World units per second.', range=(0, 500))

    def on_start(self):
        self.path = []

    def follow(self, pts):
        self.path = to_vecs(pts)

    def on_tick(self, dt):
        if not self.path:
            return
        p = self.object.pose.position.xy
        goal = self.path[0]
        d = goal - p
        dist = (d.x * d.x + d.y * d.y) ** 0.5
        step = self.speed * dt
        if dist <= step:
            self.object.pose.position = goal
            self.path.pop(0)
        else:
            self.object.pose.position = p + d * (step / dist)


def to_vecs(points):
    return [vec2(points[i].x, points[i].y) for i in range(len(points))]


def say(text):
    s = genie.scene.find('Status')
    if s:
        s.text.text = text
