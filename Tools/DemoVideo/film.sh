#!/bin/bash
# film.sh <folder> [every] [shots]   Films into Saved/DemoVideo/<folder>. Notes: Docs/claude/demo-video.md
#   film.sh full                 all shots, 1080p, 60 pictures a second (about 30 minutes)
#   HZ=30 RX=960 RY=540 film.sh try 45 pivot,road      quick look: every 45th picture of two shots
#   film.sh sounds               exports the engine loops (once)
export MSYS_NO_PATHCONV=1; P=$(cd "$(dirname "$0")/../.." && pwd -W); UE="C:/Program Files/Epic Games/UE_5.7/Engine/Binaries/Win64"; mkdir -p "$P/Saved/DemoVideo"
if [ "$1" = sounds ]; then timeout 300 "$UE/UnrealEditor-Cmd.exe" "$P/VAGANAM.uproject" -run=pythonscript "-script=$P/Tools/DemoVideo/sounds.py" -nullrhi -unattended -nosplash > /dev/null 2>&1; ls -la "$P/Saved/DemoVideo/snd"; exit; fi
export OUT=$1 EVERY=${2:-1} ONLY=$3 HZ=${HZ:-60}; L="$P/Saved/DemoVideo/$1.log"
timeout ${LIMIT:-2700} "$UE/UnrealEditor.exe" "$P/VAGANAM.uproject" "/Game/TankSimulation/Maps/Sumerpur?TSTank=t72?TSAutoTeam=A?TSAutoRole=Driver?TSAutoStart=1" -game -RenderOffscreen -windowed -ForceRes -ResX=${RX:-1920} -ResY=${RY:-1080} -nohmd -nosound -unattended -nosplash -UseFixedTimeStep -FPS=$HZ "-ExecCmds=t.MaxFPS 0,DisableAllScreenMessages,py $P/Tools/DemoVideo/shoot.py" "-abslog=$L" > /dev/null 2>&1
echo "exit $?"; grep -aE "VID |Fatal" "$L" | sed 's/.*VID/VID/' | cut -c1-200
