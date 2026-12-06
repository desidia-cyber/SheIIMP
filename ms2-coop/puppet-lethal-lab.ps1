# puppet-lethal-lab.ps1 -- rig drill for [R13-PUPLETHAL]: hits on the partner's puppet
# that take it to (near) zero must reach the partner (and kill it there), and the
# puppet itself must never die in our world.
#   .\ms2-coop\puppet-lethal-lab.ps1 [-Tag name] [-SaveNum 5] [-NoStart]
# A = host (its world holds B's puppet), B = guest (the "friend").
param(
    [string]$Tag = 'puppet_lethal',
    [int]$SaveNum = 5,
    [int]$BootWait = 240,
    [switch]$NoStart
)
$ErrorActionPreference = 'Continue'
$rig = Join-Path $PSScriptRoot 'rig.ps1'
$logA = 'G:\Games\_MS2-new-a\MortalShell2\Binaries\Win64\ms2coop-native.log'
$logB = 'G:\Games\_MS2-new-b\MortalShell2\Binaries\Win64\ms2coop-native.log'
$camp = '235749 -153899 -39616'          # Brigand camp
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

try {
    if (-not $NoStart) { & $rig -Action start -SaveNum $SaveNum -BootWait $BootWait -Tag $Tag }

    # ---- 1. PuppetDamage lane: puppet written to 0.02 (old code dropped <= 0.05)
    # rig start turns on labgod 1 + labhp 5000: B (the friend) needs real health
    # here, or labgod refills it and enemy hits are < 1 % of a 5000 bar
    Cmd '' 'labgod 0' 'labgod' 2
    Cmd '' 'labhp 75' 'labhp' 3
    Write-Host "`n=== 1. near-zero hit, PuppetDamage lane ==="
    Cmd '' 'selfhp 1.0' 'selfhp' 3
    $mA = Mark $logA; $mB = Mark $logB
    Cmd 'pdtest 0.02' '' 'pdtest|peer body took' 4
    Pause-Rig 2
    $results['near-zero hit sent (A)'] = (Since $logA $mA 'peer body took 0\.9\d\d damage').Count -gt 0
    $results['near-zero hit applied (B)'] = (Since $logB $mB 'hit on us by the peer.s enemy: 1\.000 -> 0\.0').Count -gt 0
    Cmd '' 'selfhp 1.0' 'selfhp' 3

    # ---- 2. hit-hook lane, simulated: B at 0.2, a 0.5 hit on the puppet
    Write-Host "`n=== 2. lethal hit, hit-hook lane (simulated) ==="
    Cmd '' 'selfhp 0.2' 'selfhp' 6            # body sync carries 0.2 to A's puppet baseline
    $mA = Mark $logA; $mB = Mark $logB
    Cmd 'pdtest hit 0.5' '' 'pdtest hit|peer body took' 4
    Pause-Rig 3
    $results['lethal hit sent, puppet alive (A)'] = ((Since $logA $mA 'LETHAL for the friend').Count -gt 0) -and ((Since $logA $mA 'pdtest hit 0\.500: armed=1 base=0\.2\d\d puppet now 0\.2\d\d dead=0').Count -gt 0)
    $results['friend killed by it (B)'] = (Since $logB $mB 'killed by the peer.s enemy: startDeath ok=true').Count -gt 0
    Pause-Rig 25        # B respawns
    Cmd '' 'selfhp 1.0' 'selfhp' 3

    # ---- 3. real enemies on the puppet at the Brigand camp, B low (informational)
    Write-Host "`n=== 3. real enemy hits on the puppet ==="
    Cmd "tp 238749 -153899 -39616" "tp $camp" 'tp ' 12
    Cmd '' 'selfhp 0.15' 'selfhp' 3
    $mA = Mark $logA; $mB = Mark $logB
    Pause-Rig 40
    $realHits = Since $logA $mA 'peer body took .*hit hook'
    $puppetDied = Since $logA $mA 'killed the puppet even at full health|peer body killed here'
    Write-Host ("A hook-lane puppet hits: {0}; B pd hits: {1}; B killed by pd: {2}" -f $realHits.Count,
        (Since $logB $mB 'hit on us by the peer').Count, (Since $logB $mB 'killed by the peer').Count)
    $realHits | Select-Object -First 4 | ForEach-Object { Write-Host "  $_" }
    if ($realHits.Count -gt 0) { $results['real enemy hit measured by hook (A)'] = $true }
    $results['puppet never died locally (A)'] = $puppetDied.Count -eq 0

    foreach ($pair in @(@('A', $logA), @('B', $logB))) {
        $L = Get-Content $pair[1]
        $crash = ($L | Select-String -Pattern 'EXCEPTION|guarded fault|access violation').Count
        Write-Host ("[{0}] faults={1}" -f $pair[0], $crash)
    }
}
finally {
    Write-Host "`n=== SUMMARY ==="
    foreach ($k in $results.Keys) { Write-Host ("{0,-40} {1}" -f $k, $(if ($results[$k]) { 'PASS' } else { 'FAIL' })) }
    if (-not $NoStart) { & $rig -Action stop }
}
