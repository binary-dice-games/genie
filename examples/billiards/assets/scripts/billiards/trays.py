"""The balls of each player, beside the names: bright on the table, dark when pocketed.
Also the names (gold: it is their turn) and the games each has won."""
import genie
from genie import Behaviour, vec2
import scripts.billiards.table as table
from scripts.billiards.rules import group_of

GOLD = [0.96, 0.84, 0.54, 1.0]
GREY = [0.58, 0.64, 0.70, 1.0]
PLACE = (-39.4, 7.0, 4.7)       # x of the first ball of each player, and the way to the next
ROW = -54.3
DARK = 0.75


class Trays(Behaviour):
    def on_start(self):
        self.balls = []             # [player][place]
        for player in (0, 1):
            self.balls.append([self.make('Tray %d %d' % (player + 1, i + 1), 1) for i in range(7)])
        self.eight = self.make('Tray 8', 8)
        self.put(self.eight, 0.0, True)
        for event in ('new_game', 'turn_changed', 'groups_decided', 'ball_pocketed', 'game_over'):
            self.subscribe(event, lambda e: self.refresh())
        self.refresh()

    def make(self, name, number):
        ball = genie.scene.instantiate('prefabs/big_ball.prefab', at=vec2(0, 300), layer='Tools')
        ball.name = name
        genie.send(ball, 'show', number)
        return ball

    def put(self, ball, x, shown):
        ball.pose.set_position(x, ROW if shown else 300.0)

    def dim(self, ball, down):
        ball.get_component('SpriteComponent').shader_params.dim = [DARK if down else 0.0]

    def refresh(self):
        game = table.game
        # What lies in a pocket now is only in game.down after the shot.
        down = [n for n, ball in table.balls.items() if ball.gone]
        for player in (0, 1):
            group = game.groups[player]
            numbers = [n for n in range(1, 16) if group and group_of(n) == group]
            for i in range(7):
                ball = self.balls[player][i]
                self.put(ball, PLACE[player] + i * PLACE[2], bool(numbers))
                if numbers:
                    genie.send(ball, 'show', numbers[i])
                    self.dim(ball, numbers[i] in down)
            shoots = game.player == player and table.state != 'over'
            name = genie.scene.find('Name' + str(player + 1)).text
            name.color = GOLD if shoots or game.winner == player else GREY
            genie.scene.find('Wins' + str(player + 1)).text.text = str(table.wins[player])
        genie.send(self.eight, 'show', 8)
        self.dim(self.eight, 8 in down)
