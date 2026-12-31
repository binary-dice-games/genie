"""What the player reached, kept between sessions. Import it; it is no component.

    import scripts.platformer.progress as progress
"""
import genie

LEVELS = 9
STARS = 3


def scene_of(number):
    return 'scenes/level_' + str(number) + '.scene'


def result(number):
    """The best result of a level: {'done': bool, 'stars': int, 'coins': int}."""
    return genie.storage.get('levels', {}).get(str(number), {'done': False, 'stars': 0, 'coins': 0})


def keep(number, stars, coins):
    """Remember a finished level: the best of each number counts."""
    best = result(number)
    levels = genie.storage.get('levels', {})
    levels[str(number)] = {'done': True, 'stars': max(stars, best['stars']), 'coins': max(coins, best['coins'])}
    genie.storage.set('levels', levels)
    genie.storage.save()
