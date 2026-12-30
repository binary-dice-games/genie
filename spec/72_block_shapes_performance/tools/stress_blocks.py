#!/usr/bin/env python3
"""Writes stress scenes of tilemap blocks into a copy of projects/demo.

Usage (never on projects/demo itself):
  cp -r projects/demo /tmp/stress
  python3 stress_blocks.py /tmp/stress
  genie_asset_processor --assets_dir=/tmp/stress/assets --output_dir=/tmp/stress/resources
Then run them with spec/66_performance_and_cleanup_review/tools/measure.py.

Every scene is a 30 x 20 field of one shape (or a mix) in solid colors with one
sprite, isometric, all in view: sb_<shape> without lights, sb_<shape>_sun with a
sun that casts shadows.
"""
import json, os, sys

if len(sys.argv) != 2:
    sys.exit(__doc__)
out = os.path.join(sys.argv[1], 'assets/scenes')
nid = [1]
W, H = 30, 20
SHAPES = {'cube': [16], 'slab': [18], 'stairs': [26], 'cylinder': [32], 'dome': [38],
          'mix': [i for i in range(16, 43) if i != 20]}  # 20: a ramp needs its tile

def obj(name, comps):
    nid[0] += 1
    return {'children': [], 'class': 'Object', 'components': comps, 'fields': {'name': name},
            'id': '#%08x' % (0x20000000 + nid[0]), 'key': name}
def comp(kind, **f): return {'class': kind, 'fields': f}
def pose(x, y, **k): return comp('PoseComponent', position=[x, y, 0.0], **k)

def scene(name, shapes, sun):
    chunks = {}
    for y in range(H):
        for x in range(W):
            i = y * W + x
            block = shapes[i % len(shapes)] | (i % 4) << 10 | (1 + i % 16) << 15
            key = ((x - W // 2) // 16, (y - H // 2) // 16)
            cx, cy = key
            chunks.setdefault(key, [0] * 256)[((y - H // 2) - cy * 16) * 16 + (x - W // 2) - cx * 16] = block
    tiles = {'cast_shadows': sun, 'chunks': {'$list': [{'$ints': [cx, cy, 9, 0] + v} for (cx, cy), v in chunks.items()]}}
    objs = [obj('Main Camera', [comp('CameraComponent', background_color=[0.3, 0.4, 0.5, 1.0], orthographic_size=420.0,
                                     view_pitch='Isometric'), pose(0.0, 0.0)]),
            obj('Blocks', [comp('TilemapComponent', **tiles), pose(0.0, 0.0)]),
            obj('Ambient', [comp('LightComponent', light_type='Ambient', intensity=0.5, color=[1.0, 1.0, 1.0]), pose(0, 0)]),
            obj('Hero', [comp('SpriteComponent', image='textures/environment.atlas#barrel', width=32.0, height=32.0,
                              size_mode='Manual', cast_shadows=sun), pose(8.0, 330.0)])]
    if sun:
        objs.append(obj('Sun', [comp('LightComponent', light_type='Directional', cast_shadows=True, elevation=35.0,
                                     intensity=0.9, color=[1.0, 0.95, 0.85], shadow_max_length=160.0, shadow_softness=2.0),
                                comp('PoseComponent', rotation=-0.6)]))
    with open(os.path.join(out, name + '.meta'), 'w') as f:
        json.dump({'toolchain': 'scene', 'sources': [{'role': 'scene', 'path': name + '.scene'}]}, f)
    with open(os.path.join(out, name + '.scene'), 'w') as f:
        json.dump({'fields': {'cell_size': 32.0}, 'genie_scene': 1, 'layers': [
            {'class': 'Layer', 'fields': {'name': 'World', 'order': 1, 'sort_mode': 'YSort'}, 'key': 'World', 'objects': objs}]}, f)

for shape, ids in SHAPES.items():
    scene('sb_' + shape, ids, False)
    scene('sb_%s_sun' % shape, ids, True)
