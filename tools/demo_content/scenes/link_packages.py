"""Sets the package links of the demo scenes from genie_scene.PACKAGES
(spec/36_asset_packages section 3.4) without rebuilding them: each listed
scene is loaded from projects/demo/assets/scenes, given its links and saved
back. Editor changes to the scenes are kept."""
import os
import shutil

import genie_scene as gs
from genie import Session


def main() -> None:
    with Session() as s:
        for name, packages in sorted(gs.PACKAGES.items()):
            rel = f"scenes/{name}.scene"
            src = os.path.join(gs.PROJECT, "assets", rel)
            work = os.path.join(s.resource_dir, rel)
            os.makedirs(os.path.dirname(work), exist_ok=True)
            shutil.copyfile(src, work)
            scene = s.load_scene(rel, name)
            gs.set_scene_packages(scene, packages)
            s.save_scene(name, rel)
            shutil.copyfile(work, src)
            print(f"{rel}: {', '.join(packages)}")


if __name__ == "__main__":
    main()
