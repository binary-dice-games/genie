"""Animation demo: every character and enemy animation. Tab: next action,
T: turn (directional characters), the sage loops its death animation once
and announces the end event."""
import genie
from genie import Behaviour
from scripts.common.demo import Buttons

DIRECTIONAL = {'hero': ['idle', 'walk', 'run', 'attack', 'cast', 'hurt'],
               'knight': ['idle', 'walk', 'attack', 'hurt'],
               'villager': ['idle', 'walk'], 'merchant': ['idle', 'walk'], 'sage': ['idle', 'walk']}
PLAIN = {'slime': ['idle', 'move', 'attack', 'hurt', 'death'], 'bat': ['fly', 'attack', 'hurt', 'death'],
         'plant': ['idle', 'attack', 'hurt', 'death'], 'wisp': ['idle', 'attack', 'death'],
         'golem': ['idle', 'walk', 'attack', 'hurt', 'death']}
DIRS = ['down', 'left', 'up', 'right']


class Gallery(Behaviour):
    def on_start(self):
        self.buttons = Buttons('Next', 'Toggle')
        self.step = 0
        self.dir = 0
        self.apply()

    def apply(self):
        for base, actions in DIRECTIONAL.items():
            o = genie.scene.find('Anim-' + base)
            if o:
                o.anim.animation = actions[self.step % len(actions)] + '-' + DIRS[self.dir]
                o.anim.loop = True
        for base, actions in PLAIN.items():
            o = genie.scene.find('Anim-' + base)
            if o:
                a = actions[self.step % len(actions)]
                o.anim.animation = a
                o.anim.loop = a != 'death'
                o.anim.iterations = 1
        status = genie.scene.find('Status')
        if status:
            status.text.text = 'Step ' + str(self.step + 1) + '   facing ' + DIRS[self.dir]

    def on_tick(self, dt):
        if self.buttons.pressed('Next'):
            self.step += 1
            self.apply()
        if self.buttons.pressed('Toggle'):
            self.dir = (self.dir + 1) % 4
            self.apply()


class EndAnnouncer(Behaviour):
    """On an enemy: shows its last finished animation (the end event)."""
    def on_animation_end(self, name):
        status = genie.scene.find('Event')
        if status:
            status.text.text = self.object.name + ': on_animation_end("' + str(name) + '")'
