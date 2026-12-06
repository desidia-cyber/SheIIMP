# portal-fix-lab.ps1 -- rig drill for [R18-PORTALFIX] (partner portal/drop follow) and the
# puppet re-summon path.  User log 2026-12-06: a hub lift ride and plain falls were sent
# as portal jumps every 0.5 s and the two players pulled each other down the shaft and
# through an unstreamed dungeon.
#   .\ms2-coop\portal-fix-lab.ps1 [-Tag name] [-SaveNum 5] [-NoStart] [-Skip lift,tp,fall,puppet]
# A = host, B = guest.
param(
    [string]$Tag = 'portal_fix',
    [int]$SaveNum = 5,
    [int]$BootWait = 240,
    [string[]]$Skip = @(),
    [switch]$NoStart
)
$ErrorActionPreference = 'Continue'
$rig = Join-Path $PSScriptRoot 'rig.ps1'
$logA = 'G:\Games\_MS2-new-a\MortalShell2\Binaries\Win64\ms2coop-native.log'
$logB = 'G:\Games\_MS2-new-b\MortalShell2\Binaries\Win64\ms2coop-native.log'
$hubLiftA = '38086 -134364 -42420'          # BP_HubLift_C cabin (floor 0), save 5 hub
$fcFloor  = '90451 -124518 -46548'          # TombZone entrance, >1200 uu from any beacon (the FC floor
                                            # is next to one: that tp went the beacon fast-travel way)
$hubHigh  = '49000 -134200 -36200'          # ~6000 uu above the save-5 hub spawn
$results = [ordered]@{}

function Cmd([string]$a, [string]$b, [string]$pat, [int]$wait) {
    $p = @{ Action = 'cmd'; WaitSec = $wait }
    if ($a) { $p['A'] = $a }
    if ($b) { $p['B'] = $b }
    if ($pat) { $p['Pattern'] = $pat }
    & $rig @p
}
function Mark([string]$path) { (Get-Content $path -ErrorAction SilentlyContinue).Count }
function Since([string]$path, [int]$from, [string]$pat) {
    @(Get-Content $path -ErrorAction SilentlyContinue | Select-Object -Skip $from | Select-String -Pattern $pat | ForEach-Object { $_.Line })
}
function Show([string]$who, [string[]]$lines, [int]$n = 4) { $lines | Select-Object -First $n | ForEach-Object { Write-Host "  ${who}: $_" } }

try {
    if (-not $NoStart) { & $rig -Action start -SaveNum $SaveNum -BootWait $BootWait -Tag $Tag }

    # ---- 1. hub lift ride: must never be sent as a portal jump
    if ($Skip -notcontains 'lift') {
        Write-Host "`n=== 1. hub lift ride (A on the cabin) ==="
        Cmd "tp $hubLiftA" '' 'tp ' 12
        $mA = Mark $logA; $mB = Mark $logB
        Cmd 'lifttest' '' 'lifttest|PASS lift' 30
        $sentA = Since $logA $mA 'R16-PORTAL\] host (portal/drop jump|one-way drop)'
        $pullB = Since $logB $mB 'R16-PORTAL\] followed peer'
        $ride  = Since $logA $mA 'lifttest ActivateLift'
        Show 'A' $ride 1; Show 'A' $sentA; Show 'B' $pullB
        $results['lift ride: A sends no portal'] = $sentA.Count -eq 0
        $results['lift ride: B not pulled'] = $pullB.Count -eq 0
        # riding must be recognised as such, not merely stopped by the 1 s rule
        $syncA = 'G:\Games\_MS2-new-a\MortalShell2\Binaries\Win64\coop\sync.txt'
        $ps = Select-String -Path $syncA -Pattern 'pskip:(\d+)/' | Select-Object -First 1
        $rideN = if ($ps) { [int]$ps.Matches[0].Groups[1].Value } else { 0 }
        Write-Host "  A: pskip ride=$rideN"
        $results['lift ride: seen as riding'] = (Since $logA $mA 'not kept').Count -eq 0 -and $rideN -gt 0
    }

    # ---- 2. plain teleport: still pulls the partner, once
    if ($Skip -notcontains 'tp') {
        Write-Host "`n=== 2. plain teleport (B to the TombZone entrance) ==="
        $mA = Mark $logA; $mB = Mark $logB
        Cmd '' "tp $fcFloor" 'tp |R16-PORTAL' 25
        Start-Sleep -Seconds 8
        $sentB = Since $logB $mB 'R16-PORTAL\] guest portal/drop jump'
        $folA  = Since $logA $mA 'R16-PORTAL\] followed peer'
        $echoA = Since $logA $mA 'R16-PORTAL\] host (portal/drop jump|one-way drop)'
        Show 'B' $sentB; Show 'A' $folA; Show 'A' $echoA
        $results['tp: B sends the jump (+ the tomb entry it lands on)'] = $sentB.Count -ge 1
        $results['tp: A follows each, no extra'] = $folA.Count -eq $sentB.Count
        $results['tp: no echo from A'] = $echoA.Count -eq 0
    }

    # ---- 3. long fall: one send on landing, no per-sample pulls, no ping-pong
    if ($Skip -notcontains 'fall') {
        Write-Host "`n=== 3. 6000 uu fall (A dropped above the hub, B at FC) ==="
        $mA = Mark $logA; $mB = Mark $logB
        Cmd "tp $hubHigh" '' 'tp |R16-PORTAL' 30
        Start-Sleep -Seconds 15
        $allA = Since $logA $mA 'R16-PORTAL'
        $sentA = Since $logA $mA 'R16-PORTAL\] host portal/drop jump'
        $landA = Since $logA $mA 'one-way drop landed'
        $folB  = Since $logB $mB 'R16-PORTAL\] followed peer'
        $echoB = Since $logB $mB 'R16-PORTAL\] guest (portal/drop jump|one-way drop)'
        Show 'A' $allA 6; Show 'B' $folB; Show 'B' $echoB
        $results['fall: A reports the landing'] = $landA.Count -ge 1
        $results['fall: A sends exactly 1 (landing)'] = $sentA.Count -eq 1
        $results['fall: B follows exactly once'] = $folB.Count -eq 1
        $results['fall: no echo from B'] = $echoB.Count -eq 0
    }

    # ---- 4. puppet destroyed mid-session: re-summoned AND re-armed
    if ($Skip -notcontains 'puppet') {
        Write-Host "`n=== 4. B's puppet destroyed -> re-summon ==="
        $pupLine = Get-Content $logB | Select-String -Pattern 'puppet ready: BP_PlayerCharacter_C .*\.(BP_PlayerCharacter_C_\d+_\d+)' | Select-Object -Last 1
        $pup = if ($pupLine) { $pupLine.Matches[0].Groups[1].Value } else { '' }
        Write-Host "  B puppet: $pup"
        $mB = Mark $logB
        Cmd '' 'areasweep BP_PlayerCharacter' 'areasweep' 3
        Cmd '' "areaprop $pup call K2_DestroyActor" 'areaprop' 3
        Start-Sleep -Seconds 25
        $lost = Since $logB $mB 'puppet lost in Phase::Sync'
        $ready = Since $logB $mB 'puppet ready:'
        $weap = Since $logB $mB 'peer weapons -> [1-9]'
        Show 'B' ($lost + $ready + $weap) 5
        $results['puppet: loss detected'] = $lost.Count -gt 0
        $results['puppet: re-summoned'] = $ready.Count -gt 0
        $results['puppet: weapons re-applied'] = $weap.Count -gt 0
    }

    foreach ($pair in @(@('A', $logA), @('B', $logB))) {
        $crash = (Get-Content $pair[1] | Select-String -Pattern 'EXCEPTION|guarded fault|access violation').Count
        Write-Host ("[{0}] faults={1}" -f $pair[0], $crash)
        $results["no faults ($($pair[0]))"] = $crash -eq 0
    }
}
finally {
    Write-Host "`n=== SUMMARY ==="
    foreach ($k in $results.Keys) { Write-Host ("{0,-36} {1}" -f $k, $(if ($results[$k]) { 'PASS' } else { 'FAIL' })) }
    if (-not $NoStart) { & $rig -Action stop }
}
