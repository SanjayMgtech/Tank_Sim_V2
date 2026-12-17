# One-command performance benchmark (desktop).
#
#   powershell -NoProfile -File Tools\Bench\bench.ps1 [-Label baseline] [-Frames 5400] [-Res 1920x1080]
#
# Runs WarZone standalone with two AI troops fighting (6 tanks) and records gameplay frames with Unreal's
# CSV profiler. Capture starts only once the map is loaded: the profiler waits for the CSV event
# "Cmd: flushlog", which the engine emits when it runs the -ExecCmds marker on the first game tick.
# It stops after -Frames frames and the game quits by itself (-ExitAfterCsvProfiling). Then a ~10-line
# summary is printed and kept in Saved\Profiling\Bench\<Label>.txt for comparing runs.
#
# Heat: ONE run at a time, editor closed, fixed length. Refuses to start while UnrealEditor is running.
param(
    [string]$Label = "run",
    [int]$Frames = 5400,          # ~90 s at 60 fps
    [string]$Res = "1920x1080",
    [int]$SkipSeconds = 10,       # dropped from the start of the capture: AI spawn + settling
    [int]$TimeoutSeconds = 480
)
$ErrorActionPreference = "Stop"
$Root    = "C:\Projects\Tank_Sim_V2"
$Editor  = "C:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor.exe"
$CsvDir  = Join-Path $Root "Saved\Profiling\CSV"
$OutDir  = Join-Path $Root "Saved\Profiling\Bench"
$Log     = Join-Path $Root "Saved\Logs\Bench.log"
New-Item -ItemType Directory -Force $OutDir | Out-Null

if (Get-Process UnrealEditor -ErrorAction SilentlyContinue) {
    Write-Output "An UnrealEditor process is running - close it first (one heavy process at a time)."; exit 1
}

$W, $H = $Res.Split("x")
$Started = Get-Date
# Two troops facing each other at basic difficulty so the fight lasts. Uncapped frame rate, no vsync:
# the numbers show real cost, not the monitor's refresh rate.
$ArgLine = @(
    "`"$Root\VAGANAM.uproject`""
    "/Game/TankSimulation/Maps/WarZone?TSBench=1?TSAutoAI=6000,-1985,180,3,line,opfor,basic;0,-1985,0,3,line,A,basic?TSAutoAIDelay=3"
    "-game -nohmd -windowed -resx=$W -resy=$H -nosound"
    "-csvStartOnEvent=`"Cmd: flushlog`" -csvCaptureOnEventFrameCount=$Frames -csvGpuStats -csvCompression=0 -ExitAfterCsvProfiling"
    "-ExecCmds=`"t.MaxFPS 0,r.VSync 0,flushlog`""
    "-log -abslog=`"$Log`""
) -join " "

$Proc = Start-Process -FilePath $Editor -ArgumentList $ArgLine -PassThru
if (-not $Proc.WaitForExit($TimeoutSeconds * 1000)) {
    Write-Output "Timed out after $TimeoutSeconds s - closing the benchmark window."
    $Proc.CloseMainWindow() | Out-Null
    if (-not $Proc.WaitForExit(60000)) { Write-Output "Still running after close - close it by hand." }
}

$Csv = Get-ChildItem $CsvDir -Filter *.csv -ErrorAction SilentlyContinue |
    Where-Object { $_.LastWriteTime -gt $Started } | Sort-Object LastWriteTime | Select-Object -Last 1
if (-not $Csv) { Write-Output "No CSV written - see $Log"; exit 1 }

$Summary = & node (Join-Path $Root "Tools\Bench\summarize.js") $Csv.FullName $SkipSeconds $Label $Res
$Summary | Tee-Object -FilePath (Join-Path $OutDir "$Label.txt")
