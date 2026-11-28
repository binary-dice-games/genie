"""Navigation demo: click the floor and the agents walk a weighted A* path
around the walls; the mud costs more than the road; T toggles the door
(a dynamic blocker). Overwrites scenes/navigation.scene."""
import genie_scene as gs
from genie_scene import K


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Navigation", "Click the floor: the agents path there   T: toggle the door   "
                        "H: help   Esc: hub", music="audio/music/dungeon.wav")
    b.text("Status", "", -310, -150, w=500, h=14, font="fonts/GenieSpritePx.ttf", size=10, parent=cam)
    floor = b.image("Floor", "terrain", "chunk-forest", 0, 0, w=640, h=360, depth=gs.DEPTH_GROUND, layer="Ground")
    b.script(floor, ("scripts/demos/nav_agents.py", {}, "Floor"))
    # Maze walls (static bodies are what the grid bakes as blocked).
    walls = [(-120, -60, 20, 220), (120, 60, 20, 220), (0, -170, 640, 20), (0, 170, 640, 20), (-310, 0, 20, 360),
             (310, 0, 20, 360), (-220, 60, 160, 20)]
    for i, (x, y, w, h) in enumerate(walls):
        gs.wall(b, f"Wall{i}", x, y, w, h)
        for k in range(int(max(w, h) // 32)):
            px = x - w / 2 + 16 + k * 32 if w > h else x
            py = y if w > h else y - h / 2 + 16 + k * 32
            b.image(f"WallTile{i}_{k}", "environment", "crate", px, py)
    # Terrain costs: a mud patch is slow, so paths prefer to go around it.
    mud = b.obj("Mud", 210, -70, 0.9)
    b.component(mud, "NavTerrainComponent", shape=K("Box"), width=160.0, height=120.0, cost_multiplier=6.0)
    for i in range(4):
        b.image(f"MudTile{i}", "terrain", "tile-dirt", 160 + (i % 2) * 64, -100 + (i // 2) * 64, w=64, h=64,
                depth=gs.DEPTH_GROUND - 0.01, layer="Ground")
    door = b.anim("Door", "environment", "door", "open", 120, -110, w=40, h=40, loop=False, playing=False)
    b.component(door, "NavBlockingComponent", shape=K("Box"), width=24.0, height=100.0, blocking=True)
    for i, (base, x, y) in enumerate([("bat", -250, -120), ("bat", -250, 120), ("knight", -60, 120)]):
        anim = "fly" if base == "bat" else "walk-down"
        a = b.anim(f"Agent{i}", "enemies", base, anim, x, y, frame_rate=8)
        b.set_tags(a, "agent")
        b.script(a, ("scripts/demos/nav_agents.py", {}, "Agent"))
    nav = b.obj("Navigator", 0, 0, 0.5)
    b.script(nav, ("scripts/demos/nav_agents.py", {}, "Navigator"))


if __name__ == "__main__":
    gs.build("navigation", build)
