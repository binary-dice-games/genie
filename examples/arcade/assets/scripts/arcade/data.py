"""The numbers of the game design document, section 5: one place to change them."""

# The colors of players 1 to 4: the ring under their hero and their line at the top.
COLORS = {1: [0.894, 0.231, 0.267, 1.0], 2: [0.0, 0.6, 0.859, 1.0], 3: [0.996, 0.906, 0.38, 1.0],
          4: [0.388, 0.78, 0.302, 1.0]}

# Speeds are cells a second. `air`: how many weapons may fly at once.
HEROES = {
    'knight':    {'weapon': 'sword',    'speed': 5.0, 'strength': 2, 'armor': 3, 'magic': 1, 'air': 2},
    'barbarian': {'weapon': 'axe',      'speed': 4.6, 'strength': 3, 'armor': 1, 'magic': 1, 'air': 2},
    'mage':      {'weapon': 'fireball', 'speed': 5.0, 'strength': 2, 'armor': 0, 'magic': 3, 'air': 2},
    'archer':    {'weapon': 'arrow',    'speed': 5.8, 'strength': 1, 'armor': 1, 'magic': 2, 'air': 3},
}

# `keeps`: a shooter stays so many cells away. `picture`: if it is another one's.
MONSTERS = {
    'rat':    {'health': 1,   'strength': 4,  'speed': 5.5, 'points': 10},
    'goblin': {'health': 2,   'strength': 6,  'speed': 3.5, 'points': 20},
    'orc':    {'health': 4,   'strength': 10, 'speed': 3.0, 'points': 40},
    'shaman': {'health': 3,   'strength': 8,  'speed': 2.5, 'points': 50, 'keeps': 6},
    'king':   {'health': 120, 'strength': 25, 'speed': 2.5, 'points': 2500, 'picture': 'orc'},
}

# A strain multiplies the numbers of its monster. Hue is in turns; `tint` is for the gray rat, which has no
# hue to turn, and for buildings, whose brown would turn to another color than the monsters.
# `building`: the health of a building that makes this strain.
STRAINS = {
    'young':  {'size': 0.75, 'hue': 0.0,   'saturation': 0.6, 'tint': [0.85, 0.85, 0.85, 1.0],
               'health': 0.5, 'strength': 0.5,  'speed': 1.2, 'points': 0.5, 'building': 10},
    'common': {'size': 1.0,  'hue': 0.0,   'saturation': 1.0, 'tint': [1.0, 1.0, 1.0, 1.0],
               'health': 1,   'strength': 1,    'speed': 1.0, 'points': 1,   'building': 10},
    'cave':   {'size': 1.25, 'hue': 0.25,  'saturation': 1.0, 'tint': [0.45, 0.7, 1.0, 1.0],
               'health': 2,   'strength': 1.25, 'speed': 1.0, 'points': 2,   'building': 20},
    'fire':   {'size': 1.25, 'hue': -0.28, 'saturation': 1.1, 'tint': [1.0, 0.55, 0.3, 1.0], 'glow': 0.35,
               'health': 2,   'strength': 2,    'speed': 1.1, 'points': 3,   'building': 20},
    'giant':  {'size': 2.0,  'hue': 0.45,  'saturation': 0.8, 'tint': [0.8, 0.5, 1.0, 1.0],
               'health': 6,   'strength': 2,    'speed': 0.7, 'points': 5,   'building': 30},
    'king':   {'size': 3.0,  'hue': -0.18, 'saturation': 1.1, 'tint': [1.0, 0.85, 0.35, 1.0],
               'health': 1,   'strength': 1,    'speed': 1.0, 'points': 1,   'building': 30},
}

MOST = 80                           # monsters in a level; buildings wait when there are more

# `points` is what the treasure is worth that a building of the weakest kind leaves.
# A building sends out `pack` monsters every so many seconds, while fewer than `limit` of its own live.
BUILDINGS = {
    'burrow':   {'makes': 'rat',    'pack': 3, 'every': 6.0, 'limit': 6, 'points': 100},
    'hut':      {'makes': 'goblin', 'pack': 1, 'every': 3.0, 'limit': 4, 'points': 100},
    'barracks': {'makes': 'orc',    'pack': 1, 'every': 3.0, 'limit': 4, 'points': 100},
    'shrine':   {'makes': 'shaman', 'pack': 1, 'every': 3.0, 'limit': 4, 'points': 100, 'light': True},
}


# The torch of the party, in seconds. Below `dims` its light and the view shrink, down to the part `least`.
TORCH = {'start': 120.0, 'dims': 60.0, 'least': 0.35, 'spare': 20.0}

FOOD = 25                           # health from a piece of food
POTIONS = 3                         # blue ones a hero can carry
POTION = 5                          # its damage, times the magic of who uses it
# Powers a hero keeps until he falls: so many of each at most, and the number one more of them adds to.
POWERS = {'whetstone': {'most': 3, 'strength': 1}, 'shield': {'most': 3, 'armor': 1},
          'quiver': {'most': 3, 'air': 1}, 'boots': {'most': 3, 'speed': 0.1}}      # boots: of his own speed
STAR = 8.0                          # seconds nothing hurts him
LANTERN = 1.5                       # times as far reaches his light, for this level
SPIKES = {'strength': 10, 'every': 2.0}     # seconds in, and seconds out
DROPS_FOOD = 0.07                   # of all monsters, so many drop some
GOES = 15.0                         # seconds until what a monster dropped is gone


def hero(kind, powers):
    """The numbers of a hero with the powers he has found."""
    numbers = HEROES[kind].copy()
    for power, count in powers.items():
        by = POWERS[power]
        numbers['strength'] += count * by.get('strength', 0)
        numbers['armor'] += count * by.get('armor', 0)
        numbers['air'] += count * by.get('air', 0)
        numbers['speed'] *= 1 + count * by.get('speed', 0)
    return numbers


def monster(kind, strain):
    """The numbers of a monster of a strain."""
    one, by = MONSTERS[kind], STRAINS[strain]
    return {'health': max(1, int(one['health'] * by['health'] + 0.5)),
            'strength': max(1, int(one['strength'] * by['strength'] + 0.5)),
            'speed': one['speed'] * by['speed'], 'points': int(one['points'] * by['points']),
            'keeps': one.get('keeps', 0), 'picture': one.get('picture', kind)}


def dye(sprite, strain, tint):
    """Gives a sprite with the shader strain.shader the color of a strain, by a tint or by turning its hue."""
    by = STRAINS[strain]
    if tint:
        sprite.color = by['tint']
    else:
        sprite.shader_params.hue = [by['hue']]
        sprite.shader_params.saturation = [by['saturation']]
    sprite.emissive = by.get('glow', 0.0)
