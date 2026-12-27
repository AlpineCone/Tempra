#!/bin/bash
# <compiler> <editor> [script]: uses the editor in a real window as the script says, which is
# editor.txt or another one in this folder. The pictures are left in the current folder.
set -e
folder=$(cd "$(dirname "$0")" && pwd)
script=${3:-editor}
sample=sample
case "$script" in
    cpp) sample=sampleCpp ;;
    cmake) sample=sampleCMake ;;
    make) sample=sampleMake ;;
esac
rm -rf sample settings && cp -r "$folder/$sample" sample
if [ "$(uname)" = Linux ] && [ -z "$DISPLAY$WAYLAND_DISPLAY" ]; then run="xvfb-run -a"; fi
play() { TEMPRA=$1 $run "$2" --play "$folder/$3.txt" "${@:4}"; }
if [ "$script" = saving ]
then
    # The editor stops at the end of the first one, and has to know everything afterwards.
    play "$1" "$2" saving --settings settings sample/source/main.tempra
    play "$1" "$2" savingAgain --settings settings
elif [ "$script" = lists ]
then
    # In a window that is too small for most things. Without a blinking caret, nothing is drawn again by accident.
    mkdir settings && echo '{"windowWidth": 640, "windowHeight": 460, "options": {"blinks": false}}' > settings/settings.json
    play "$1" "$2" lists --settings settings sample/source/main.tempra
else
    play "$1" "$2" "$script" "$(find sample -name "main.*")"
fi
