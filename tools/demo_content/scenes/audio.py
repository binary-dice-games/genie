"""Audio demo: spatial loops (river, waterfall, campfire, crystal hum) that
pan and fade with the hero (the listener), and two zones whose music
crossfades. Overwrites scenes/audio.scene."""
import genie_scene as gs
from genie_scene import K


def loop(b, name, sound, x, y, max_distance=260.0, volume=1.0):
    o = b.obj(name, x, y, 0.5)
    b.component(o, "AudioSourceComponent", sound_name=sound, loop=True, autoplay=True, volume=float(volume),
                min_distance=30.0, max_distance=float(max_distance))
    return o


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Audio", "WASD: walk between the river, the fire and the crystals; cross into the "
                        "forest to change the music   H: help   Esc: hub", follow="Hero",
                        bounds=(-420, -76, 420, 76), music="audio/music/village.wav")
    b.text("ZoneName", "Zone: Village", -310, -150, w=400, h=14, font="fonts/GenieSpritePx.ttf", size=10,
           color=(1.0, 1.0, 0.8, 1.0), parent=cam)
    b.image("Shore", "terrain", "chunk-shore", -512, 0, depth=gs.DEPTH_GROUND, layer="Ground")
    b.image("Meadow", "terrain", "chunk-meadow", 0, 0, depth=gs.DEPTH_GROUND, layer="Ground")
    b.image("Forest", "terrain", "chunk-forest", 512, 0, depth=gs.DEPTH_GROUND, layer="Ground")
    for i, x in enumerate((-700, -572, -444)):
        b.anim(f"Pool{i}", "terrain", "pool-water", "flow", x, 200, depth=gs.DEPTH_GROUND - 0.01, frame_rate=6,
               w=128, h=128)
    loop(b, "River", "audio/loops/river.wav", -560, 150)
    b.image("Cliff", "environment", "rock-large", -640, -120)
    b.anim("FallFoam", "fx", "splash", "burst", -640, -90, frame_rate=8, w=32, h=24, emissive=1.0,
           sort_y=gs.feet_y("environment", "rock-large", -120) + 1)
    loop(b, "Waterfall", "audio/loops/waterfall.wav", -640, -100, volume=0.8)
    b.image("Campfire", "environment", "campfire", 0, 60)
    b.anim("Fire", "environment", "bonfire", "burn", 0, 36, frame_rate=10, emissive=1.0,
           sort_y=gs.feet_y("environment", "campfire", 60) + 1)
    loop(b, "Crackle", "audio/loops/campfire.wav", 0, 50, max_distance=200.0)
    for i, (x, y) in enumerate([(420, -60), (470, 40), (380, 90)]):
        b.image(f"Crystal{i}", "environment", "crystal", x, y, emissive=0.6)
    loop(b, "Hum", "audio/loops/crystal-hum.wav", 430, 20, max_distance=200.0, volume=0.7)
    loop(b, "Wind", "audio/loops/wind.wav", 520, -150, max_distance=300.0, volume=0.6)
    for i, (img, x, y) in enumerate([("pine", 300, -150), ("pine", 600, 150), ("oak", 650, -100),
                                     ("oak-b", -300, -140), ("house", -150, -120)]):
        b.image(f"Deco{i}", "environment", img, x, y)
    for name, x, track, label in [("VillageZone", -200, "audio/music/village.wav", "Village"),
                                  ("ForestZone", 470, "audio/music/overworld.wav", "Forest")]:
        z = b.obj(name, x, 0, 0.5)
        b.component(z, "TriggerComponent", shape=K("Box"), width=440.0 if name == "VillageZone" else 340.0,
                    height=500.0)
        b.script(z, ("scripts/demos/zones.py", {"track": track, "label": label}))
    gs.hero(b, -60, 120, listener=True)


if __name__ == "__main__":
    gs.build("audio", build)
