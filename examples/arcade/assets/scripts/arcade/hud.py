"""What stands over the game: each player's hero and health, the keys of the party, and messages."""
import genie
from genie import Behaviour
import scripts.arcade.run as run


class Hud(Behaviour):
    def on_create(self):
        self.subscribe('hero_health', self.on_health)
        self.subscribe('keys_changed', lambda e: self.write('Keys', str(e['params']['keys'])))
        self.subscribe('message', lambda e: self.write('Message', e['params']['text']))

    def on_start(self):
        for player in range(1, 5):
            if player not in run.players:
                self.write('Player' + str(player), str(player) + ' JOIN')

    def on_health(self, event):
        hero = event['params']
        player = str(hero['player'])
        self.write('Player' + player, player + ' ' + hero['kind'].upper() + ' ' + str(hero['health']))

    def write(self, name, text):
        self.object.find_child(name).text.text = text
