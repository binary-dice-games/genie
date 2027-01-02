"""A gate of iron bars: light and sight go through, nobody else does, until its lever is pulled."""
import genie
from genie import Behaviour

STAGES = 4                          # pictures, from closed to open


class Gate(Behaviour):
    def on_create(self):
        self.opening = False
        self.subscribe('lever_pulled', self.on_lever)

    def on_start(self):
        """From the front a gate is one picture. From the side it is single bars, which follow the wall in perspective."""
        front = self.object.get_component('SpriteComponent')
        self.pictures = [(front, 'gate')] if front else [
            (self.object.find_child('Bar' + str(i)).get_component('SpriteComponent'), 'gate-bar') for i in range(1, 6)]

    def on_lever(self, event):
        if event['params']['gate'] == self.object.name and not self.opening:
            self.opening = True
            self.start(self.sink())

    def sink(self):
        genie.publish('gate_opened')
        self.object.audio.play()
        for stage in range(2, STAGES + 1):
            yield genie.wait_seconds(0.15)
            for picture, image in self.pictures:
                picture.image = 'textures/things.atlas#' + image + '-' + str(stage)
        self.object.rigidbody.collides_with = 'None'
        self.object.get_component('NavBlockingComponent').blocking = False
