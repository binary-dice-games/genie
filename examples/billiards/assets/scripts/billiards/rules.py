"""The rules of 8-ball, as section 4 of docs/GDD.md has them. Plain Python without
genie. A Shot is what happened on the table; Game.judge() says what follows from it."""

SOLIDS = 'solids'           # 1 to 7
STRIPES = 'stripes'         # 9 to 15


def group_of(number):
    """The group of a ball; None for the cue ball and the 8."""
    if 1 <= number <= 7:
        return SOLIDS
    if 9 <= number <= 15:
        return STRIPES
    return None


class Shot:
    """What happened from the hit until all balls rest."""

    def __init__(self):
        self.first = None           # the ball the cue ball touched first
        self.cushioned = []         # balls that touched a cushion after that
        self.pocketed = []          # (ball, name of the pocket), in this order

    def hit(self, number):
        """The cue ball touched this one."""
        if self.first is None:
            self.first = number

    def cushion(self, number):
        """This ball touched a cushion."""
        if self.first is not None and number not in self.cushioned:
            self.cushioned.append(number)

    def pocket(self, number, name):
        self.pocketed.append((number, name))

    def fell(self, number):
        return number in [ball for ball, name in self.pocketed]


class Outcome:
    """What a shot led to."""

    def __init__(self):
        self.foul = None            # why, a key of FOULS in message.py
        self.again = False          # the same player shoots
        self.hand = None            # the cue ball in hand: 'anywhere' or 'head'
        self.rack = False           # set the balls again
        self.spot = False           # the 8 returns to the table
        self.group = None           # the group the player got with this shot
        self.winner = None          # 0 or 1 once the game is over
        self.reason = None          # why it is over, a key of REASONS in result.py


class Game:
    def __init__(self, breaker=0):
        self.phase = 'break'        # 'break', 'open', 'groups' or 'over'
        self.player = breaker       # who shoots, 0 or 1
        self.groups = [None, None]
        self.down = []              # numbers of the pocketed balls
        self.shots = 0
        self.winner = None

    def left(self, player):
        """The balls of a player's group which are still on the table."""
        group = self.groups[player]
        return [n for n in range(1, 16) if group and group_of(n) == group and n not in self.down]

    def on_the_eight(self):
        """Is the 8 what the player must pocket now?"""
        return self.phase == 'groups' and not self.left(self.player)

    def may_hit(self, number):
        """May the cue ball touch this ball first?"""
        if self.phase == 'break':
            return True
        if self.phase == 'open':
            return number != 8
        if self.on_the_eight():
            return number == 8
        return group_of(number) == self.groups[self.player]

    def judge(self, shot, called=None):
        """Applies the rules to a shot and returns its Outcome. `called` is the
        name of the pocket the player called for the 8."""
        out = Outcome()
        self.shots += 1
        if self.phase == 'break':
            self._judge_break(shot, out)
        else:
            self._judge_shot(shot, called, out)
        if out.winner is not None:
            self.phase, self.winner = 'over', out.winner
        elif not out.again:
            self.player = 1 - self.player
        return out

    def _judge_break(self, shot, out):
        numbered = [n for n in shot.cushioned if n != 0]
        fallen = [n for n, name in shot.pocketed if n != 0]
        if not fallen and len(numbered) < 4:
            out.foul, out.rack, out.hand = 'break', True, 'head'
            return                  # still 'break', for the other player
        self.phase = 'open'
        self.down += [n for n in fallen if n != 8]
        out.spot = 8 in fallen
        if shot.fell(0):
            out.foul, out.hand = 'scratch', 'head'
        else:
            out.again = bool(fallen)

    def _judge_shot(self, shot, called, out):
        on_eight, player = self.on_the_eight(), self.player
        fallen = [n for n, name in shot.pocketed if n != 0]
        if shot.fell(0):
            out.foul = 'scratch'
        elif shot.first is None:
            out.foul = 'nothing'
        elif not self.may_hit(shot.first):
            out.foul = 'wrong'
        elif not fallen and not shot.cushioned:
            out.foul = 'cushion'
        self.down += fallen
        if 8 in fallen:
            if not on_eight:
                out.winner, out.reason = 1 - player, 'early'
            elif out.foul:
                out.winner, out.reason = 1 - player, 'foul'
            elif (8, called) not in shot.pocketed:
                out.winner, out.reason = 1 - player, 'pocket'
            else:
                out.winner, out.reason = player, 'eight'
            return
        if out.foul:
            out.hand = 'anywhere'
            return
        if self.phase == 'open' and fallen:
            out.group = group_of(fallen[0])
            self.groups[player] = out.group
            self.groups[1 - player] = STRIPES if out.group == SOLIDS else SOLIDS
            self.phase = 'groups'
        for number in fallen:
            if group_of(number) == self.groups[player]:
                out.again = True

    def concede(self):
        """The player who shoots gives up."""
        out = Outcome()
        out.winner, out.reason = 1 - self.player, 'conceded'
        self.phase, self.winner = 'over', out.winner
        return out
