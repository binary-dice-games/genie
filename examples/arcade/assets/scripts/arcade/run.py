"""The run: what lasts longer than a level. Values of a module outlive a change of scene."""
import scripts.arcade.data as data

FIRST = 'scenes/level_1.scene'      # where a new run begins
BACK = 50                           # health of a fallen hero in the next level

unhurt = False                      # set by a level that is only for trying
torch = data.TORCH['start']         # seconds until the torch of the party dies, and the run ends
players = {}                        # number: {'kind': ..., 'health': ..., 'points': ..., 'potions': ..., 'powers': ...}


def join(player, kind):
    players[player] = {'kind': kind}
    fresh(players[player])


def fresh(hero):
    """What a hero begins a run with."""
    hero['health'] = 100
    hero['points'] = 0
    hero['before'] = 0              # the points when the level began
    hero['potions'] = 0             # blue ones, to use later
    hero['powers'] = {}             # how many of each of data.POWERS


def light():
    """How much is left of light and view: 1 for most of the time, less in the last minute, 0 when the torch is dead."""
    if torch <= 0:
        return 0.0
    least = data.TORCH['least']
    return min(1.0, least + (1 - least) * torch / data.TORCH['dims'])


def next_level(more):
    """The torch burns so many seconds longer, and who has fallen is back."""
    global torch
    torch += more
    for hero in players.values():
        hero['before'] = hero['points']
        if hero['health'] <= 0:
            hero['health'] = BACK


def again():
    """A new run with the same players."""
    global torch
    torch = data.TORCH['start']
    for hero in players.values():
        fresh(hero)
