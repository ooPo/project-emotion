#!/bin/bash
# walk.sh <presses> <gap s> [key]: presses a key repeatedly and saves a sheet of pictures, one after each.
cd "$(dirname "$0")"; export DISPLAY=:99; rm -f s[0-9]*.png
for i in $(seq 1 $1); do [ "${3:-k}" != none ] && ./key.py ${3:-k}; sleep $2; import -window root -crop 1050x640+0+20 -resize 30% s$i.png; done
montage $(ls s[0-9]*.png | sort -V) -tile 4x -geometry +2+2 step.png
