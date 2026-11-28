"""Scripting demo: a patrolling villager (coroutine), the sage's dialog
(coroutine waiting on input) and a save-data counter. Overwrites
scenes/scripting.scene."""
import genie_scene as gs


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Scripting", "WASD: walk to the sage   E: talk   H: help   Esc: hub",
                        music="audio/music/village.wav")
    b.text("Visits", "", -310, -150, w=400, h=14, font="fonts/GenieSpritePx.ttf", size=10,
           color=(0.7, 1.0, 0.8, 1.0), parent=cam)
    b.text("Prompt", "", -60, 70, w=200, h=14, font="fonts/GenieSpritePx.ttf", size=10,
           color=(1.0, 1.0, 0.6, 1.0), parent=cam)
    b.image("Dialog", "ui", "dialog", 0, 115, w=560, h=60, emissive=0.95, scale=(0.0, 0.0), parent=cam)  # story.py scales it to 1 while talking
    b.text("DialogText", "", -265, 95, w=530, h=40, font="fonts/GenieSpritePx.ttf", size=10, parent=cam)
    for i, x in enumerate((-512, 0, 512)):
        b.image(f"Ground{i}", "terrain", "chunk-village" if i == 1 else "chunk-meadow", x, 0,
                depth=gs.DEPTH_GROUND, layer="Ground")
    b.image("House", "environment", "house", 200, -110)
    gs.wall(b, "HouseWall", 200, -60, 150, 70)
    b.image("Well", "environment", "well", -200, -80)
    sage = b.anim("Sage", "characters", "sage", "idle-down", 100, 30, frame_rate=6)
    b.script(sage, ("scripts/demos/story.py", {}, "Sage"))
    v = b.anim("Villager", "characters", "villager", "idle-down", -250, 20, frame_rate=8)
    b.script(v, ("scripts/demos/story.py", {"speed": 40.0}, "Patrol"))
    gs.hero(b, -60, 60)


if __name__ == "__main__":
    gs.build("scripting", build)
