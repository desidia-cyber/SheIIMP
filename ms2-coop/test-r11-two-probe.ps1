# test-r11-two-probe.ps1 -- boot host A + guest B on the LAN rig, link them, then run a
# command list against both clients.  No OS input: every verb goes through coop\cmd.txt.
#   -Cmds file lines:  "A: verb" / "B: verb" / "AB: verb" (both), "sleep N", "# comment",
#                      "echo text" (marker in both logs), "shot name" (both windows).
# Owner saves are copied to local\snapshots first and restored in finally.
param(
    [string]$GameA = "G:\Games\_MS2-new-a",
    [string]$GameB = "G:\Games\_MS2-new-b",
    [Parameter(Mandatory = $true)][string]$Cmds,
    [string]$SaveFile = "C:\Users\ALVIBO\.t3\userdata\providers\antigravity\ac0a3dfd6dddb20962cecff6ee5fe65e19d3923be20e52c5ab52ff877f7e4c32\antigravity-acp\brain\8a67115d-3544-4299-8254-a5b1d045d5bd\scratch\saves\Savegame #5.sav",
    [int]$BootWait = 150,
    [int]$LanPort = 47811,
    [string]$Tag = "r11_two",
    # [R13-SAVESLOT] -Slots: host plays WorldState_0, guest WorldState_1 (SAVESLOT.txt),
    # each seeded from its own file.  -KeepTestSaves leaves the test saves and ledgers in
    # place at the end; a later -Resume run boots from them (no seeding) and restores the
    # owner saves from -OwnerBackup when it ends.
    [string]$SaveFileB = "",
    [switch]$Slots,
    [switch]$KeepTestSaves,
    [switch]$Resume,
    [string]$OwnerBackup = ""
)
$ErrorActionPreference = 'Stop'


$coopA = Join-Path $GameA 'MortalShell2\Binaries\Win64\coop'
$coopB = Join-Path $GameB 'MortalShell2\Binaries\Win64\coop'
$saveDir = Join-Path $env:LOCALAPPDATA 'MortalShell2\Saved\SaveGames'
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$backupDir = "G:\Freespace\shell_coop\local\snapshots\saves-$stamp-$Tag"
$outDir = Join-Path "G:\Freespace\shell_coop\local\lab" "$stamp-$Tag"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$pA = $null; $pB = $null

function Stop-All {
    Get-Process | Where-Object { $_.ProcessName -match 'MortalShell2|CrashReportClient' -and ($_.Path -like 'G:\Games\_MS2-new-*' -or $_.Path -like 'G:\Games\_MS2-new-*') } | ForEach-Object { try { Stop-Process -Id $_.Id -Force } catch {} }
    Start-Sleep 2
}
function Sync([string]$coop, [string]$key) {
    $f = Join-Path $coop 'sync.txt'
    if (-not (Test-Path $f)) { return $null }
    try { foreach ($l in [IO.File]::ReadAllLines($f)) { if ($l.StartsWith("$key=")) { return $l.Substring($key.Length + 1) } } } catch {}
    return $null
}
function NLog([string]$game) { Join-Path $game 'MortalShell2\Binaries\Win64\ms2coop-native.log' }
function Grab([string]$game, [string]$pattern, [int]$last = 20) {
    $p = NLog $game
    if (-not (Test-Path $p)) { return @() }
    return @(Select-String -Path $p -Pattern $pattern -ErrorAction SilentlyContinue | Select-Object -Last $last | ForEach-Object { $_.Line })
}
function Cmd([string]$coop, [string]$text, [int]$waitSec = 2) {
    $f = Join-Path $coop 'cmd.txt'; $tmp = Join-Path $coop 'cmd.tmp'
    [IO.File]::WriteAllText($tmp, $text + "`n")
    for ($try = 0; $try -lt 5; $try++) { try { Move-Item -LiteralPath $tmp -Destination $f -Force; break } catch { Start-Sleep -Milliseconds 150 } }
    $due = (Get-Date).AddSeconds(12)
    # [IO.File]::Exists never throws: Test-Path raised "Access is denied" while the DLL
    # was deleting the file (r12_world5) and the terminating error killed the run.
    while ((Get-Date) -lt $due) { if (-not [IO.File]::Exists($f)) { break }; Start-Sleep -Milliseconds 200 }
    if ($waitSec -gt 0) { Start-Sleep $waitSec }
}
function Prep-Coop([string]$coop, [string]$id, [string]$role) {
    New-Item -ItemType Directory -Force -Path $coop | Out-Null
    $pats = if ($Resume) { @('out_*.txt', 'peer_*.txt') } else { @('out_*.txt', 'peer_*.txt', 'ws_ledger_*.txt') }
    foreach ($pat in $pats) { Get-ChildItem $coop -Filter $pat -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue }
    foreach ($f in 'probe.log', 'sync.txt', 'cmd.txt') { Remove-Item (Join-Path $coop $f) -Force -ErrorAction SilentlyContinue }
    [IO.File]::WriteAllText((Join-Path $coop 'playerid.txt'), $id)
    [IO.File]::WriteAllText((Join-Path $coop 'role.txt'), $role)
    [IO.File]::WriteAllText((Join-Path $coop 'AUTO_CONTINUE.txt'), "1")
    $slotFile = Join-Path $coop 'SAVESLOT.txt'
    if ($Slots) { [IO.File]::WriteAllText($slotFile, $(if ($role -eq 'host') { '0' } else { '1' })) }
    else { Remove-Item $slotFile -Force -ErrorAction SilentlyContinue }
}
function Start-Client([string]$gameDir) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = Join-Path $gameDir 'MortalShell2\Binaries\Win64\MortalShell2-Win64-Shipping.exe'
    # MS2_SOUND=1 keeps the audio device (some engine paths, e.g. cinematic sound
    # cues, behave differently under -nosound).
    $snd = if ($env:MS2_SOUND -eq '1') { '' } else { '-nosound' }
    $psi.Arguments = "MortalShell2 -windowed -ResX=1024 -ResY=576 $snd -nosplash -nocrashreport $env:MS2_EXTRA_ARGS"
    $psi.WorkingDirectory = $gameDir; $psi.UseShellExecute = $true
    return [System.Diagnostics.Process]::Start($psi)
}
function Alive { return (-not $pA.HasExited) -and (-not $pB.HasExited) }
function Stand-Together {
    Cmd $coopA "enemytp" 3
    $line = (Grab $GameA 'enemytp: (?!facing)' 1) -join ''
    Write-Host "  A: $line"
    $pos = Sync $coopA 'selfpos'
    if ($pos) { Cmd $coopB "tp $pos" 3 }
    Cmd $coopB "enemytp" 3
    Write-Host ("  B: " + ((Grab $GameB 'enemytp: (?!facing)' 1) -join ''))
}

$script:AtkIA = ''; $script:UseIA = ''
function Find-IA([string]$game, [string[]]$prefer) {
    $lines = (Grab $game 'ialist: ' 60) -join ' '
    $names = @([regex]::Matches($lines, '(IA_[A-Za-z0-9_]+)\(\d\)') | ForEach-Object { $_.Groups[1].Value } | Select-Object -Unique)
    foreach ($p in $prefer) { $hit = $names | Where-Object { $_ -match $p } | Select-Object -First 1; if ($hit) { return $hit } }
    return ''
}
function Attack([string]$coop, [int]$n = 3) {
    # lock on to the enemy enemytp faced (control rotation), swing, then toggle lock off
    Cmd $coop "inject IA_LockOn 0.1" 0; Start-Sleep -Milliseconds 600
    for ($i = 0; $i -lt $n; $i++) { Cmd $coop "inject $script:AtkIA 0.12" 0; Start-Sleep -Milliseconds 900 }
    Cmd $coop "inject IA_LockOn 0.1" 0; Start-Sleep -Milliseconds 400
}
Add-Type -Namespace Win32 -Name PW2 -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("user32.dll")]
public static extern bool PrintWindow(System.IntPtr hWnd, System.IntPtr hdcBlt, uint nFlags);
[System.Runtime.InteropServices.DllImport("user32.dll")]
public static extern bool GetWindowRect(System.IntPtr hWnd, out RECT lpRect);
[System.Runtime.InteropServices.DllImport("user32.dll")]
public static extern bool IsWindowVisible(System.IntPtr hWnd);
[System.Runtime.InteropServices.DllImport("user32.dll")]
public static extern uint GetWindowThreadProcessId(System.IntPtr hWnd, out uint lpdwProcessId);
public delegate bool EnumWindowsProc(System.IntPtr hWnd, System.IntPtr lParam);
[System.Runtime.InteropServices.DllImport("user32.dll")]
public static extern bool EnumWindows(EnumWindowsProc lpEnumFunc, System.IntPtr lParam);
[System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
public struct RECT { public int Left, Top, Right, Bottom; }
public static System.IntPtr FindMainWindow(uint pid) {
    System.IntPtr best = System.IntPtr.Zero;
    int bestArea = 0;
    EnumWindows((h, l) => {
        uint p; GetWindowThreadProcessId(h, out p);
        if (p != pid || !IsWindowVisible(h)) return true;
        RECT r; if (!GetWindowRect(h, out r)) return true;
        int area = (r.Right - r.Left) * (r.Bottom - r.Top);
        if (area > bestArea) { bestArea = area; best = h; }
        return true;
    }, System.IntPtr.Zero);
    return best;
}
'@
Add-Type -AssemblyName System.Drawing
# passive capture only (PrintWindow); no focus change, no input
function Shot($proc, [string]$name) {
    try {
        $proc.Refresh()
        $h = [Win32.PW2]::FindMainWindow([uint32]$proc.Id)
        if ($h -eq [IntPtr]::Zero) { $h = [IntPtr]$proc.MainWindowHandle }
        if ($h -eq [IntPtr]::Zero) { return }
        $r = New-Object Win32.PW2+RECT; [Win32.PW2]::GetWindowRect($h, [ref]$r) | Out-Null
        $w = $r.Right - $r.Left; $ht = $r.Bottom - $r.Top
        if ($w -le 0 -or $ht -le 0) { return }
        $bmp = New-Object System.Drawing.Bitmap $w, $ht
        $g = [System.Drawing.Graphics]::FromImage($bmp); $hdc = $g.GetHdc()
        [Win32.PW2]::PrintWindow($h, $hdc, 2) | Out-Null
        $g.ReleaseHdc($hdc); $g.Dispose()
        $path = Join-Path $outDir ("shot-{0}-{1}.png" -f (Get-Date -Format 'HHmmss'), $name)
        $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
        Write-Host "  shot: $path"
    } catch { Write-Host "  shot failed: $($_.Exception.Message)" }
}
function DlgOpen([string]$coop) { return ((Sync $coop 'dlg') -match '^me:1') }
function BossLine([string]$game) { return ((Grab $game 'bossdump: (?!n=)' 2) -join ' | ') }

$seeded = $false; $hadWs = $false
try {
    Write-Host "Output dir: $outDir"
    Stop-All
    if ($Resume) {
        if (-not $OwnerBackup -or -not (Test-Path $OwnerBackup)) { throw "-Resume needs -OwnerBackup <dir> from the first run" }
        $backupDir = $OwnerBackup; $seeded = $true; $hadWs = $true
        Write-Host "Resume: booting from the kept test saves; owner saves in $backupDir"
    } else {
        New-Item -ItemType Directory -Force -Path $backupDir | Out-Null
        if (Test-Path $saveDir) { Copy-Item (Join-Path $saveDir '*') $backupDir -Recurse -Force }
        $hadWs = Test-Path (Join-Path $saveDir 'WorldState_0.sav')
        Copy-Item $SaveFile (Join-Path $saveDir 'WorldState_0.sav') -Force; $seeded = $true
        if ($Slots) { Copy-Item $(if ($SaveFileB) { $SaveFileB } else { $SaveFile }) (Join-Path $saveDir 'WorldState_1.sav') -Force }
        Write-Host "Saves backed up to $backupDir; seeded test save"
    }

    Prep-Coop $coopA 'A' 'host'
    Prep-Coop $coopB 'B' 'guest'
    $pA = Start-Client $GameA
    # the guest starts only once the host is in the world: two clients loading at
    # once crashed the host inside steam_api64 (heap double free, 13:37 / 13:41 runs)
    $dlA = (Get-Date).AddSeconds($BootWait + 60)
    while ((Get-Date) -lt $dlA) {
        if ($pA.HasExited) { throw "Host exited during boot" }
        if ((Sync $coopA 'ready') -eq '1') { break }
        Start-Sleep 2
    }
    Start-Sleep 10
    $pB = Start-Client $GameB
    $deadline = (Get-Date).AddSeconds($BootWait + 90)
    while ((Get-Date) -lt $deadline) {
        if (-not (Alive)) { throw ("Client exited during boot: A={0} B={1}" -f $pA.HasExited, $pB.HasExited) }
        if ((Sync $coopA 'ready') -eq '1' -and (Sync $coopB 'ready') -eq '1') { break }
        Start-Sleep 2
    }
    Cmd $coopA "lanhost $LanPort" 2
    Cmd $coopB "lanjoin 127.0.0.1 $LanPort" 5
    $dl = (Get-Date).AddSeconds(40)
    while ((Get-Date) -lt $dl) {
        if ((Sync $coopA 'peerready') -eq '1' -and (Sync $coopB 'peerready') -eq '1' -and (Sync $coopA 'phase') -eq 'sync') { break }
        Start-Sleep 1
    }
    Write-Host ("Linked: A phase={0} peerready={1} | B phase={2} peerready={3}" -f (Sync $coopA 'phase'), (Sync $coopA 'peerready'), (Sync $coopB 'phase'), (Sync $coopB 'peerready'))
    Cmd $coopA "labgod 1" 0
    Cmd $coopB "labgod 1" 0
    foreach ($line in Get-Content $Cmds) {
        $l = $line.Trim()
        if (-not $l -or $l.StartsWith('#')) { continue }
        if (-not (Alive)) { Write-Host ("client EXITED: A={0} B={1}" -f $pA.HasExited, $pB.HasExited); break }
        if ($l -match '^sleep\s+([\d.]+)$') { Start-Sleep -Milliseconds ([int]([double]$Matches[1] * 1000)); continue }
        if ($l -match '^shot\s+(\S+)$') { Shot $pA ("A-" + $Matches[1]); Shot $pB ("B-" + $Matches[1]); continue }
        if ($l -match '^echo\s+(.*)$') { Write-Host "=== $($Matches[1])"; Cmd $coopA "info" 0; Cmd $coopB "info" 0; continue }
        if ($l -match '^(A|B|AB):\s*(.+)$') {
            $who = $Matches[1]; $verb = $Matches[2]
            if ($who -match 'A') { Cmd $coopA $verb 0 }
            if ($who -match 'B') { Cmd $coopB $verb 0 }
            Start-Sleep -Milliseconds 400
            continue
        }
        Write-Host "?? $l"
    }
    Start-Sleep 2
    Write-Host ("RESULT: alive A={0} B={1}" -f (-not $pA.HasExited), (-not $pB.HasExited))
} finally {
    foreach ($x in @(@('A', $GameA, $coopA), @('B', $GameB, $coopB))) {
        Copy-Item (NLog $x[1]) (Join-Path $outDir ("native_" + $x[0] + ".log")) -Force -ErrorAction SilentlyContinue
        Copy-Item (Join-Path $x[2] 'sync.txt') (Join-Path $outDir ("sync_" + $x[0] + ".txt")) -Force -ErrorAction SilentlyContinue
    }
    Stop-All
    Remove-Item (Join-Path $coopA 'AUTO_CONTINUE.txt') -Force -ErrorAction SilentlyContinue
    Remove-Item (Join-Path $coopB 'AUTO_CONTINUE.txt') -Force -ErrorAction SilentlyContinue
    if ($seeded -and $KeepTestSaves) {
        Write-Host "KEPT test saves + ledgers; owner saves are in $backupDir (pass -Resume -OwnerBackup `"$backupDir`")"
        $seeded = $false
    }
    Remove-Item (Join-Path $coopA 'SAVESLOT.txt') -Force -ErrorAction SilentlyContinue
    Remove-Item (Join-Path $coopB 'SAVESLOT.txt') -Force -ErrorAction SilentlyContinue
    if ($seeded) {
        # every save file the owner never had goes away (test slots, SpartaLastGood_<n>,
        # .bak copies); the rest is overwritten from the backup
        Get-ChildItem $saveDir -File -ErrorAction SilentlyContinue | Where-Object { -not (Test-Path (Join-Path $backupDir $_.Name)) } |
            ForEach-Object { Remove-Item $_.FullName -Force -ErrorAction SilentlyContinue }
        Copy-Item (Join-Path $backupDir '*') $saveDir -Recurse -Force
        Write-Host "Restored owner saves from $backupDir"
    }
    Write-Host "Logs: $outDir"
}
