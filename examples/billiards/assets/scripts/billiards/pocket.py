"""A pocket: takes the balls that come over it, and shows that it was called for the 8."""
import genie
from genie import Behaviour
import scripts.billiards.table as table


class Pocket(Behaviour):
    def on_start(self):
        self.mark = genie.scene.find('Called ' + self.object.name).get_component('SpriteComponent')
        self.shown = None

    def on_enter(self, other):
        ball = table.ball_of(other)
        if ball is None or ball.gone or ball.place().y > 100:
            return
        ball.drop(table.POCKETS[self.object.name])
        if table.shot:
            table.shot.pocket(ball.number, self.object.name)
        genie.publish('ball_pocketed', ball=ball.number, pocket=self.object.name)

    def on_tick(self, dt):
        """A bright ring on the called pocket; faint ones on all while one must be called."""
        alpha = 0.0
        if table.called == self.object.name:
            alpha = 1.0
        elif table.state == 'aiming' and table.called is None and table.game.on_the_eight():
            alpha = 0.35
        if alpha != self.shown:
            self.shown = alpha
            self.mark.color = [1.0, 1.0, 1.0, alpha]
