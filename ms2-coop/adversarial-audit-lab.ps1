# adversarial-audit-lab.ps1 -- adversarial rig suite verifying lifecycle, echo,
# peer-mute recovery, puppet re-summon baseline, real party wipe + respawn, and
# sound-on stability (MS2_SOUND=1) in one rig session.
#   .\ms2-coop\adversarial-audit-lab.ps1 [-Tag name] [-SaveNum 5] [-NoStart]
param(
    [string]$Tag = 'adv_audit',
    [int]$SaveNum = 5,
    [int]$BootWait = 240,
    [switch]$NoStart
)
$ErrorActionPreference = 'Continue'
$rig  = Join-Path $PSScriptRoot 'rig.ps1'
$logA = 'G:\Games\_MS2-new-a\MortalShell2\Binaries\Win64\ms2coop-native.log'
$logB = 'G:\Games\_MS2-new-b\MortalShell2\Binaries\Win64\ms2coop-native.log'
$syncA = 'G:\Games\_MS2-new-a\MortalShell2\Binaries\Win64\coop\sync.txt'
$syncB = 'G:\Games\_MS2-new-b\MortalShell2\Binaries\Win64\coop\sync.txt'
$camp  = '235749 -153899 -39616'     # Brigand camp (real enemies)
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

$env:MS2_SOUND = '1'
try {
    if (-not $NoStart) { & $rig -Action start -SaveNum $SaveNum -BootWait $BootWait -Tag $Tag }

    # ---- 1. Sound-on boot + foley/capsule configured
    Write-Host "`n=== 1. Sound-on boot & puppet foley ==="
    $foleyA = (Get-Content $logA | Select-String -Pattern 'puppet_plus: configured puppet .*capsule=1 foley=1').Count
    $foleyB = (Get-Content $logB | Select-String -Pattern 'puppet_plus: configured puppet .*capsule=1 foley=1').Count
    Write-Host "  foley configured: A=$foleyA B=$foleyB"
    $results['boot: A foley+capsule configured (sound on)'] = $foleyA -gt 0
    $results['boot: B foley+capsule configured (sound on)'] = $foleyB -gt 0

    # ---- 2. Puppet destroyed mid-session: re-summon + re-arm + 0 phantom damage
    Write-Host "`n=== 2. Puppet destroy -> re-summon + baseline reset ==="
    $pupLine = Get-Content $logB | Select-String -Pattern 'puppet ready: BP_PlayerCharacter_C .*\.(BP_PlayerCharacter_C_\d+_\d+)' | Select-Object -Last 1
    $pup = if ($pupLine) { $pupLine.Matches[0].Groups[1].Value } else { '' }
    Write-Host "  B puppet: $pup"
    $mA = Mark $logA; $mB = Mark $logB
    Cmd '' 'areasweep BP_PlayerCharacter' 'areasweep' 3
    Cmd '' "areaprop $pup call K2_DestroyActor" 'areaprop' 3
    Start-Sleep -Seconds 20
    $lost  = Since $logB $mB 'puppet lost in Phase::Sync'
    $ready = Since $logB $mB 'puppet ready:'
    $weap  = Since $logB $mB 'peer weapons -> [1-9]'
    $phantom = Since $logB $mB 'peer body took'
    Write-Host "  B: lost=$($lost.Count) ready=$($ready.Count) weap=$($weap.Count) phantom_pd=$($phantom.Count)"
    $results['puppet: loss detected'] = $lost.Count -gt 0
    $results['puppet: re-summoned'] = $ready.Count -gt 0
    $results['puppet: weapons re-applied'] = $weap.Count -gt 0
    $results['puppet: 0 phantom damage on re-summon'] = $phantom.Count -eq 0

    # ---- 3. Travel to Brigand camp + echo suppression + peer-mute recovery
    Write-Host "`n=== 3. Travel to camp (no echo) + peer-mute EAB recovery ==="
    $mA = Mark $logA; $mB = Mark $logB
    Cmd "tp $camp" '' 'tp |R16-PORTAL|followed peer' 25
    Start-Sleep -Seconds 10
    $echoB = Since $logB $mB 'beacon: guest fast-travel landing|R16-PORTAL\] guest (portal/drop jump|one-way drop)'
    Write-Host "  B echo count after A travel: $($echoB.Count)"
    $results['travel: no echo back from follower'] = $echoB.Count -eq 0

    $mA = Mark $logA; $mB = Mark $logB
    Cmd 'partbtest eab timestop' '' 'eab timestop|ENEMYABL' 6
    Start-Sleep -Seconds 3
    Cmd '' 'partbtest peer_mute 7' 'peer_mute|peer silent|ENEMYABL' 8
    $silentUndo = Since $logB $mB 'cleared .*peer silent'
    Cmd 'partbtest eab clear' '' 'eab clear|ENEMYABL' 4
    Write-Host "  B silent undo lines: $($silentUndo.Count)"
    $results['peer-mute: enemy TimeStop undone cleanly'] = $silentUndo.Count -gt 0

    # ---- 4. Real party wipe -> respawn -> both back in Phase::Sync with puppet
    Write-Host "`n=== 4. Real party wipe + respawn recovery ==="
    $mA = Mark $logA; $mB = Mark $logB
    Cmd 'die' 'die' 'PARTY WIPE|COOP DEATH|die:' 15
    $syncOkA = $false; $syncOkB = $false
    for ($w = 0; $w -lt 15; ++$w) {
        Start-Sleep -Seconds 6
        $sA = Get-Content $syncA -Raw -ErrorAction SilentlyContinue
        $sB = Get-Content $syncB -Raw -ErrorAction SilentlyContinue
        $syncOkA = ($sA -match 'phase=sync') -and ($sA -match 'ready=1') -and ($sA -match 'peerready=1')
        $syncOkB = ($sB -match 'phase=sync') -and ($sB -match 'ready=1') -and ($sB -match 'peerready=1')
        if ($syncOkA -and $syncOkB) { break }
    }
    $wipeA = Since $logA $mA 'PARTY WIPE|case 1'
    $wipeB = Since $logB $mB 'PARTY WIPE|case 1'
    Write-Host "  wipe lines: A=$($wipeA.Count) B=$($wipeB.Count) | post-wipe sync: A=$syncOkA B=$syncOkB"
    $results['wipe: party wipe triggered'] = ($wipeA.Count -gt 0) -or ($wipeB.Count -gt 0)
    $results['wipe: A recovered to sync+ready+peer'] = $syncOkA
    $results['wipe: B recovered to sync+ready+peer'] = $syncOkB

    # ---- 5. Zero faults & zero TextToString disablement across entire run
    foreach ($pair in @(@('A', $logA), @('B', $logB))) {
        $crash = (Get-Content $pair[1] | Select-String -Pattern 'EXCEPTION|guarded fault|access violation|Conv_TextToString.*fault').Count
        Write-Host ("[{0}] faults={1}" -f $pair[0], $crash)
        $results["no faults ($($pair[0]))"] = $crash -eq 0
    }
}
finally {
    Write-Host "`n=== SUMMARY ==="
    $pass = 0; $fail = 0
    foreach ($k in $results.Keys) {
        if ($results[$k]) { ++$pass } else { ++$fail }
        Write-Host ("{0,-46} {1}" -f $k, $(if ($results[$k]) { 'PASS' } else { 'FAIL' }))
    }
    Write-Host ("TOTAL: {0}/{1} PASS" -f $pass, ($pass + $fail))
    if (-not $NoStart) { & $rig -Action stop }
}
