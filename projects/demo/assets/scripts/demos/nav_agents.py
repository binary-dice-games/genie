"""Navigation demo: the grid is baked from the scene's static bodies and
terrain zones; clicking the floor sends every agent along a weighted A*
path (genie.nav.find_path), shown as dots. T toggles the door (a
NavBlockingComponent)."""
import genie
from genie import Behaviour, vec2
from scripts.common.demo import Buttons


class Navigator(Behaviour):
    def on_start(self):
        genie.nav.bake(self.scene)
        self.buttons = Buttons('Toggle')
        self.dots = []

    def on_tick(self, dt):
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
        for agent in genie.scene.find_by_tag('agent'):
            p = agent.pose.position
            res = genie.nav.find_path(self.scene, p.x, p.y, target.x, target.y)
            if not res.found:
                say('No path for ' + agent.name)
                continue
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
    speed: float = 60.0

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
