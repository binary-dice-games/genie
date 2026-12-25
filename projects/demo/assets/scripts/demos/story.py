"""Scripting demo: a villager patrols waypoints (a generator coroutine),
the sage runs a dialog when the hero comes close and presses E (a
coroutine waiting on input), and a visit counter persists in genie.storage."""
import genie
from genie import Behaviour, Param, vec2
from scripts.common.demo import Buttons


class Patrol(Behaviour):
    speed: float = Param(40.0, 'Walk Speed', hint='World units per second.', range=(0, 500))

    def on_start(self):
        p = self.object.pose.position.xy
        self.points = [p, p + vec2(140, 0), p + vec2(140, 90), p + vec2(0, 90)]
        self.start(self.walk())

    def walk(self):
        i = 0
        while True:
            target = self.points[(i + 1) % len(self.points)]
            yield self.move_to(target)
            self.object.anim.animation = 'idle-down'
            yield genie.wait_seconds(1.0)
            i += 1

    def move_to(self, target):
        while True:
            p = self.object.pose.position.xy
            d = target - p
            dist = (d.x * d.x + d.y * d.y) ** 0.5
            if dist < 1.0:
                return
            if abs(d.x) > abs(d.y):
                self.object.anim.animation = 'walk-right' if d.x > 0 else 'walk-left'
            else:
                self.object.anim.animation = 'walk-down' if d.y > 0 else 'walk-up'
            step = min(dist, self.speed * genie.time.dt)
            self.object.pose.position = p + d * (step / dist)
            yield genie.next_frame()


LINES = ['Welcome, traveller. I am the sage of this demo.',
         'Everything you see is a scene file and a few Python scripts.',
         'This conversation is a coroutine: it waits for your E, line by line.',
         'Come back any time; I count your visits in save data.']


class Sage(Behaviour):
    def on_start(self):
        self.buttons = Buttons('Interact')
        self.talking = False
        visits = genie.storage.get('sage_visits', 0)
        show('Visits', 'Visits to the sage (saved): ' + str(visits))

    def on_tick(self, dt):
        hero = genie.scene.find('Hero')
        if not hero or self.talking:
            return
        d = hero.pose.position - self.object.pose.position
        near = d.x * d.x + d.y * d.y < 70 * 70
        show('Prompt', 'Press E to talk' if near else '')
        if near and self.buttons.pressed('Interact'):
            self.start(self.talk())

    def talk(self):
        self.talking = True
        self.object.anim.animation = 'talk'
        box = genie.scene.find('Dialog')
        for line in LINES:
            show('DialogText', line)
            if box:
                box.pose.scale = genie.vec2(1.0, 1.0)  # shown
            yield genie.wait_frames(2)
            yield genie.wait_until(lambda: self.buttons.pressed('Interact'))
        show('DialogText', '')
        if box:
            box.pose.scale = genie.vec2(0.0, 0.0)  # hidden
        visits = genie.storage.get('sage_visits', 0) + 1
        genie.storage.set('sage_visits', visits)
        genie.storage.save()
        show('Visits', 'Visits to the sage (saved): ' + str(visits))
        self.object.anim.animation = 'idle-down'
        self.talking = False


def show(name, text):
    t = genie.scene.find(name)
    if t:
        t.text.text = text
