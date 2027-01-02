"""The run: what lasts longer than a level. Values of a module outlive a change of scene."""
import genie
import scripts.arcade.data as data

MENU = 'scenes/menu.scene'
FIRST = 'scenes/level_1.scene'      # where a new run begins
BACK = 50                           # health of a fallen hero in the next level

unhurt = False                      # set by a level that is only for trying
torch = data.TORCH['start']         # seconds until the torch of the party dies, and the run ends
level = 1                           # the one the party is in, or reached
music = ''                          # what plays now
ended = False                       # a run is over, and the menu shows the scores first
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
    global torch, level
    torch += more
    level += 1
    for hero in players.values():
        hero['before'] = hero['points']
        if hero['health'] <= 0:
            hero['health'] = BACK


def begin():
    """A new run, without players yet."""
    global torch, level
    torch = data.TORCH['start']
    level = 1
    players.clear()


def over():
    """A lost or won run cannot be continued."""
    global ended
    ended = True
    genie.storage.delete('run')
    genie.storage.save()


# ── A run that is continued later ────────────────────────────────────────────

def save(scene):
    """Keeps the run as it is before this level begins."""
    heroes = {}
    for player in players.keys():
        heroes[str(player)] = players[player]           # saved names are text
    genie.storage.set('run', {'scene': scene, 'level': level, 'torch': torch, 'heroes': heroes})
    genie.storage.save()


def saved():
    """The run to go on with, or None."""
    return genie.storage.get('run', None)


def resume(kept):
    """Goes on with a saved run; who plays its heroes is added with join()."""
    global torch, level
    begin()
    torch = kept['torch']
    level = kept['level']
