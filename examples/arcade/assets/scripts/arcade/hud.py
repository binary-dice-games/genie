"""What stands over the game: each player's hero, health, points and things, the torch, the keys of the party,
and messages."""
import genie
from genie import Behaviour
import scripts.arcade.run as run

YELLOW, RED = [0.996, 0.906, 0.38, 1.0], [0.894, 0.231, 0.267, 1.0]
SOON = 30                           # seconds
PLACES = 9                          # for the things of a player: Icon11 to Icon19, Icon21 ...


class Hud(Behaviour):
    def on_create(self):
        self.subscribe('hero_health', self.on_health)
        self.subscribe('points_changed', lambda e: self.write_points(e['params']['player'], e['params']['points']))
        self.subscribe('hero_things', lambda e: self.draw_things(e['params']['player'], e['params']['things'].split()))
        self.subscribe('time_changed', self.on_time)
        self.subscribe('keys_changed', lambda e: self.write('Keys', str(e['params']['keys'])))
        self.subscribe('message', lambda e: self.write('Message', e['params']['text']))

    def on_start(self):
        for player in range(1, 5):
            if player not in run.players:
                self.write('Player' + str(player), str(player) + ' JOIN')
                self.draw_things(player, [])

    def on_health(self, event):
        hero = event['params']
        player = str(hero['player'])
        self.write('Player' + player, player + ' ' + hero['kind'].upper() + ' ' + str(hero['health']))

        if hero['player'] in run.players:
            self.write_points(hero['player'], run.players[hero['player']]['points'])

    def write_points(self, player, points):
        self.write('Points' + str(player), str(points))

    def draw_things(self, player, things):
        for place in range(PLACES):
            icon = self.object.find_child('Icon' + str(player) + str(place + 1))
            icon.visible = place < len(things)
            if icon.visible:
                icon.get_component('SpriteComponent').image = 'textures/things.atlas#' + things[place]

    def on_time(self, event):
        """How long the torch still burns; red when it will not be long."""
        left = event['params']['seconds']
        seconds = str(left % 60)
        self.write('Time', str(left // 60) + ':' + ('0' if left % 60 < 10 else '') + seconds)
        self.object.find_child('Time').text.color = RED if left < SOON else YELLOW

    def write(self, name, text):
        self.object.find_child(name).text.text = text
