#!/bin/bash
# usage: run.sh <name> <disc> <first shot at s> <shots> <gap s> [Section/Key=value ...]
# Runs PCSX2 uncapped on the virtual display and saves crops of its speed overlay.
cd "$(dirname "$0")"
name=$1; disc=$2; first=$3; shots=$4; gap=$5; shift 5
export DISPLAY=:99 XDG_CONFIG_HOME=$PWD/config
python3 - "$@" <<'PY'
import re,sys,pathlib
s=pathlib.Path('base.ini').read_text()
for a in sys.argv[1:]:
    sk,val=a.split('=',1); sec,key=sk.rsplit('/',1) if sk.count('/')==1 and not sk.startswith('EmuCore') else sk.rsplit('/',1)
    i=s.index('['+sec+']\n'); j=s.find('\n[',i+1); j=len(s) if j<0 else j
    blk=s[i:j]; new,n=re.subn(r'(?m)^'+re.escape(key)+r' = .*$',f'{key} = {val}',blk)
    if not n: new=blk.rstrip('\n')+f'\n{key} = {val}\n\n'
    s=s[:i]+new+s[j:]
pathlib.Path('config/PCSX2/inis/PCSX2.ini').write_text(s)
PY
pgrep -x AppRun >/dev/null && { echo 'PCSX2 already running'; exit 1; }
mkdir -p shots/$name; rm -f shots/$name/*
setsid nohup squashfs-root/AppRun -batch -unlimited ${STATE:+-statefile "$STATE"} -- "$disc" > shots/$name/run.log 2>&1 < /dev/null &
sleep $first
for i in $(seq 1 $shots); do
  import -window root -crop 1050x650+0+0 shots/$name/full$i.png
  import -window root -crop 470x200+580+48 shots/$name/osd$i.png
  top -H -b -n2 -d 1 -p $(pgrep -x AppRun) | awk '/^top/{n++} n==2 && $9+0>3 {print $9, $12, $13}' > shots/$name/threads$i.txt
  sleep $gap
done
pkill -x AppRun; sleep 2; pkill -9 -x AppRun
montage shots/$name/osd*.png -tile 3x -geometry +2+2 shots/$name/osd.png 2>/dev/null
