"""Prefabs demo: instantiates linked prefab instances -- a slime every
2 s (up to 6) and coins on Space; T clears them."""
import random
import genie
from genie import Behaviour, Param, vec2
from scripts.common.demo import Buttons


class Spawner(Behaviour):
    period: float = Param(2.0, 'Period', hint='Seconds between spawns.', range=(0.1, 30))
    limit: int = Param(6, 'Limit', hint='Timed spawns wait while this many are alive.', range=(0, 50))

    def on_start(self):
        self.buttons = Buttons('Action', 'Toggle')
        self.timer = 0.5
        self.spawned = []

    def on_tick(self, dt):
        self.timer -= dt
        self.spawned = [o for o in self.spawned if o]
        if self.timer <= 0 and len(self.spawned) < self.limit:
            self.timer = self.period
            at = vec2(random.uniform(-200, 200), random.uniform(20, 140))
            self.spawned.append(genie.scene.instantiate('prefabs/slime.prefab', at=at))
        if self.buttons.pressed('Action'):
            for i in range(5):
                at = vec2(random.uniform(-220, 220), random.uniform(-40, 150))
                self.spawned.append(genie.scene.instantiate('prefabs/coin.prefab', at=at))
        if self.buttons.pressed('Toggle'):
            for o in self.spawned:
                if o:
                    genie.scene.destroy(o)
            self.spawned = []
        s = genie.scene.find('Status')
        if s:
            s.text.text = 'Live prefab instances: ' + str(len(self.spawned)) + '   (Space: coins, T: clear)'
