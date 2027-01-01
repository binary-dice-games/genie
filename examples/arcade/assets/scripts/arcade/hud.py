"""What stands over the game: each player's hero, health, points and things, the torch, the keys of the party,
the title of a level, and its result."""
import math
import genie
from genie import Behaviour
import scripts.arcade.run as run

YELLOW, RED = [0.996, 0.906, 0.38, 1.0], [0.894, 0.231, 0.267, 1.0]
SOON = 30                           # seconds
WEAK = 25                           # health
PLACES = 9                          # for the things of a player: Icon11 to Icon19, Icon21 ...
FADE = 0.7                          # seconds the black behind the title takes to go


class Hud(Behaviour):
    def on_create(self):
        self.health = {}            # of each player, for the bars that blink
        self.curtain = 0.0          # seconds it still hangs
        self.subscribe('hero_health', self.on_health)
        self.subscribe('points_changed', lambda e: self.write_points(e['params']['player'], e['params']['points']))
        self.subscribe('hero_things', lambda e: self.draw_things(e['params']['player'], e['params']['things'].split()))
        self.subscribe('time_changed', self.on_time)
        self.subscribe('keys_changed', lambda e: self.write('Keys', str(e['params']['keys'])))
        self.subscribe('level_begins', self.on_begins)
        self.subscribe('level_result', self.on_result)

    def on_start(self):
        for player in range(1, 5):
            self.find('Bar' + str(player)).visible = player in run.players
            if player not in run.players:
                self.write('Player' + str(player), str(player) + ' JOIN')
                self.draw_things(player, [])

    def on_tick(self, dt):
        for player in self.health.keys():
            weak = 0 < self.health[player] < WEAK
            self.find('Bar' + str(player)).visible = not weak or genie.time.time % 0.5 > 0.15
        if self.curtain > 0:
            self.curtain = max(0.0, self.curtain - dt)
            left = min(1.0, self.curtain / FADE)
            self.find('Curtain').get_component('SpriteComponent').color = [0.0, 0.0, 0.0, left]
            self.find('Title').text.color = [1.0, 1.0, 1.0, left]
            if self.curtain == 0:
                self.find('Curtain').visible = self.find('Title').visible = False

    # ── The players ────────────────────────────────────────────────────────────────────────────

    def on_health(self, event):
        hero = event['params']
        player = str(hero['player'])
        self.health[hero['player']] = hero['health']
        self.write('Player' + player, player + ' ' + hero['kind'].upper() + ' ' + str(hero['health']))
        bar = self.find('Bar' + player)
        bar.visible = True
        bar.get_component('UiProgressBarComponent').value = float(hero['health'])
        if hero['player'] in run.players:
            self.write_points(hero['player'], run.players[hero['player']]['points'])

    def write_points(self, player, points):
        self.write('Points' + str(player), str(points))

    def draw_things(self, player, things):
        for place in range(PLACES):
            icon = self.find('Icon' + str(player) + str(place + 1))
            icon.visible = place < len(things)
            if icon.visible:
                icon.get_component('SpriteComponent').image = 'textures/things.atlas#' + things[place]

    # ── The party ────────────────────────────────────────────────────────────────────────────────

    def on_time(self, event):
        """How long the torch still burns; red when it will not be long."""
        left = event['params']['seconds']
        self.write('Time', clock(left))
        self.find('Time').text.color = RED if left < SOON else YELLOW

    def on_begins(self, event):
        self.curtain = event['params']['seconds'] + FADE
        self.write('Title', event['params']['title'])
        self.find('Curtain').visible = self.find('Title').visible = True

    def on_result(self, event):
        """What each has found, in this level and in all, and what the torch gains."""
        self.write('ResultText', event['params']['text'])
        place = 0
        for player in sorted(run.players.keys()):
            hero = run.players[player]
            place += 1
            row = str(place)
            self.write('ResultHero' + row, str(player) + ' ' + hero['kind'].upper())
            self.write('ResultHere' + row, '+' + str(hero['points'] - hero['before']))
            self.write('ResultAll' + row, str(hero['points']))
            self.find('ResultHero' + row).text.color = self.find('Player' + str(player)).text.color
        for row in range(place + 1, 5):
            for name in ('ResultHero', 'ResultHere', 'ResultAll'):
                self.write(name + str(row), '')
        more = event['params']['more']
        self.write('ResultTorch', clock(math.ceil(run.torch)) + ' + ' + clock(int(more)) if more > 0 else '')
        self.find('ResultTorchIcon').visible = more > 0
        self.find('Result').visible = True

    def find(self, name):
        return self.object.find_child(name)

    def write(self, name, text):
        self.find(name).text.text = text


def clock(seconds):
    return str(seconds // 60) + ':' + ('0' if seconds % 60 < 10 else '') + str(seconds % 60)
