"""Lighting demo controller: flickering torches, pulsing crystals, a
day/night toggle (T) and per-group light switches (Tab)."""
import math
import random
import genie
from genie import Behaviour
from scripts.common.demo import Buttons

GROUPS = ['torch', 'crystal', 'fire', 'moon']


class Lights(Behaviour):
    def on_start(self):
        # Material shaders are resolved by name: load the one the shaded
        # statue's material uses.
        genie.assets.load('shaders/demo_tint.shader.json', 'ShaderAsset')
        self.buttons = Buttons('Toggle', 'Next')
        self.day = False
        self.group = 0
        self.lit = {g: True for g in GROUPS}
        self.base = {}
        for o in genie.scene.find_by_tag('light'):
            self.base[o.name] = o.light.intensity
        self.apply()

    def apply(self):
        amb = genie.scene.find('Ambient')
        if amb:
            amb.light.intensity = 0.85 if self.day else 0.18
            amb.light.color = [1.0, 0.97, 0.9] if self.day else [0.35, 0.42, 0.75]
        sun = genie.scene.find('Moon')
        if sun:
            sun.light.color = [1.0, 0.92, 0.75] if self.day else [0.55, 0.65, 1.0]
            sun.light.intensity = (0.7 if self.day else 0.35) if self.lit['moon'] else 0.0
        info = genie.scene.find('Status')
        if info:
            on = [g for g in GROUPS if self.lit[g]]
            info.text.text = ('Day' if self.day else 'Night') + '   lights on: ' + ', '.join(on) + \
                '   (Tab: switch ' + GROUPS[self.group] + ')'

    def on_tick(self, dt):
        if self.buttons.pressed('Toggle'):
            self.day = not self.day
            self.apply()
        if self.buttons.pressed('Next'):
            g = GROUPS[self.group]
            self.lit[g] = not self.lit[g]
            self.group = (self.group + 1) % len(GROUPS)
            self.apply()
        t = genie.time.time
        for o in genie.scene.find_by_tag('light'):
            group = 'fire' if 'Fire' in o.name else ('crystal' if 'Crystal' in o.name else 'torch')
            base = self.base.get(o.name, 1.0)
            if not self.lit[group]:
                o.light.intensity = 0.0
            elif group == 'crystal':
                o.light.intensity = base * (0.7 + 0.3 * math.sin(t * 2.0 + len(o.name)))
            else:
                o.light.intensity = base * (0.85 + 0.15 * random.random())
