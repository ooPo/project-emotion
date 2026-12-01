#!/bin/bash
# step.sh <wait s> [keys]: optionally presses keys, waits, and saves a small picture of the game.
cd "$(dirname "$0")"; export DISPLAY=:99
[ -n "$2" ] && ./key.py "$2"
sleep $1
import -window root -crop 1050x640+0+20 -resize 50% step.png
