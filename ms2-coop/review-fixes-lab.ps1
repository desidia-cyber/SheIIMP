# review-fixes-lab.ps1 -- rig drill for the 2026-12-06 diff-review fixes.
# Boots the two-client rig (save 5, Hub), runs one drill per fix, prints a short
# PASS/FAIL summary and ALWAYS stops the rig (restores saves).
#   .\ms2-coop\review-fixes-lab.ps1 [-Tag name] [-SaveNum 5] [-NoStart]
# Drills: lift (wl only-streamed + fresh reconcile), Mether's Breath no re-grant,
# shop purchase queued while the shop is unloaded, eab undo on peer silence /
# clear on the same actor, portal baseline reset on world reset.
param(
    [string]$Tag = 'review_fixes',
    [int]$SaveNum = 5,
    [int]$BootWait = 240,
    [switch]$NoStart
)
$ErrorActionPreference = 'Continue'
$rig = Join-Path $PSScriptRoot 'rig.ps1'
$logA = 'G:\Games\_MS2-new-a\MortalShell2\Binaries\Win64\ms2coop-native.log'
$logB = 'G:\Games\_MS2-new-b\MortalShell2\Binaries\Win64\ms2coop-native.log'
$camp = '235749 -153899 -39616'          # Brigand camp (enemies, no shop)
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
function Pos([string]$path) {
    $l = Get-Content $path -Tail 4000 | Select-String -Pattern 'tp: |pos=' | Select-Object -Last 1
    return $l
}

try {
    if (-not $NoStart) { & $rig -Action start -SaveNum $SaveNum -BootWait $BootWait -Tag $Tag }

    # ---- 1. lift sync (regression for the wl change) -- first, Hub actors are loaded
    Write-Host "`n=== 1. lift ==="
    $mB = Mark $logB
    Cmd 'lifttest' '' 'lifttest|PASS lift|late-stream' 8
    $results['lift follows peer'] = (Since $logB $mB 'PASS lift').Count -gt 0

    # ---- 0. shop, still at the Hub (its shop handlers stream out once a player
    # leaves).  Real purchase A -> B (exercises the reflected TradeItem layout),
    # then the pending queue by injection: an unknown shop stays queued, and a
    # queued purchase for a loaded shop is applied by the 1 Hz flush.
    Write-Host "`n=== 0. shop ==="
    function ShopCount([string]$who) {
        $log = if ($who -eq 'A') { $logA } else { $logB }
        $m = Mark $log
        if ($who -eq 'A') { Cmd 'partbtest shop' '' 'partbtest shop:' 3 } else { Cmd '' 'partbtest shop' 'partbtest shop:' 3 }
        $l = Since $log $m 'partbtest shop: handlers=(\d+) withSave=(\d+)' | Select-Object -Last 1
        if ($l -match 'handlers=(\d+) withSave=(\d+)') { return @([int]$Matches[1], [int]$Matches[2]) }
        return @(-1, -1)
    }
    $a0 = ShopCount 'A'; $b0 = ShopCount 'B'
    Write-Host "hub: A handlers/withSave=$($a0 -join '/')  B=$($b0 -join '/')"
    $mA = Mark $logA; $mB = Mark $logB
    Cmd 'partbtest shop_buy' '' 'shop_buy|SHOPSYNC' 6
    $results['shop: A hook reads real item path'] = (Since $logA $mA 'SHOPSYNC\] local purchase .*item=/Game/Sparta/Items/Pickups/ID_FastTravel\.ID_FastTravel_C').Count -gt 0
    $results['shop: B applies real purchase'] = (Since $logB $mB 'SHOPSYNC\] (synced purchase .*ID_FastTravel|peer purchase seq \d+ shop=BP_ShopHandler\w+ queued)').Count -gt 0
    $mB = Mark $logB
    Cmd '' 'partbtest shop_inject missing' 'shop_inject|SHOPSYNC' 3
    Cmd '' 'partbtest shop_pending' 'shop_pending' 3
    $results['shop: unknown shop stays queued'] = ((Since $logB $mB 'Lab_C_missing queued').Count -gt 0) -and ((Since $logB $mB 'shop_pending: [1-9]\d* pending').Count -gt 0)
    $mA = Mark $logA
    Cmd 'partbtest shop_inject' '' 'shop_inject|SHOPSYNC' 4
    Cmd 'partbtest shop_pending' '' 'shop_pending' 2
    $results['shop: queued purchase applied by flush'] = ((Since $logA $mA 'SHOPSYNC\] synced purchase .*\(seq').Count -gt 0) -and ((Since $logA $mA 'shop_pending: 0 pending').Count -gt 0)

    # ---- 2. Mether's Breath: re-grant guard
    Write-Host "`n=== 2. Mether's Breath ==="
    $mB = Mark $logB
    Cmd '' 'partbtest mb_apply' 'mb_apply' 3
    Cmd '' 'partbtest mb_apply' 'mb_apply' 3
    $mbLines = Since $logB $mB 'partbtest mb_apply: stacks'
    $results["mb no re-grant"] = ($mbLines.Count -ge 2) -and (@($mbLines | Where-Object { $_ -match 'PASS' }).Count -eq $mbLines.Count) -and (@($mbLines | Select-Object -Last 1) -match 'PASS no re-grant')

    # ---- 4. eab: freeze on A -> applied on B; B mutes peer -> restored; resume -> reapplied; A clear -> cleared
    Write-Host "`n=== 4. enemy abilities ==="
    Cmd "tp $camp" "tp $camp" 'tp ' 12
    $mB = Mark $logB
    Cmd 'partbtest eab timestop' '' 'eab timestop|ENEMYABL' 4
    Cmd '' 'partbtest eab status' 'eab status|ENEMYABL' 2
    $applied1 = (Since $logB $mB 'ENEMYABL\] applied TimeStop').Count -gt 0
    $mB2 = Mark $logB
    Cmd '' 'partbtest peer_mute 7' 'peer_mute|ENEMYABL' 5
    Cmd '' 'partbtest eab status' 'eab status' 2
    $silent = (Since $logB $mB2 'cleared kind=1 .*peer silent').Count -gt 0
    $tdBack = (Since $logB $mB2 'eab status: .* td=1\.000').Count -gt 0
    Cmd '' 'partbtest eab status' 'peer lines resumed|ENEMYABL|eab status' 6
    $reapplied = (Since $logB $mB2 'ENEMYABL\] applied TimeStop').Count -gt 0
    $mB3 = Mark $logB
    Cmd 'partbtest eab clear' '' 'eab clear|ENEMYABL' 4
    Cmd '' 'partbtest eab status' 'eab status' 2
    $cleared = (Since $logB $mB3 'cleared kind=1 .*peer ended').Count -gt 0
    $results['eab applied on peer'] = $applied1
    $results['eab restored on peer silence'] = $silent -and $tdBack
    $results['eab reapplied on resume'] = $reapplied
    $results['eab cleared on same actor'] = $cleared

    # ---- 5. portal: world reset + far tp in the same tick must NOT send ptp; a plain far tp must
    Write-Host "`n=== 5. portal baseline ==="
    $mA = Mark $logA
    Cmd 'partbtest portal_reset 241749 -153899 -39400' '' 'portal_reset|R16-PORTAL' 4
    $noPtp = (Since $logA $mA 'R16-PORTAL\] host portal').Count -eq 0
    $mA = Mark $logA; $mB = Mark $logB
    Cmd 'tp 235749 -153899 -39400' '' 'R16-PORTAL' 8
    $ptp = (Since $logA $mA 'R16-PORTAL\] host portal').Count -gt 0
    $results['portal: no ptp after world reset'] = $noPtp
    $results['portal: real far jump still sends ptp'] = $ptp

    # ---- perf / errors
    foreach ($pair in @(@('A', $logA), @('B', $logB))) {
        $L = Get-Content $pair[1]
        $fo = ($L | Select-String -Pattern 'PROF slow FindObject').Count
        $crash = ($L | Select-String -Pattern 'EXCEPTION|guarded fault|access violation').Count
        Write-Host ("[{0}] FindObject_slow={1} faults={2}" -f $pair[0], $fo, $crash)
    }
}
finally {
    Write-Host "`n=== SUMMARY ==="
    foreach ($k in $results.Keys) { Write-Host ("{0,-40} {1}" -f $k, $(if ($results[$k]) { 'PASS' } else { 'FAIL' })) }
    if (-not $NoStart) { & $rig -Action stop }
}
