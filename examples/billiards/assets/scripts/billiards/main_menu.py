"""The main menu, and the large balls that roll over the cloth behind it."""
import math
import random
import genie
from genie import Behaviour, vec2
import scripts.billiards.table as table

BALLS = 5
EDGE = (112.0, 72.0)            # out of the picture, also for the largest ball


class MainMenu(Behaviour):
    def on_start(self):
        self.subscribe('clicked_StartGame', self.on_start_game)
        self.subscribe('clicked_OpenSettings', lambda e: self.open('SettingsPanel'))
        self.subscribe('clicked_Credits', lambda e: self.open('CreditsPanel'))
        self.subscribe('clicked_CreditsBack', lambda e: genie.ui.back())
        self.subscribe('clicked_Quit', lambda e: genie.app.quit())
        self.balls = []             # [object, x, y, speed x, speed y]
        numbers = [n for n in range(1, 16)]
        random.shuffle(numbers)
        for i in range(BALLS):
            ball = genie.scene.instantiate('prefabs/big_ball.prefab', at=vec2(0, 300), layer='Balls')
            genie.send(ball, 'wear', numbers[i])
            shadow = genie.scene.instantiate('prefabs/shadow.prefab', at=vec2(0, 300), layer='Shadows')
            shadow.pose.set_scale(8.0, 8.0)
            ball.pose.set_scale(8.0, 8.0)       # 32 units wide
            way = random.uniform(0, 2 * math.pi)
            speed = random.uniform(7, 13)
            # Each on its own lane at the beginning, so that they rarely meet.
            self.balls.append([ball, shadow, -80.0 + 40.0 * i, random.uniform(-40, 40), math.cos(way) * speed, math.sin(way) * speed])

    def open(self, name):
        genie.ui.open(genie.scene.find(name))

    def on_start_game(self, event):
        table.wins[0] = table.wins[1] = 0
        genie.scene.load('scenes/game.scene')

    def on_tick(self, dt):
        for ball in self.balls:
            for axis in (0, 1):
                ball[2 + axis] += ball[4 + axis] * dt
                if abs(ball[2 + axis]) > EDGE[axis]:        # comes back
                    ball[4 + axis] = -abs(ball[4 + axis]) if ball[2 + axis] > 0 else abs(ball[4 + axis])
        self.keep_apart()
        for ball in self.balls:
            ball[0].pose.set_position(ball[2], ball[3])
            ball[1].pose.set_position(ball[2] + 5.0, ball[3] + 6.5)

    def keep_apart(self):
        """Two balls that touch exchange their speeds along the line between them."""
        for i in range(BALLS):
            for j in range(i):
                a, b = self.balls[i], self.balls[j]
                x, y = a[2] - b[2], a[3] - b[3]
                away = math.sqrt(x * x + y * y)
                if 0 < away < 32.0:
                    x, y = x / away, y / away
                    closing = (b[4] - a[4]) * x + (b[5] - a[5]) * y
                    if closing > 0:
                        a[4], a[5] = a[4] + closing * x, a[5] + closing * y
                        b[4], b[5] = b[4] - closing * x, b[5] - closing * y
