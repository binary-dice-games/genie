#!/usr/bin/env python3
"""Writes the stress and probe scenes of spec/66 into a copy of projects/demo.

Usage (never on projects/demo itself):
  cp -r projects/demo /tmp/stress
  python3 stress_scenes.py /tmp/stress
  genie_asset_processor --assets_dir=/tmp/stress/assets \\
      --output_dir=/tmp/stress/resources
Then run them with measure.py.
"""
import json, os, random, sys

if len(sys.argv) != 2:
    sys.exit(__doc__)
proj = sys.argv[1]
out = os.path.join(proj, 'assets/scenes')
nid = [1]
W, H = 640.0, 360.0  # world size seen at 1280x720, zoom 2

def obj(name, comps, children=(), **fields):
    nid[0] += 1
    f = {'name': name}; f.update(fields)
    return {'children': list(children), 'class': 'Object', 'components': comps, 'fields': f,
            'id': '#%08x' % (0x10000000 + nid[0]), 'key': name}
def pose(x, y, **k): return {'class': 'PoseComponent', 'fields': dict(position=[x, y, 0.0], **k)}
def sprite(img, w=16.0, h=16.0, **k):
    return {'class': 'SpriteComponent', 'fields': dict(image=img, width=w, height=h, size_mode='Manual', **k)}
def light(kind, r=120.0, inten=1.0, **k):
    return {'class': 'LightComponent', 'fields': dict(light_type=kind, range=r, intensity=inten, color=[1.0, 0.8, 0.5], floor_pivot=[0.0, 30.0], **k)}
def text(t, **k):
    return {'class': 'TextComponent', 'fields': dict(text=t, font_name='fonts/GenieSpritePx.ttf', font_size=10.0, width=60.0, height=12.0, color=[1.0, 1.0, 1.0, 1.0], **k)}
def camera():
    return obj('Main Camera', [{'class': 'CameraComponent', 'fields': {'background_color': [0.1, 0.1, 0.1, 1.0], 'orthographic_size': 180.0, 'priority': 0}}, pose(0.0, 0.0)])
def ambient(i=0.9): return obj('Ambient', [light('Ambient', inten=i), pose(0.0, 0.0)])
def layer(name, order, mode, objs, **k):
    return {'class': 'Layer', 'fields': dict(name=name, order=order, sort_mode=mode, **k), 'key': name, 'objects': objs}
def save(name, layers):
    json.dump({'toolchain': 'scene', 'sources': [{'role': 'scene', 'path': name + '.scene'}]}, open(os.path.join(out, name + '.meta'), 'w'))
    with open(os.path.join(out, name + '.scene'), 'w') as f:
        json.dump({'fields': {'cell_size': 32.0}, 'genie_scene': 1, 'layers': layers}, f)
def inside(rng): return rng.uniform(-W/2+16, W/2-16), rng.uniform(-H/2+16, H/2-16)
def outside(rng):
    while True:
        x, y = rng.uniform(-20000, 20000), rng.uniform(-20000, 20000)
        if abs(x) > W and abs(y) > H: return x, y

# One image in each of four atlases, and a particle image.
A = ['textures/items.atlas#coin', 'textures/fx.atlas#ember', 'textures/environment.atlas#barrel',
     'textures/tiles.atlas#bush', 'textures/fx.atlas#ember']
def sprites(vis, total, mode, imgs, name, extra=(), **k):
    rng = random.Random(1)
    os_ = [camera(), ambient()]
    for i in range(total):
        x, y = inside(rng) if i < vis else outside(rng)
        os_.append(obj('S%d' % i, [pose(x, y), sprite(imgs[i % len(imgs)], **k)]))
    save(name, [layer('World', 1, mode, os_ + list(extra))])

sprites(1000, 1000, 'YSort', A[:1], 'st_1k_1atlas')
sprites(1000, 1000, 'YSort', A[:4], 'st_1k_4atlas')
sprites(4000, 4000, 'YSort', A[:1], 'st_4k_1atlas')
sprites(4000, 4000, 'YSort', A[:4], 'st_4k_4atlas')
sprites(1000, 20000, 'YSort', A[:1], 'st_20k_ysort')
sprites(1000, 20000, 'Index', A[:1], 'st_20k_index')
# labels: every sprite with a name above it
rng = random.Random(1)
objs = [camera(), ambient()]
for i in range(500):
    x, y = inside(rng)
    objs.append(obj('S%d' % i, [pose(x, y), sprite(A[0])], [obj('L', [pose(0.0, -14.0), text('Unit %d' % i)])]))
save('st_500_labels', [layer('World', 1, 'YSort', objs)])
# lights and shadows
for nl, shadows, name in ((0, False, 'st_lights0'), (16, False, 'st_lights16'), (64, False, 'st_lights64'), (4, True, 'st_shadow4')):
    rng = random.Random(2)
    objs = [camera(), ambient(0.2)]
    for i in range(nl):
        x, y = inside(rng)
        objs.append(obj('Light%d' % i, [light('Point', r=120.0, cast_shadows=shadows), pose(x, y)]))
    for i in range(500):
        x, y = inside(rng)
        objs.append(obj('S%d' % i, [pose(x, y), sprite(A[0], cast_shadows=shadows, receive_shadows=True) if shadows else sprite(A[0])]))
    save(name, [layer('World', 1, 'YSort', objs)])
# particles
objs = [camera(), ambient()]
rng = random.Random(3)
for i in range(100):
    x, y = inside(rng)
    objs.append(obj('E%d' % i, [pose(x, y), {'class': 'ParticleEmitterComponent', 'fields': dict(image=A[4], spawn_rate=1000.0, max_particles=50, life=[1.0, 2.0], size=[4.0, 8.0], initial_speed=[5.0, 20.0], initial_direction_spread_degrees=360.0)}]))
save('st_particles', [layer('World', 1, 'YSort', objs)])

def posez(x, y, z): return {'class': 'PoseComponent', 'fields': {'position': [x, y, z]}}

# BUG-2: only "RaisedIn" shows today; both should.
# View: x -320..320, y -180..180. Ground point 40 below the bottom, raised by 100.
save('pr_height', [layer('World', 1, 'YSort', [camera(), ambient(),
    obj('Raised', [posez(0.0, 220.0, 100.0), sprite(A[2], 32.0, 32.0)]),
    obj('RaisedIn', [posez(100.0, 170.0, 100.0), sprite(A[2], 32.0, 32.0)])])])
# BUG-3: far lights must not change how the row of barrels is lit.
near = [obj('Near', [light('Point', r=300.0), pose(0.0, -30.0)])]
row = [obj('S%d' % i, [pose(-150.0 + 30 * i, 0.0), sprite(A[2], 32.0, 32.0)]) for i in range(11)]
for count in (0, 40):
    far = [obj('Far%d' % i, [light('Point', r=50.0), pose(5000.0 + 100 * i, 5000.0)]) for i in range(count)]
    save('pr_far%d' % count, [layer('World', 1, 'YSort', [camera()] + far + near + row)])

# REN-6: a 256 x 256 tilemap, zoomed out to about 1000 visible tiles. The tiles
# are the three most used ones of the demo's shadow map.
def tilemap_of(o):
    if isinstance(o, dict):
        for c in o.get('components', []):
            if c['class'] == 'TilemapComponent':
                return c['fields']
        o = list(o.values())
    if isinstance(o, list):
        for v in o:
            r = tilemap_of(v)
            if r:
                return r
    return None

with open(os.path.join(out, 'tilemap_shadows.scene'), encoding='utf-8') as f:
    source = tilemap_of(json.load(f))
ids = [i for chunk in source['chunks']['$list'] for i in chunk['$ints'][4:] if i > 0]
common = sorted(set(ids), key=lambda i: (-ids.count(i), i))[:3]
rng = random.Random(1)
chunks = [{'$ints': [cx, cy, 0, 0] + [rng.choice(common) for _ in range(256)]} for cy in range(-8, 8) for cx in range(-8, 8)]
for name, mode in (('st_tiles_index', 'Index'), ('st_tiles_ysort', 'YSort')):
    view = camera()
    view['components'][0]['fields']['orthographic_size'] = 360.0
    tiles = dict(source, chunks={'$list': chunks}, cast_shadows=False)
    save(name, [layer('World', 1, mode, [view, obj('Map', [{'class': 'TilemapComponent', 'fields': tiles}, pose(0.0, 0.0)])])])
