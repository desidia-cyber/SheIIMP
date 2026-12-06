# late-stream-lab.ps1 -- rig drill for [R17-LATESTREAM]: a peer change to a lift, beacon or
# pressure plate whose actor is NOT streamed in on our side must be kept and applied once
# the actor streams in (it used to be dropped for good; a plate even echoed "released").
#   .\ms2-coop\late-stream-lab.ps1 [-Tag name] [-SaveNum 5] [-NoStart] [-Skip plate]
# A = host, B = guest.  Drill order keeps the two far apart before each change.
param(
    [string]$Tag = 'late_stream',
    [int]$SaveNum = 5,
    [int]$BootWait = 240,
    [string[]]$Skip = @(),
    [switch]$NoStart
)
$ErrorActionPreference = 'Continue'
$rig = Join-Path $PSScriptRoot 'rig.ps1'
$logA = 'G:\Games\_MS2-new-a\MortalShell2\Binaries\Win64\ms2coop-native.log'
$logB = 'G:\Games\_MS2-new-b\MortalShell2\Binaries\Win64\ms2coop-native.log'
$fcLift = '1194988109'                       # BP_FC_Elevator_C (BP_BlockoutLift_C_..._1194988109)
$fcPosA = '-884346 -102747 -21604'
$fcPosB = '-884946 -102747 -21604'
$beacon = '1927193312'                       # BP_LandingArea_Checkpoint_C, unlit in save 5
$bcPosA = '65587 -119344 -44212'
$bcPosB = '64987 -118744 -44212'
$tombA = '90451 -124518 -46548'               # TombZone entrance (selector 1270370051)
$tombB = '92168 -123835 -44928'
$results = [ordered]@{}

function Cmd([string]$a, [string]$b, [string]$pat, [int]$wait) {
    $p = @{ Action = 'cmd'; WaitSec = $wait }
    if ($a) { $p['A'] = $a }
    if ($b) { $p['B'] = $b }
    if ($pat) { $p['Pattern'] = $pat }
    & $rig @p
}
function Pause-Rig([int]$sec) { Start-Sleep -Seconds $sec }
function Mark([string]$path) { (Get-Content $path -ErrorAction SilentlyContinue).Count }
function Since([string]$path, [int]$from, [string]$pat) {
    @(Get-Content $path -ErrorAction SilentlyContinue | Select-Object -Skip $from | Select-String -Pattern $pat | ForEach-Object { $_.Line })
}
function Last([string[]]$lines) { if ($lines.Count) { $lines[-1] } else { '' } }
function EnterTomb([string]$who, [string]$pos) {
    if ($who -eq 'A') {
        Cmd "tp $pos" '' 'tp ' 25
        Cmd 'areasweep Entrance_Dungeon' '' 'areasweep: \[0\]' 3
        Cmd 'areacomp 1270370051 PreloadDungeonOverlap go' '' 'areacomp' 13
        Cmd 'areacomp 1270370051 TeleportDetection go' '' 'areacomp' 70
    } else {
        Cmd '' "tp $pos" 'tp ' 25
        Cmd '' 'areasweep Entrance_Dungeon' 'areasweep: \[0\]' 3
        Cmd '' 'areacomp 1270370051 PreloadDungeonOverlap go' 'areacomp' 13
        Cmd '' 'areacomp 1270370051 TeleportDetection go' 'areacomp' 70
    }
}

# The rig's `tp` reads as a fast travel / portal jump and pulls the partner along, which
# would stream everything in on both sides.  GUESTFT_OFF stops the host following the
# guest's jumps, PORTALSYNC_OFF the portal pull, so B (guest) moves and changes things
# while A (host) stays far away.  Both files are removed again at the end.
$coopDirs = @('G:\Games\_MS2-new-a\MortalShell2\Binaries\Win64\coop', 'G:\Games\_MS2-new-b\MortalShell2\Binaries\Win64\coop')
$switches = @('GUESTFT_OFF.txt', 'PORTALSYNC_OFF.txt')

try {
    foreach ($c in $coopDirs) { foreach ($f in $switches) { [IO.File]::WriteAllText((Join-Path $c $f), '1') } }
    if (-not $NoStart) { & $rig -Action start -SaveNum $SaveNum -BootWait $BootWait -Tag $Tag }

    # ---- 1. FC lift: B rides it while A is ~1 100 000 uu away, then A goes there
    if ($Skip -notcontains 'lift') {
        Write-Host "`n=== 1. FC lift ridden while not streamed in on A ==="
        Cmd '' "tp $fcPosB" 'tp ' 25
        Cmd '' 'areasweep Elevator' 'areasweep: \[0\]' 3
        $mA = Mark $logA; $mB = Mark $logB
        Cmd '' "areaprop $fcLift IsMoving AtTop" 'areaprop' 2
        Cmd '' "areaprop $fcLift call TriggerMovingActor TopLevelLever=0" 'partb: lift|areaprop' 5
        Pause-Rig 3
        $sent = Since $logB $mB 'partb: lift .*1194988109 starts -> \w+ \(sent\)'
        $kept = Since $logA $mA 'partb: peer kind=4 .*1194988109: not streamed in here -- kept'
        Write-Host "  B: $(Last $sent)"; Write-Host "  A: $(Last $kept)"
        $results['lift ride sent (B)'] = $sent.Count -gt 0
        $results['lift ride kept while unstreamed (A)'] = $kept.Count -gt 0
        Pause-Rig 40                                              # the ride ends on B
        $mB2 = Mark $logB
        Cmd '' "areaprop $fcLift IsMoving AtTop" 'areaprop' 2
        $bEnd = Last (Since $logB $mB2 'areaprop: BP_FC_Elevator_C.*AtTop=')
        Cmd "tp $fcPosA" '' 'tp |late-stream|partb: replayed' 30
        Pause-Rig 45                                              # settle + A's ride
        Cmd 'areasweep Elevator' '' 'areasweep: \[0\]' 3
        $mA2 = Mark $logA
        Cmd "areaprop $fcLift IsMoving AtTop" '' 'areaprop' 2
        $aEnd = Last (Since $logA $mA2 'areaprop: BP_FC_Elevator_C.*AtTop=')
        $applied = Since $logA $mA 'late-stream apply .*1194988109 kind=4'
        $echo = Since $logA $mA 'partb: lift .*1194988109 (starts|turned).*\(sent\)'
        Write-Host "  B end: $bEnd"; Write-Host "  A end: $aEnd"
        $results['lift applied late (A)'] = $applied.Count -gt 0
        $want = [regex]::Match($bEnd, 'AtTop=(\d)').Groups[1].Value
        $results['lift ends match (A vs B)'] = ($want -ne '') -and ($aEnd -match "IsMoving=0 AtTop=$want")
        $results['no lift echo back (A)'] = $echo.Count -eq 0
    }

    # ---- 2. beacon: B lights the checkpoint while A is far away
    if ($Skip -notcontains 'beacon') {
        Write-Host "`n=== 2. beacon lit while not streamed in on A ==="
        if ($Skip -notcontains 'lift') { Cmd 'tp 235749 -153899 -39616' '' 'tp ' 20 }   # A back to the camp
        Cmd '' "tp $bcPosB" 'tp ' 25
        Cmd '' 'areasweep LandingArea_Checkpoint' 'areasweep: \[0\]' 3
        $mA = Mark $logA; $mB = Mark $logB
        Cmd '' "areaprop $beacon face 120" 'areaprop' 2
        Cmd '' 'inject IA_Interact_Down 2.5' 'inject|beacon:' 12
        if ((Since $logB $mB 'beacon: lit locally').Count -eq 0) {
            Write-Host '  (real hold did not report a light -- calling SetUnlocked + Cleanse on B)'
            Cmd '' "areaprop $beacon call SetUnlocked TriggerNotify=1" 'areaprop' 2
            Cmd '' "areaprop $beacon call Cleanse" 'areaprop|beacon:' 6
        }
        Pause-Rig 4
        $now = Since $logA $mA 'beacon: synced (SetUnlocked|Cleanse).*1927193312'
        $kept = Since $logA $mA 'beacon: peer lit .*1927193312: not streamed in here -- kept'
        Write-Host ("  A right away: synced={0} kept={1}" -f $now.Count, $kept.Count)
        Cmd "tp $bcPosA" '' 'tp |late-stream|beacon: synced' 30
        Pause-Rig 6
        Cmd 'areasweep LandingArea_Checkpoint' '' 'areasweep: \[0\]' 3
        $mA2 = Mark $logA
        Cmd "areaprop $beacon call IsCleansed" '' 'areaprop' 2
        Cmd "areaprop $beacon call GetIsUnlocked" '' 'areaprop' 2
        $lateA = Since $logA $mA 'late-stream apply: the peer lit .*1927193312'
        $state = Since $logA $mA2 'areaprop: .*1927193312 \. (IsCleansed|GetIsUnlocked)\(\) call=1 ret=1'
        if ($kept.Count -gt 0) {
            $results['beacon kept while unstreamed (A)'] = $true
            $results['beacon lit late (A)'] = $lateA.Count -gt 0
        } else {
            Write-Host '  (A found the beacon while far: beacons stay loaded, the old path applied it)'
        }
        $results['beacon lit on A in the end'] = $state.Count -ge 2
    }

    # ---- 3. tomb plate: B stands on it, A (outside, far) then enters
    if ($Skip -notcontains 'plate') {
        Write-Host "`n=== 3. tomb plate pressed while not streamed in on A ==="
        $mA = Mark $logA; $mB = Mark $logB
        EnterTomb 'B' $tombB
        Cmd '' 'areasweep PressurePlate' 'areasweep: \[0\]' 3
        Cmd '' 'areago nearest 120' 'partb: plate|areago' 6
        $pressB = Since $logB $mB 'partb: plate .*(pressed on first sight|pressed here) \(sent\)'
        Pause-Rig 3
        $keptA = Since $logA $mA 'partb: peer kind=1 val=\d on BP_PressurePlate.*kept'
        Since $logB $mB 'partb: plate' | ForEach-Object { Write-Host "  B: $_" }
        Write-Host "  A: $(Last $keptA)"
        $mA = Mark $logA; $mB = Mark $logB
        EnterTomb 'A' $tombA
        Pause-Rig 10
        $lateA = Since $logA $mA 'late-stream apply BP_PressurePlate'
        $echoA = Since $logA $mA 'partb: plate .*released here \(sent\)'
        $closeB = Since $logB $mB 'replayed BP_PressurePlateOpenDoor_C::CloseWall'
        Since $logA $mA 'late-stream|partb: plate|replayed BP_Press' | Select-Object -First 6 | ForEach-Object { Write-Host "  A: $_" }
        if ($keptA.Count -gt 0) {
            $results['plate kept while unstreamed (A)'] = $true
            $results['plate applied late (A)'] = $lateA.Count -gt 0
        } else {
            Write-Host '  (A did not log a kept plate: no press was sent, or the plate was streamed in on A)'
        }
        $results['no "released" echo from A'] = $echoA.Count -eq 0
        $results["B's wall not closed by A"] = $closeB.Count -eq 0
    }

    foreach ($pair in @(@('A', $logA), @('B', $logB))) {
        $crash = (Get-Content $pair[1] | Select-String -Pattern 'EXCEPTION|guarded fault|access violation').Count
        Write-Host ("[{0}] faults={1}" -f $pair[0], $crash)
    }
}
finally {
    Write-Host "`n=== SUMMARY ==="
    foreach ($k in $results.Keys) { Write-Host ("{0,-42} {1}" -f $k, $(if ($results[$k]) { 'PASS' } else { 'FAIL' })) }
    if (-not $NoStart) { & $rig -Action stop }
    foreach ($c in $coopDirs) { foreach ($f in $switches) { Remove-Item (Join-Path $c $f) -Force -ErrorAction SilentlyContinue } }
}
