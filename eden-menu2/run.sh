#!/bin/bash
set -u
EV="$HOME/workspace/urban-reign-novo/eden-menu2"
EDEN="$HOME/workspace/proactivity/urban-reign-switch/emulator/AppDir/bin/eden-cli"
SD="$HOME/user/sdmc/switch/urban-reign"
cd "$HOME"
pkill Xvfb 2>/dev/null; sleep 1
Xvfb :99 -screen 0 1280x720x24 >"$EV/xvfb.log" 2>&1 &
XVFB=$!
sleep 2
export DISPLAY=:99 XDG_RUNTIME_DIR=/tmp/xdg-eden
mkdir -p /tmp/xdg-eden
echo "inicio $(date -Is) avail_kb=$(awk '/MemAvailable/{print $2}' /proc/meminfo)" | tee "$EV/monitor.log"
( echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec env SHARUN_ALLOW_SYS_VKICD=1 VK_DRIVER_FILES=/home/hatch/workspace/proactivity/urban-reign-switch/emu-verificacao-20261217/destravar/mesa-extract/usr/share/vulkan/icd.d/lvp_icd.json LD_LIBRARY_PATH=/home/hatch/workspace/proactivity/urban-reign-switch/emu-verificacao-20261217/destravar/mesa-extract/usr/lib/x86_64-linux-gnu timeout -k 5 900 "$EDEN" -f "$SD/urban.nro" ) >"$EV/eden-stdout.log" 2>&1 &
EPID=$!
T0=$(date +%s)
shot() { ffmpeg -y -loglevel error -f x11grab -video_size 1280x720 -i :99 -frames:v 1 "$EV/frame-$1.png" && echo "shot $1 t=$(( $(date +%s)-T0 ))s" >> "$EV/monitor.log"; }
while kill -0 "$EPID" 2>/dev/null; do
  sleep 5
  T=$(( $(date +%s)-T0 ))
  AVAIL=$(awk '/MemAvailable/{print $2}' /proc/meminfo)
  echo "t=${T}s avail_kb=$AVAIL" >> "$EV/monitor.log"
  if [ "$AVAIL" -lt 51200 ]; then echo "MemAvailable<150MB: matando eden" | tee -a "$EV/monitor.log"; kill "$EPID" 2>/dev/null; break; fi
  # Start=Return(Plus), Cross=X(B), Circle=C(A): segura 1s (guest lento)
  M=$((T % 60))
  if [ "$T" -ge 55 ] && [ "$M" -lt 6 ]; then python3 /tmp/xkey.py Return 1; shot "t$T"; fi
  if [ "$T" -ge 85 ] && [ "$M" -ge 30 ] && [ "$M" -lt 36 ]; then python3 /tmp/xkey.py x 1; shot "t$T"; fi
  [ "$T" -gt 890 ] && break
done
wait "$EPID"; RC=$?
echo "eden exit=$RC parede=$(( $(date +%s)-T0 ))s fim $(date -Is)" | tee -a "$EV/monitor.log"
cp "$SD/urban.log" "$EV/urban.log" 2>/dev/null
cp "$SD/present.ppm" "$EV/present.ppm" 2>/dev/null
kill "$XVFB" 2>/dev/null
ls -lh "$EV"
