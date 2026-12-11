param(
    [Parameter(Mandatory)][string]$Rom,
    [string]$RetroArch = 'I:\juegos\RetroArch-Win64',
    [int[]]$InputAt = @(15),
    [int[]]$CaptureAt = @(20, 35),
    [int]$CloseAt = 45
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $RetroArch 'retroarch.exe'
$core = Join-Path $RetroArch 'cores\nxemu_libretro.dll'
$shots = Join-Path $RetroArch 'screenshots'
$out = Join-Path $repo 'build\retroarch-test'
New-Item -ItemType Directory -Path $out -Force | Out-Null
$log = Join-Path $out 'retroarch.log'
$cfg = Join-Path $out 'retroarch-test.cfg'
# Network RetroPad (55400) and network commands (55355) are enabled only for this session.
@'
network_remote_enable = "true"
network_remote_enable_user_p1 = "true"
network_remote_base_port = "55400"
network_cmd_enable = "true"
network_cmd_port = "55355"
'@ | Set-Content -LiteralPath $cfg -Encoding ASCII

$psi = [Diagnostics.ProcessStartInfo]::new()
$psi.FileName = $exe
$psi.WorkingDirectory = $RetroArch
$psi.UseShellExecute = $true
$psi.Arguments = '--verbose --log-file="' + $log + '" --appendconfig="' + $cfg + '" -L "' + $core + '" "' + $Rom + '"'
$p = [Diagnostics.Process]::Start($psi)
$sw = [Diagnostics.Stopwatch]::StartNew()

function Send-Rp([int]$id, [int]$state) {
    $b = [byte[]]::new(20)
    [BitConverter]::GetBytes([int32]1).CopyTo($b, 4)
    [BitConverter]::GetBytes([int32]$id).CopyTo($b, 12)
    [BitConverter]::GetBytes([uint16]$state).CopyTo($b, 16)
    $u = [Net.Sockets.UdpClient]::new()
    [void]$u.Send($b, $b.Length, '127.0.0.1', 55400)
    $u.Dispose()
}
function Send-Cmd([string]$s) {
    $u = [Net.Sockets.UdpClient]::new()
    $b = [Text.Encoding]::ASCII.GetBytes($s)
    [void]$u.Send($b, $b.Length, '127.0.0.1', 55355)
    $u.Dispose()
}
function Wait-Until([double]$seconds) { while ($sw.Elapsed.TotalSeconds -lt $seconds -and -not $p.HasExited) { Start-Sleep -Milliseconds 100 } }

$results = @()
$events = $InputAt + $CaptureAt + @($CloseAt) | Sort-Object -Unique
foreach ($t in $events) {
    Wait-Until $t
    if ($p.HasExited) { break }
    if ($t -in $InputAt) {
        1..60 | ForEach-Object { Send-Rp 8 1; Start-Sleep -Milliseconds 17 }
        Send-Rp 8 0
    }
    if ($t -in $CaptureAt) {
        $before = @{}
        Get-ChildItem $shots -Filter *.png -ErrorAction SilentlyContinue | ForEach-Object { $before[$_.FullName] = $_.LastWriteTimeUtc.Ticks }
        Send-Cmd 'SCREENSHOT'
        $deadline = [DateTime]::UtcNow.AddSeconds(3)
        $shot = $null
        while ([DateTime]::UtcNow -lt $deadline -and -not $shot) {
            Start-Sleep -Milliseconds 100
            $shot = Get-ChildItem $shots -Filter *.png -ErrorAction SilentlyContinue |
                Where-Object { -not $before.ContainsKey($_.FullName) -or $_.LastWriteTimeUtc.Ticks -gt [int64]$before[$_.FullName] } |
                Sort-Object LastWriteTime -Descending | Select-Object -First 1
        }
        Start-Sleep -Seconds 2
        $bytes = if ($shot) { (Get-Item -LiteralPath $shot.FullName).Length } else { 0 }
        $results += [pscustomobject]@{ At = $t; Path = $shot.FullName; Bytes = $bytes; Valid = ($bytes -ge 50000) }
    }
    if ($t -eq $CloseAt) { Send-Cmd 'CLOSE_CONTENT' }
}
$crashed = $p.HasExited -and $sw.Elapsed.TotalSeconds -lt $CloseAt
Start-Sleep -Seconds 5
if (-not $p.HasExited) { $p.CloseMainWindow() | Out-Null; Start-Sleep -Seconds 2 }
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
$results | Format-Table -AutoSize
[pscustomobject]@{ EarlyExit = $crashed; Exited = $p.HasExited; Log = $log } | Format-List

