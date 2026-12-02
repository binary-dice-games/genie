"""Particles demo: campfire fire/embers/smoke, anvil sparks, wind with leaves
(force field), rain bouncing off rocks (collision), a magic orb pulled by an
attractor, and explosion bursts (Space). Particles are lit like sprites
unless "emissive" (fire, embers, sparks, sparkles glow; leaves, rain and smoke
take the scene's light). Overwrites scenes/particles.scene."""
import genie_scene as gs
from genie_scene import K

FLAME_TINT = [0.0, 1.0, 0.95, 0.6, 1.0, 0.5, 1.0, 0.45, 0.1, 0.9, 1.0, 0.5, 0.0, 0.0, 0.0]
SMOKE_TINT = [0.0, 0.5, 0.5, 0.5, 0.0, 0.2, 0.45, 0.45, 0.45, 0.5, 1.0, 0.4, 0.4, 0.4, 0.0]


def emitter(b, name, x, y, rotation=0.0, depth=0.3, sort_y=None, **fields):
    """A particle emitter; ``sort_y``: sorted just in front of the prop it
    sits on (spec/27_sprite_sorting)."""
    o = b.obj(name, x, y, depth, rotation=rotation, sort_y=sort_y)
    b.component(o, "ParticleEmitterComponent", **fields)
    return o


def build(b: gs.SceneBuilder) -> None:
    gs.demo_frame(b, "Particles", "Space: explosion at the hero   WASD: walk   H: help   Esc: hub",
                  music="audio/music/overworld.wav")
    for i, x in enumerate((-512, 0, 512)):
        b.image(f"Ground{i}", "terrain", "chunk-meadow", x, 0, depth=gs.DEPTH_GROUND, layer="Ground")
    up = -1.5708
    # Campfire: fire, embers, smoke.
    b.image("Campfire", "environment", "campfire", -150, 40)
    fire_y = gs.feet_y("environment", "campfire", 40) + 1
    emitter(b, "Fire", -150, 34, rotation=up, sort_y=fire_y, image="textures/fx.atlas#flame", size=[10.0, 18.0], life=[0.5, 1.0],
            spawn_rate=70.0, max_particles=120, initial_speed=[20.0, 45.0], initial_direction_spread_degrees=40.0,
            tint_curve=FLAME_TINT, emissive=1.0)
    emitter(b, "Embers", -150, 30, rotation=up, sort_y=fire_y, image="textures/fx.atlas#ember", size=[2.0, 4.0], life=[1.0, 2.0],
            spawn_rate=12.0, initial_speed=[30.0, 70.0], initial_direction_spread_degrees=70.0, emissive=1.0)
    emitter(b, "Smoke", -150, 10, rotation=up, sort_y=fire_y, image="textures/fx.atlas#smoke-2", size=[10.0, 24.0], life=[1.5, 3.0],
            spawn_rate=8.0, initial_speed=[10.0, 25.0], initial_direction_spread_degrees=30.0, tint_curve=SMOKE_TINT)
    b.light("FireLight", -150, 20, height=32, color=(1.0, 0.6, 0.3), intensity=1.4, range=200)
    # Anvil sparks (a fast, narrow fountain).
    b.image("Anvil", "environment", "rock-small", 150, 60)
    emitter(b, "Sparks", 150, 50, rotation=up, sort_y=gs.feet_y("environment", "rock-small", 60) + 1, image="textures/fx.atlas#spark", size=[4.0, 7.0], life=[0.3, 0.7],
            spawn_rate=60.0, initial_speed=[80.0, 160.0], initial_direction_spread_degrees=80.0, emissive=1.0)
    # Wind and leaves across the top of the scene.
    wind = b.obj("Wind", 0, -120, 0.5)
    b.component(wind, "ParticleForceFieldComponent", direction=[1.0, 0.2], strength=40.0, turbulence=25.0)
    emitter(b, "Leaves", -330, -130, image="textures/fx.atlas#leaf-1", size=[6.0, 8.0], life=[4.0, 7.0],
            spawn_rate=6.0, initial_speed=[10.0, 30.0], initial_direction_spread_degrees=90.0,
            bounds=[-340.0, -190.0, 340.0, 0.0])
    # Rain bouncing off rocks (collide_with_geometry needs static bodies).
    emitter(b, "Rain", 200, -180, rotation=1.5708, image="textures/fx.atlas#raindrop", size=[4.0, 6.0],
            life=[1.2, 1.6], spawn_rate=50.0, initial_speed=[180.0, 220.0], initial_direction_spread_degrees=20.0,
            collide_with_geometry=True, collision_bounce=0.3, bounds=[100.0, -190.0, 330.0, 180.0])
    for i, (x, y) in enumerate([(170, -20), (260, 10)]):
        b.image(f"Rock{i}", "environment", "rock-large", x, y)
        gs.wall(b, f"RockBody{i}", x, y, 56, 36)
    # A magic orb: sparkles drawn into a point attractor.
    b.image("Pillar", "environment", "pillar", -10, 120)
    orb = b.obj("Orb", 0, 70, 0.3)
    b.component(orb, "ParticleAttractorComponent", shape=K("Point"), strength=140.0, falloff_radius=110.0)
    emitter(b, "Sparkles", 0, 70, image="textures/fx.atlas#orb", size=[3.0, 6.0], life=[1.5, 2.5], spawn_rate=30.0,
            initial_speed=[40.0, 70.0], initial_direction_spread_degrees=360.0,
            tint_min=[0.5, 0.8, 1.0, 1.0], tint_max=[1.0, 1.0, 1.0, 1.0], emissive=1.0)
    gs.hero(b, -40, 140)
    ctl = b.obj("BurstController", 0, 0, 0.5)
    b.script(ctl, "scripts/demos/burst.py")


if __name__ == "__main__":
    gs.build("particles", build)
