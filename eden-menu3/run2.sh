#!/bin/bash
set -u
EV="$HOME/workspace/urban-reign-novo/eden-menu3"
EDEN="$HOME/workspace/proactivity/urban-reign-switch/emulator/AppDir/bin/eden-cli"
SD="$HOME/user/sdmc/switch/urban-reign"
cd "$HOME"
pgrep -x ffmpeg && { echo "ffmpeg rodando, aborta"; exit 1; }
# teclado Eden ligado + config read-only (Eden reescreve keyboard_enabled=false ao sair)
chmod u+w "$HOME/user/config/sdl2-config.ini" 2>/dev/null
sed -i 's/^keyboard_enabled=false/keyboard_enabled=true/' "$HOME/user/config/sdl2-config.ini"
chmod a-w "$HOME/user/config/sdl2-config.ini"
grep "^keyboard_enabled" "$HOME/user/config/sdl2-config.ini"
NRO="$HOME/workspace/urban-reign-novo/entrega-jogo/urban.nro"
sha256sum "$NRO" | tee "$EV/nro-sha256.txt"
md5sum "$NRO" | tee "$EV/nro-md5.txt"
cp "$HOME/workspace/urban-reign-novo/eden-menu3/xkey.py" /tmp/xkey.py
pkill Xvfb 2>/dev/null; sleep 1
Xvfb :99 -screen 0 1280x720x24 >"$EV/xvfb.log" 2>&1 &
XVFB=$!
sleep 2
export DISPLAY=:99 XDG_RUNTIME_DIR=/tmp/xdg-eden
mkdir -p /tmp/xdg-eden
echo "inicio $(date -Is) avail_kb=$(awk '/MemAvailable/{print $2}' /proc/meminfo)" | tee "$EV/monitor2.log"
( echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec env SHARUN_ALLOW_SYS_VKICD=1 VK_DRIVER_FILES=/home/hatch/workspace/proactivity/urban-reign-switch/emu-verificacao-20261217/destravar/mesa-extract/usr/share/vulkan/icd.d/lvp_icd.json LD_LIBRARY_PATH=/home/hatch/workspace/proactivity/urban-reign-switch/emu-verificacao-20261217/destravar/mesa-extract/usr/lib/x86_64-linux-gnu timeout -k 5 2400 "$EDEN" -f "$NRO" ) >"$EV/eden-stdout2.log" 2>&1 &
EPID=$!
echo "eden_pid=$EPID xvfb_pid=$XVFB" >> "$EV/monitor2.log"
T0=$(date +%s); echo "$T0" > "$EV/t0.txt"
shot() { ffmpeg -y -loglevel error -f x11grab -video_size 1280x720 -i :99 -frames:v 1 "$EV/frame-$1.png" && echo "shot $1 t=$(( $(date +%s)-T0 ))s" >> "$EV/monitor2.log"; }
NEXTSHOT=20
while kill -0 "$EPID" 2>/dev/null; do
  sleep 5
  T=$(( $(date +%s)-T0 ))
  AVAIL=$(awk '/MemAvailable/{print $2}' /proc/meminfo)
  echo "t=${T}s avail_kb=$AVAIL" >> "$EV/monitor2.log"
  if [ "$AVAIL" -lt 51200 ]; then echo "MemAvailable<50MB: matando eden" | tee -a "$EV/monitor2.log"; kill "$EPID" 2>/dev/null; break; fi
  if [ "$T" -ge "$NEXTSHOT" ]; then shot "t$T"; NEXTSHOT=$((NEXTSHOT+20)); fi
  [ "$T" -gt 2390 ] && break
done
wait "$EPID"; RC=$?
echo "eden exit=$RC parede=$(( $(date +%s)-T0 ))s fim $(date -Is)" | tee -a "$EV/monitor2.log"
cp "$SD/urban.log" "$EV/urban2.log" 2>/dev/null
cp "$SD/present.ppm" "$EV/present2.ppm" 2>/dev/null
kill "$XVFB" 2>/dev/null
chmod u+w "$HOME/user/config/sdl2-config.ini" 2>/dev/null
ls -lh "$EV" | tail -5
