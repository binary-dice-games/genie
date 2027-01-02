"""Hero selection: each device joins with its own Throw button, left and right choose, Throw again is ready.
When all who joined are ready, the run begins; or goes on, with the heroes it was saved with."""
import genie
from genie import Behaviour, Param
import scripts.arcade.data as data
import scripts.arcade.run as run
import scripts.arcade.sounds as sounds

KINDS = ['knight', 'mage', 'archer', 'barbarian']
MOST = {'speed': 6.0, 'strength': 3, 'armor': 3, 'magic': 3}       # a full bar
WHITE, GREEN = [1.0, 1.0, 1.0, 1.0], [0.388, 0.78, 0.302, 1.0]


class Heroes(Behaviour):
    wait: float = Param(1.0, 'Wait For Others', hint='Seconds from the last Ready until it begins')

    def on_create(self):
        self.kept = None            # the saved run that goes on
        self.chosen = {}            # player: {'kind': 0 to 3, 'ready': ..., 'held': ..., 'tilted': ...}
        self.choosing = False
        self.left = 0.0             # seconds until it begins
        self.subscribe('player_joined', self.on_joined)

    def begin(self, goes_on):
        """Said by the menu: for a new run, or to go on with the saved one."""
        for player in range(1, 5):
            genie.input.remove_player(player)
        self.kept = run.saved() if goes_on else None
        self.chosen = {}
        self.choosing = True
        genie.input.enable_action_map('Player')
        genie.input.allow_joining('Player/Throw', 4)
        genie.scene.find('HeroesText').text.text = 'LEVEL ' + str(self.kept['level']) if self.kept else 'CHOOSE YOUR HEROES'
        for player in range(1, 5):
            self.draw(player)

    def on_ui_panel_closed(self, event):
        if self.choosing:           # back to the title
            self.choosing = False
            genie.input.stop_joining()

    def saved_hero(self, player):
        return self.kept['heroes'].get(str(player), None) if self.kept else None

    def on_joined(self, event):
        if self.choosing:
            player = event['params']['player']
            hero = self.saved_hero(player)
            self.chosen[player] = {'kind': KINDS.index(hero['kind']) if hero else player - 1, 'ready': False,
                                   'held': True, 'tilted': False}
            sounds.play('ready')
            self.draw(player)

    def on_tick(self, dt):
        if not self.choosing or not self.chosen:
            return
        ready = True
        for player in self.chosen.keys():
            self.choose(player, self.chosen[player])
            ready = ready and self.chosen[player]['ready']
        self.left = self.left - dt if ready else self.wait
        if self.left <= 0:
            self.start_run()

    def choose(self, player, mine):
        throws = genie.input.action_pressed('Throw', player)
        x = genie.input.action_value2d('Move', player).x
        before = mine['kind'], mine['ready']
        if throws and not mine['held']:
            mine['ready'] = not mine['ready']
            sounds.play('ready' if mine['ready'] else 'hover')
        if abs(x) > 0.5 and not mine['tilted'] and not mine['ready'] and not self.saved_hero(player):
            mine['kind'] = (mine['kind'] + (1 if x > 0 else -1)) % len(KINDS)
            sounds.play('hover')
        mine['held'] = throws
        mine['tilted'] = abs(x) > 0.5
        if before != (mine['kind'], mine['ready']):
            self.draw(player)

    def draw(self, player):
        """The place of one player; an empty one says how to join."""
        place = genie.scene.find('Place' + str(player))
        mine = self.chosen.get(player, None)
        hero = self.saved_hero(player)
        place.find_child('Chosen').visible = mine is not None
        place.find_child('Number').text.color = data.COLORS[player]
        place.find_child('Number').text.text = 'PLAYER ' + str(player)
        hint = place.find_child('Hint').text
        hint.color = WHITE
        if not mine:
            hint.text = 'THROW TO\nJOIN' + ('\n\n' + hero['kind'].upper() if hero else '')
            return
        kind = KINDS[mine['kind']]
        place.find_child('Name').text.text = kind.upper()
        picture = place.find_child('Picture').anim
        picture.image = 'textures/' + kind + '.atlas#' + kind
        picture.animation = 'walk'
        picture.playing = True
        for name in MOST.keys():
            bar = place.find_child(name).get_component('UiProgressBarComponent')
            bar.value = data.HEROES[kind][name] / MOST[name]
        for name in ('Left', 'Right'):
            place.find_child(name).visible = not mine['ready'] and not hero
        hint.text = 'READY!' if mine['ready'] else 'THROW WHEN\nREADY'
        if mine['ready']:
            hint.color = GREEN

    def start_run(self):
        self.choosing = False
        genie.input.stop_joining()
        if self.kept:
            run.resume(self.kept)
        else:
            run.begin()
        for player in self.chosen.keys():
            run.join(player, KINDS[self.chosen[player]['kind']])
            hero = self.saved_hero(player)
            if hero:
                run.players[player] = hero
        scene = self.kept['scene'] if self.kept else run.FIRST
        run.save(scene)
        genie.scene.load(scene)
