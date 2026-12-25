"""Worlds demo (docs/worlds.md): walking out of a scene enters the scene that
lies there on the world's map, at the matching place. Edges that lead nowhere
are closed by walls in the scenes."""
import genie
from genie import Behaviour, Param, vec2

# The hero's place on the world's map while a scene change is under way.
# Module variables outlive the scene being replaced.
_place = None


class Traveler(Behaviour):
    """On the hero. Every scene has its own coordinates; the world converts."""
    world: str = Param('worlds/demo.world', 'World',
                       hint='World file that places the scenes on one map.')

    def on_start(self):
        global _place
        self.map = genie.world(self.world)
        self.bounds = self.map.bounds(self.scene)
        self.target = None  # the scene being entered
        if _place is not None:
            here = self.map.to_scene(self.scene, _place)
            if self.inside(here):
                # Before the first physics step, which then owns the pose.
                self.object.pose.position = here
                camera = genie.scene.find('Main Camera')
                if camera:  # start on the hero; Follow keeps it in bounds
                    camera.pose.position = here
        _place = None

    def inside(self, p):
        left, top, right, bottom = self.bounds
        return left <= p.x and p.x < right and top <= p.y and p.y < bottom

    def on_tick(self, dt):
        global _place
        here = self.object.pose.position
        here = vec2(here.x, here.y)
        there = self.map.to_world(self.scene, here)
        self.show(here, there)
        if self.target:  # still walking while the next scene loads
            if self.map.scene_at(there) == self.target:
                _place = there
        elif not self.inside(here):
            self.target = self.map.scene_at(there)
            if self.target:
                _place = there
                genie.scene.load_async(self.target)  # then replaces this scene

    def show(self, here, there):
        label = genie.scene.find('Status')
        if label:
            label.text.text = ('here ' + str(int(here.x)) + ', ' + str(int(here.y)) +
                               '     world ' + str(int(there.x)) + ', ' + str(int(there.y)))
