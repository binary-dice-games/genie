"""The health of each player, at the top."""
import genie
from genie import Behaviour


class Hud(Behaviour):
    def on_create(self):
        self.subscribe('hero_health', self.on_health)
        self.subscribe('player_left', lambda e: self.write(e['params']['player'], ''))

    def on_health(self, event):
        hero = event['params']
        self.write(hero['player'], str(hero['player']) + ' ' + hero['kind'].upper() + ' ' + str(hero['health']))

    def write(self, player, text):
        self.object.find_child('Player' + str(player)).text.text = text
