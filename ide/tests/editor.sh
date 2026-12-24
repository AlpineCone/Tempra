#!/bin/bash
# <compiler> <editor> [script]: uses the editor in a real window as the script says, which is
# editor.txt, projects.txt or debugging.txt. The pictures are left in the current folder.
set -e
folder=$(cd "$(dirname "$0")" && pwd)
script=${3:-editor}
rm -rf sample && cp -r "$folder/sample" sample
if [ "$(uname)" = Linux ] && [ -z "$DISPLAY" ]; then run="xvfb-run -a"; fi
TEMPRA=$1 $run "$2" --play "$folder/$script.txt" sample/source/main.tempra
