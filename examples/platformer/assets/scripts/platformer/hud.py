"""Coins, stars and lives at the top of the picture."""
import genie
from genie import Behaviour


class Hud(Behaviour):
    def on_create(self):
        self.subscribe('level_started', self.on_level_started)
        self.subscribe('coins_changed', lambda e: self.write('CoinCount', e['params']['coins']))
        self.subscribe('lives_changed', lambda e: self.write('LifeCount', e['params']['lives']))
        self.subscribe('star_found', lambda e: self.show_stars(e['params']['stars']))

    def on_level_started(self, event):
        self.write('CoinCount', 0)
        self.write('LifeCount', event['params']['lives'])
        self.show_stars(0)

    def write(self, name, number):
        genie.scene.find(name).text.text = str(number)

    def show_stars(self, count):
        for i in range(1, 4):
            star = genie.scene.find('HudStar' + str(i)).get_component('SpriteComponent')
            star.color = [1.0, 0.8, 0.2, 1.0] if i <= count else [0.1, 0.1, 0.2, 0.6]
