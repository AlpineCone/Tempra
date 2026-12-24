#!/bin/bash
# <compiler> <editor>: tests the editor in a real window. The picture is left in the current folder.
set -e
folder=$(cd "$(dirname "$0")" && pwd)
rm -rf sample && cp -r "$folder/sample" sample
if [ "$(uname)" = Linux ] && [ -z "$DISPLAY" ]; then run="xvfb-run -a"; fi
TEMPRA=$1 $run "$2" --play "$folder/editor.txt" sample/source/main.tempra
grep -q createShapes sample/source/shapes.tempra
