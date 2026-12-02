"""Lighting demo: a night camp with point (torch, fire, crystal), directional
(moon, with elevation) and ambient lights over normal- and depth-mapped
sprites, emissive flames and crystals. T: day/night, Tab: switch light
groups. Overwrites projects/demo/assets/scenes/lighting.scene."""
import genie_scene as gs


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Lighting", "T: day/night   Tab: switch a light group   WASD: walk   H: help   Esc: hub",
                        music="audio/music/dungeon.wav", daylight=False)
    b.text("Status", "", -310, -150, w=620, h=14, font="fonts/GenieSpritePx.ttf", size=10,
           color=(1.0, 1.0, 1.0, 1.0), parent=cam)
    for i, x in enumerate((-512, 0, 512)):
        b.image(f"Ground{i}", "terrain", "chunk-forest", x, 0, depth=gs.DEPTH_GROUND, layer="Ground")
    b.light("Ambient", 0, 0, kind="Ambient", color=(0.35, 0.42, 0.75), intensity=0.18)
    b.light("Moon", 0, 0, kind="Directional", color=(0.55, 0.65, 1.0), intensity=0.35, elevation=40, rotation=-2.3)
    # Camp: fire in the middle, torches around, crystals and a statue.
    b.image("Campfire", "environment", "campfire", 0, 40)
    b.anim("Fire", "environment", "bonfire", "burn", 0, 16, frame_rate=10, emissive=1.0,
           sort_y=gs.feet_y("environment", "campfire", 40) + 1)
    fire = b.light("FireLight", 0, 20, height=32, color=(1.0, 0.6, 0.25), intensity=2.0, range=240)
    b.set_tags(fire, "light")
    for i, (x, y) in enumerate([(-150, -40), (150, -40), (-150, 130), (150, 130)]):
        b.image(f"Torch{i}", "environment", "torch", x, y)
        b.anim(f"Flame{i}", "environment", "flame", "burn", x, y - 30, frame_rate=10, emissive=1.0,
               sort_y=gs.feet_y("environment", "torch", y) + 1)
        t = b.light(f"TorchLight{i}", x, y - 32, height=52, color=(1.0, 0.72, 0.38), intensity=1.3, range=150)
        b.set_tags(t, "light")
    for i, (x, y) in enumerate([(-260, 40), (260, 50), (-60, -150)]):
        b.image(f"Crystal{i}", "environment", "crystal", x, y, emissive=0.6)
        c = b.light(f"CrystalLight{i}", x, y - 10, height=30, color=(0.4, 0.85, 1.0), intensity=1.2, range=120)
        b.set_tags(c, "light")
    b.image("Statue", "environment", "statue", 90, -150)
    # A material shader (demo_tint, loaded by lights.py) tints this statue.
    sx, sy, pivot = gs.place("environment", "statue", -150, -150, 48, 96)
    b.sprite("ShadedStatue", b.mat("environment", "statue", shader="shaders/demo_tint.shader.json"), sx, sy,
             48, 96, image_pivot=pivot)
    for i, (img, x, y) in enumerate([("rock-large", -230, -130), ("rock-large", 230, 170), ("rock-small", 60, 170),
                                     ("pillar", -300, -60), ("pillar", 300, -60), ("barrel", 60, -20)]):
        b.image(f"Prop{i}", "environment", img, x, y)
    for i, (img, x, y) in enumerate([("pine", -380, 160), ("oak", 390, -150), ("oak-b", -400, -170)]):
        gs.place_tree(b, f"Tree{i}", img, x, y)
    b.anim("Sage", "characters", "sage", "idle-down", 60, 60, frame_rate=6)
    gs.hero(b, -60, 80)
    ctl = b.obj("LightController", 0, 0, 0.5)
    b.script(ctl, "scripts/demos/lights.py")


if __name__ == "__main__":
    gs.build("lighting", build)
