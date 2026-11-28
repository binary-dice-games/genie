#!/bin/sh
# Bootstrap one scene, bake the demo project and render it in game mode:
#   tools/demo_content/scenes/run_scene.sh hub [frames] [screenshot.png]
set -e
cd "$(dirname "$0")/../../.."
export GENIE_LIB=${GENIE_LIB:-$PWD/build/src/libgenie_client.so}
export PYTHONPATH=$PWD/bindings/python:$PWD/extern/wish/extern/bison/bindings/python
export SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-offscreen} SDL_AUDIODRIVER=${SDL_AUDIODRIVER:-dummy}
python3 tools/demo_content/scenes/$1.py
build/tools/asset_processor/genie_asset_processor --assets_dir projects/demo/assets --output_dir projects/demo/resources | tail -1
build/app/genie --mode=game --scene=scenes/$1.scene --exit_after_frames=${2:-60} ${3:+--screenshot=$3} --log_level=warning
