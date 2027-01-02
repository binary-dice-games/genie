"""Paints a level from its plan into a new scene, through the running editor.

    genie --project=examples/arcade --mcp_port=8765        in one window
    python3 paint_level.py dark_room                       in another

The plan is art/levels/<name>.txt: one character a cell, seen from above, north up. The scene
assets/scenes/<name>.scene is made anew each time: what was changed in it by hand is LOST. So
paint once, then go on in the editor.

    #  wall                     P  platform, one floor up     @  where the heroes start
    H  wall, two floors high    > <  ramp up to the east or west, two cells for a floor
    W  wall, three floors high  Q  platform, two floors up   } {  ramp from the first to the second of them
    o  column                   T  burning torch, on the wall north of it     t  cold torch
    .  floor                    r g k s  rat, goblin, orc, shaman; R G K S the same, but only a hit wakes them
    1 2 3 4  burrow, hut, barracks, shrine: the upper left of its 2 x 2 cells, with its door to the south
    %  the stairs down: 3 x 2 cells, a shaft without a floor; one walks in from the west
    - =  locked door in a wall from west to east, one cell or two     Y  key
    | $  locked door in a wall from north to south, one cell or two
    +    gate in a wall from west to east, two cells      !  from north to south
    l    lever       ^  spikes       *  something to pick up
    x u  crate, pot                  c C  chest of wood, of iron, which open to the south

    Below the plan, a line `12,5 word` says more about a cell, counted from 0 in the upper left:
    the strain of a monster or building (`k` with the strain king is the King), what lies there or is in a
    crate or chest (a picture of things.atlas such as food, or `treasure:200` with its points), or the name of the
    gate a lever opens. Without one, the first lever opens the first gate, and so on.
    What is up on a platform is always a word: what lies there, `torch`, a monster or a building with its strain
    such as `shaman:cave` or `shrine:common`.

LEVELS has what is special about a level, such as the scene its stairs lead to.
"""
import json
import os
import sys
import urllib.request

CELL = 16
HERE = os.path.dirname(os.path.abspath(__file__))
URL = 'http://127.0.0.1:%s/mcp' % os.environ.get('GENIE_MCP_PORT', '8765')
WEB = urllib.request.build_opener(urllib.request.ProxyHandler({}))
MONSTERS = {'r': 'rat', 'g': 'goblin', 'k': 'orc', 's': 'shaman'}
CONTENTS = 'xucC*'                  # these hold something, or are it
DOORS = {'-': 'door', '=': 'door_wide', '|': 'door_side', '$': 'door_wide_side'}
HORDE = ['horde']                   # levels to see many monsters: the buildings are busy
LEVELS = {                          # parameters of level.py; levels to try something have no end
    'level_1': {'title': '1 - THE CELLAR', 'next': 'scenes/level_2.scene', 'more': 60.0},
    'level_2': {'title': '2 - GOBLIN MARKET', 'next': 'scenes/level_3.scene', 'more': 75.0},
    'level_3': {'title': '3 - THE BALCONY', 'next': 'scenes/level_4.scene', 'more': 90.0},
    'level_4': {'title': '4 - BARRACKS', 'next': 'scenes/level_5.scene', 'more': 90.0},
    'level_5': {'title': '5 - THE DARK HALL', 'next': 'scenes/level_6.scene', 'more': 105.0},
    'level_6': {'title': '6 - SHRINE', 'next': 'scenes/level_7.scene', 'more': 105.0},
    'level_7': {'title': '7 - THE WELL', 'next': 'scenes/level_8.scene', 'more': 120.0},
    'level_8': {'title': '8 - MAZE OF GATES', 'next': 'scenes/level_9.scene', 'more': 120.0},
    'level_9': {'title': "9 - THE KING'S FLOOR", 'next': '', 'more': 0.0},
    'party': {'next': 'scenes/below.scene'},
    'torch': {'starts': 45.0},
    'dark_room': {'burns': False}, 'fight': {'burns': False}, 'strains': {'burns': False},
    'traps': {'burns': False},
    'horde': {'burns': False, 'unhurt': True},
}
BUILDINGS = {'1': 'burrow', '2': 'hut', '3': 'barracks', '4': 'shrine'}
# The color of the stone, the torches and the music: (levels), color, prefab, music.
LOOKS = [(('level_4', 'level_5', 'level_6'), [0.72, 1.0, 0.72, 1.0], 'torch', 'halls'),
         (('level_7', 'level_8', 'level_9'), [1.0, 0.72, 1.0, 1.0], 'torch_blue', 'depths')]


def call(tool, **arguments):
    """One tool of the editor (docs/mcp.md)."""
    body = json.dumps({'jsonrpc': '2.0', 'id': 1, 'method': 'tools/call',
                       'params': {'name': tool, 'arguments': arguments}}).encode()
    request = urllib.request.Request(URL, body, {'Content-Type': 'application/json'})
    with WEB.open(request, timeout=60) as answer:
        result = json.load(answer)['result']
    text = next(part['text'] for part in result['content'] if part['type'] == 'text')
    if result.get('isError'):
        sys.exit(tool + ': ' + text)
    return json.loads(text)


class Plan:
    def __init__(self, name):
        self.name = name
        with open(os.path.join(HERE, '..', 'art', 'levels', name + '.txt')) as f:
            lines = f.read().splitlines()
        self.rows = [line for line in lines if line and ',' not in line]
        self.words = {}
        for line in lines:
            if ',' in line:
                cell, word = line.split()
                self.words[tuple(int(n) for n in cell.split(','))] = word
        for x, y in self.words:
            if self.at(x, y) not in 'rgksRGKS1234lPQ' + CONTENTS:
                sys.exit('nothing at %d,%d that needs a word' % (x, y))
        for x, y in self.cells('*'):
            if (x, y) not in self.words:
                sys.exit('what lies at %d,%d?' % (x, y))
        self.width, self.height = len(self.rows[0]), len(self.rows)
        uneven = [i + 1 for i, row in enumerate(self.rows) if len(row) != self.width]
        if uneven:
            sys.exit('rows of another length: %s' % uneven)

    def look(self):
        """The color of its stone, its torches and its music."""
        for names, color, torch, music in LOOKS:
            if self.name in names:
                return color, torch, music
        return [1.0, 1.0, 1.0, 1.0], 'torch', 'cellars'

    def cells(self, kinds):
        return [[x, y] for y, row in enumerate(self.rows) for x, kind in enumerate(row) if kind in kinds]

    def at(self, x, y):
        return self.rows[y][x]


# ── The map ──────────────────────────────────────────────────────────────────

def some(cells, every, of=(7, 13)):
    """A few of the cells, always the same ones and not in lines."""
    return [c for c in cells if (c[0] * of[0] + c[1] * of[1]) % every == 0]


def paint_map(plan, tilemap):
    def faces(where, tile, cells, **more):
        if cells:
            call('paint_block_faces', object=tilemap, faces=[where], tile=tile, cells=cells, **more)

    def blocks(shape, cells, **more):
        if cells:
            call('paint_blocks', object=tilemap, shape=shape, color=0, cells=cells, collision='solid', **more)

    monsters = ''.join(MONSTERS)
    floor = plan.cells('.oPTt@<>Y+!l^' + CONTENTS + ''.join(DOORS) + monsters.upper() + monsters + ''.join(BUILDINGS))
    for tile, cells in (('kit@2,2', floor), ('kit@3,2', some(floor, 7)), ('kit@2,3', some(floor, 11, (5, 3))),
                        ('kit@3,3', some(floor, 23, (3, 7)))):
        call('paint_tiles', object=tilemap, tile=tile, cells=cells)

    low, high, highest, columns, platform, upper = (plan.cells(kind) for kind in '#HWoPQ')
    blocks('cube', low)
    blocks('cube', high, height=2)
    blocks('cube', highest, height=3)
    blocks('cube', platform + plan.cells('{}'))
    blocks('cube', upper, height=2)
    blocks('cylinder', columns)
    for cells, levels in ((low, 1), (high, 2), (highest, 3)):
        faces('sides', 'own@2,0', cells, level=0, height=levels)
        faces('sides', 'own@3,0', some(cells, 9), level=0, height=levels)
        faces('sides', 'own@4,0', some(cells, 13, (5, 3)), level=0, height=levels)
        faces('top', 'own@0,0', cells, level=0, height=levels)
        faces('top', 'own@1,0', some(cells, 7, (5, 3)), level=0, height=levels)
    faces('sides', 'own@6,0', columns)
    faces('top', 'own@5,0', columns)
    faces('sides', 'own@2,1', plan.cells('{}'))
    for cells, levels in ((platform, 1), (upper, 2)):
        faces('sides', 'own@2,1', cells, level=0, height=levels)
        faces('sides', 'own@3,1', some(cells, 3), level=0, height=levels)
        faces('top', 'own@0,1', cells, level=0, height=levels)
        faces('top', 'own@1,1', some(cells, 5), level=0, height=levels)

    # A ramp is two wedges: the low one where its walkers come from, the high one before the edge.
    for kind, ahead, turns, level in (('>', 1, 1, 0), ('<', -1, 3, 0), ('}', 1, 1, 1), ('{', -1, 3, 1)):
        ramp = plan.cells(kind)
        blocks('wedge_low', [[x, y] for x, y in ramp if plan.at(x + ahead, y) == kind], turns=turns,
               level=level)
        blocks('wedge_high', [[x, y] for x, y in ramp if plan.at(x + ahead, y) != kind], turns=turns,
               level=level)
        faces('sides', 'own@2,1', ramp, level=level, height=1)
        faces('top', 'own@4,1', ramp, level=level, height=1)

    # The stairs down are a hole in the ground: each column of cells has its steps one floor lower.
    shaft = plan.cells('%')
    if shaft:
        west, north = min(shaft)
        around = [[x, y] for x in range(west, west + 4) for y in range(north - 1, north + 3) if [x, y] not in shaft]
        for down in (1, 2, 3):
            steps = [[west + down - 1, north], [west + down - 1, north + 1]]
            blocks('stairs', steps, level=-down, turns=3)
            blocks('cube', around, level=-down)
            faces('sides', 'own@2,1', steps, level=-down, height=1)
            faces('top', 'own@%d,2' % (down - 1), steps, level=-down, height=1)
            faces('sides', 'own@2,0', around, level=-down, height=1)
        faces('top', 'own@1,1', around, level=-1, height=1)


# ── What stands in it ────────────────────────────────────────────────────────

def make(name, x, y, *components, info=None):
    more = {'info': {'description': info}} if info else {}
    made = call('create_object', name=name, layer='World', transform={'position': [x, y]},
                components=[{'class': kind, 'fields': fields} for kind, fields in components], **more)
    return made.get('id') or made['object']['id']


def script(path, name, **params):
    return 'ScriptComponent', {'slots': [{'script': 'scripts/arcade/' + path, 'class_name': name,
                                          'enabled': True, 'params': params}]}


def place(prefab, name, x, y, z=0):
    made = call('instantiate_prefab', prefab='prefabs/%s.prefab' % prefab, name=name, layer='World', position=[x, y])
    if z:
        adjust(made, 'PoseComponent', {'position': [x, y, z]})
    return made


def adjust(made, component, fields):
    call('set_fields', object=made.get('id') or made['object']['id'], component=component, fields=fields)


def middles(plan, kind):
    """The middle of each thing that takes two cells side by side, or of one cell."""
    cells = plan.cells(kind)
    return [((x + (1 + ([x + 1, y] in cells)) / 2) * CELL, (y + (1 + ([x, y + 1] in cells)) / 2) * CELL)
            for x, y in cells if [x - 1, y] not in cells and [x, y - 1] not in cells]


def furnish_more(plan):
    """What breaks, opens, stings, or lies around."""
    for kind, prefab in (('x', 'crate'), ('u', 'crate'), ('c', 'chest'), ('C', 'chest'), ('*', 'pickup')):
        for x, y in plan.cells(kind):
            holds, _, points = plan.words.get((x, y), '').partition(':')
            name = {'x': 'Crate', 'u': 'Pot', '*': holds}.get(kind, 'Chest')
            made = place(prefab, name, (x + 0.5) * CELL, (y + 0.75) * CELL)
            params = {'kind' if kind == '*' else 'holds': holds, 'points': int(points or 0)}
            if prefab == 'crate':
                params['kind'] = name.lower()
            elif prefab == 'chest':
                params['iron'] = kind == 'C'
            adjust(made, 'ScriptComponent', {'slots.0.params.' + key: value for key, value in params.items()})
    for x, y in plan.cells('PQ'):               # what is up on a platform
        if (x, y) in plan.words:
            what, _, more = plan.words[x, y].partition(':')
            z = CELL * ' PQ'.index(plan.at(x, y))
            if what == 'torch':
                put_torch(plan, 'Torch', x, y, z)
            elif what in MONSTERS.values():
                put_monster(what, more or 'common', x, y, z)
            elif what in BUILDINGS.values():
                put_building(plan, what, more or 'common', x, y, z)
            elif what == 'key':
                place('key', 'Key', (x + 0.5) * CELL, (y + 0.75) * CELL, z)
            else:
                made = place('pickup', what, (x + 0.5) * CELL, (y + 0.75) * CELL, z)
                adjust(made, 'ScriptComponent', {'slots.0.params.kind': what, 'slots.0.params.points': int(more or 0)})
    for x, y in plan.cells('^'):
        place('spikes', 'Spikes', (x + 0.5) * CELL, (y + 0.5) * CELL)
    gates = sorted([(y, x, 'gate') for x, y in middles(plan, '+')] + [(y, x, 'gate_side') for x, y in middles(plan, '!')])
    for i, (y, x, prefab) in enumerate(gates, 1):
        place(prefab, 'Gate%d' % i, x, y)
    for i, (x, y) in enumerate(plan.cells('l'), 1):
        adjust(place('lever', 'Lever%d' % i, (x + 0.5) * CELL, (y + 0.75) * CELL), 'ScriptComponent',
               {'slots.0.params.opens': plan.words.get((x, y), 'Gate%d' % i)})


def put_torch(plan, name, x, y, z=0):
    return place(plan.look()[1], name, (x + 0.5) * CELL, y * CELL + 1, z)


def put_monster(kind, strain, x, y, z=0, wakes=8):
    king = strain == 'king'
    monster = place('king' if king else 'monster', 'King' if king else kind.capitalize(),
                    (x + 0.5) * CELL, (y + 0.75) * CELL, z)
    adjust(monster, 'ScriptComponent', {'slots.0.params.wakes': wakes})
    if not king:
        adjust(monster, 'ScriptComponent', {'slots.0.params.kind': kind, 'slots.0.params.strain': strain})
        adjust(monster, 'AnimatedSpriteComponent', {'image': 'textures/%s.atlas#%s' % (kind, kind)})


def put_building(plan, kind, strain, x, y, z=0):
    building = place('building', kind.capitalize(), (x + 1) * CELL, (y + 1) * CELL, z)
    adjust(building, 'ScriptComponent', {'slots.0.params.kind': kind, 'slots.0.params.strain': strain})
    if plan.name in HORDE:
        adjust(building, 'ScriptComponent', {'slots.0.params.limit': 20, 'slots.0.params.every': 1.0,
                                             'slots.0.params.far': 60.0})
    adjust(building, 'SpriteComponent', {'image': 'textures/buildings.atlas#' + kind})


def furnish(plan):
    for i, (x, y) in enumerate(plan.cells('Tt'), 1):
        torch = put_torch(plan, 'Torch%d' % i, x, y)
        if plan.at(x, y) == 't':
            adjust(torch, 'ScriptComponent', {'slots.0.params.lit': False})
    for kind, name in MONSTERS.items():
        for sign, wakes in ((kind, 8), (kind.upper(), 0)):
            for x, y in plan.cells(sign):
                put_monster(name, plan.words.get((x, y), 'common'), x, y, 0, wakes)
    for kind, name in BUILDINGS.items():
        for x, y in plan.cells(kind):
            put_building(plan, name, plan.words.get((x, y), 'common'), x, y)
    for x, y in plan.cells('Y'):
        place('key', 'Key', (x + 0.5) * CELL, (y + 0.75) * CELL)
    furnish_more(plan)
    for kind, prefab in DOORS.items():          # each stands in the middle of its cells
        for x, y in middles(plan, kind):
            place(prefab, 'Door', x, y)
    shaft = plan.cells('%')
    if shaft:                                   # on the first steps, so that one sees a hero walk down
        x, y = min(shaft)
        place('stairs', 'Stairs', (x + 1) * CELL, (y + 1) * CELL)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    name = sys.argv[1]
    plan = Plan(name)
    if name in call('get_editor_state')['scenes']:
        call('unload_scene', scene=name, discard_changes=True)
    call('create_scene', name=name, layers=['World'],
         info={'description': 'The level of art/levels/%s.txt.' % name,
               'notes': 'First painted by tools/paint_level.py; painting again replaces it.', 'tags': ['level']})
    call('set_scene', fields={'cell_size': CELL, 'gravity': 400, 'nav_grid_cell_size': CELL / 2, 'nav_agent_radius': 5})
    call('set_layer', layer='World', fields={'sort_mode': 'YSort'})

    tilemap = make('Map', 0, 0,
                   ('TilemapComponent', {'tileset': 'tilesets/dungeon.tileset', 'ambient_occlusion': True,
                                         'occlusion': True, 'color': plan.look()[0]}),
                   ('VisionMapComponent', {}),
                   info='Floors, walls, columns, platforms and ramps, all of it blocks with painted faces.')
    paint_map(plan, tilemap)

    x, y = plan.cells('@')[0]
    start = (x + 0.5) * CELL, (y + 0.5) * CELL
    make('Camera', *start,
         ('CameraComponent', {'orthographic_size': 120, 'perspective': 0.15, 'background_color': [0, 0, 0, 1],
                              'level_cull': 'All', 'hdr': True, 'tonemapper': 'ACES',
                              'post_effects': [{'effect': 'postfx/fog_of_war.postfx', 'enabled': True, 'weight': 1.0}]}),
         ('AudioListenerComponent', {}), script('party_camera.py', 'PartyCamera', level=[plan.width, plan.height]),
         info='Follows the heroes, and hears what is near. Its effect hides what they have not seen.')
    make('Ambient', *start, ('LightComponent', {'light_type': 'Ambient', 'color': [0.55, 0.6, 0.9], 'intensity': 0.06}),
         info='Nearly nothing: the light comes from torches and heroes.')
    make('Start', *start, script('choose.py', 'Choose', places=24), info='Heroes appear around here, as players join.')
    make('Level', *start, script('level.py', 'Level', **LEVELS.get(name, {})),
         info='Prepares the paths of the monsters, has the keys of the party, and knows when the level is over.')
    furnish(plan)
    call('create_layer', name='UI', fields={'screen_space': True, 'after_post_processing': True})
    made = call('instantiate_prefab', prefab='prefabs/level_ui.prefab', name='LevelUi', layer='UI', position=[0, 0])
    slots = call('get_object', object=made.get('id') or made['object']['id'])['components']['ScriptComponent']['slots']
    at = [slot['class_name'] for slot in slots].index('Music')
    adjust(made, 'ScriptComponent', {'slots.%d.params.music' % at: plan.look()[2]})
    print(call('save_scene', path='scenes/%s.scene' % name)['path'])


if __name__ == '__main__':
    main()
