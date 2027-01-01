"""The run: what lasts longer than a level. Values of a module outlive a change of scene."""

FIRST = 'scenes/party.scene'        # where a new run begins
BACK = 50                           # health of a fallen hero in the next level

unhurt = False                      # set by a level that is only for trying
players = {}                        # number: {'kind': ..., 'health': ...}


def join(player, kind):
    players[player] = {'kind': kind, 'health': 100}


def next_level():
    """Who has fallen is back."""
    for hero in players.values():
        if hero['health'] <= 0:
            hero['health'] = BACK


def again():
    """A new run with the same players."""
    for hero in players.values():
        hero['health'] = 100
