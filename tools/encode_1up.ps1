# Encodes one aerial video on 1up (Sandy's Windows PC) into the board's format and checks the result.
# Run it through tools/encode_1up.py, which prepends $Url, $Bytes (0 if unknown), $Name (file name with
# no extension), $Ext (the source extension, with the dot) and $Q, and pipes it to PowerShell over SSH.
# Nothing is copied to the PC. Prints one line "RESULT {json}".
#
# Output: D:\Projects\Waveshare\aerials\board-480\<Name>.mjpeg, 480x480, 20 fps, baseline MJPEG,
# yuvj420p, at most 300 s. The videos are for Sandy's personal use only: never publish, commit or
# upload them anywhere else.
$ErrorActionPreference = 'Continue'
$Bin = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages\Gyan.FFmpeg_Microsoft.Winget.Source_8wekyb3d8bbwe\ffmpeg-9.1-full_build\bin'
$Ffmpeg = Join-Path $Bin 'ffmpeg.exe'
$Ffprobe = Join-Path $Bin 'ffprobe.exe'
$Work = 'D:\desktop\aerials-work'
$Dest = 'D:\Projects\Waveshare\aerials\board-480'
$Cap = 300
$Fps = 20
$DlTimeout = 600
$FfTimeout = 600
$Vf = "crop='min(iw,ih)':'min(iw,ih)',scale=480:480:flags=lanczos,fps=20"
New-Item -ItemType Directory -Force -Path $Work | Out-Null
New-Item -ItemType Directory -Force -Path $Dest | Out-Null
$Src = Join-Path $Work ($Name + $Ext)
$Part = Join-Path $Work ($Name + '.mjpeg.part')
$Out = Join-Path $Dest ($Name + '.mjpeg')
$R = [ordered]@{ file = ($Name + '.mjpeg'); ok = $false; q = $Q }

function Done($reason) {
    if ($reason) { $R.reason = $reason }
    if (Test-Path -LiteralPath $Part) { Remove-Item -LiteralPath $Part }
    if (Test-Path -LiteralPath $Src) { Remove-Item -LiteralPath $Src }
    Write-Output ('RESULT ' + ($R | ConvertTo-Json -Compress))
}

Add-Type -TypeDefinition @"
public static class BoardJpgScan {
    public static long[] Scan(string path) {
        byte[] m = System.IO.File.ReadAllBytes(path);
        long soi = 0, sof0 = 0, c2 = 0, last = -1, maxf = 0;
        int n = m.Length;
        for (int i = 0; i + 2 < n; ) {
            if (m[i] == 0xFF && m[i+1] == 0xD8 && m[i+2] == 0xFF) {
                if (last >= 0 && i - last > maxf) maxf = i - last;
                last = i; soi++; i += 3;
            } else i++;
        }
        if (last >= 0 && n - last > maxf) maxf = n - last;
        for (int i = 0; i + 1 < n; ) { if (m[i] == 0xFF && m[i+1] == 0xC0) { sof0++; i += 2; } else i++; }
        for (int i = 0; i + 1 < n; i++) { if (m[i] == 0xFF && m[i+1] == 0xC2) { c2 = 1; break; } }
        return new long[] { soi, sof0, c2, n, maxf };
    }
}
"@

# Runs a program hidden at below normal priority. Kills that exact process if it runs past $timeoutSec.
function Run-Low($exe, $argline, $timeoutSec) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = $argline
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardError = $true
    $psi.RedirectStandardOutput = $true
    $p = [System.Diagnostics.Process]::Start($psi)
    try { $p.PriorityClass = 'BelowNormal' } catch {}
    $errTask = $p.StandardError.ReadToEndAsync()
    $outTask = $p.StandardOutput.ReadToEndAsync()
    if (-not $p.WaitForExit([int]($timeoutSec * 1000))) {
        try { $p.Kill() } catch {}
        [void]$p.WaitForExit(15000)
        return @{ code = -999; out = ''; err = "timeout after $timeoutSec s" }
    }
    $p.WaitForExit()
    return @{ code = $p.ExitCode; out = $outTask.Result; err = $errTask.Result }
}

$sw = [System.Diagnostics.Stopwatch]::StartNew()
if (Test-Path -LiteralPath $Src) { Remove-Item -LiteralPath $Src }
$ok = $false
for ($a = 1; $a -le 2; $a++) {
    $c = Run-Low 'C:\Windows\System32\curl.exe' ('--fail -L -sS -C - --connect-timeout 30 --max-time ' + $DlTimeout + ' --speed-limit 20000 --speed-time 90 -o "' + $Src + '" "' + $Url + '"') ($DlTimeout + 30)
    $size = 0; if (Test-Path -LiteralPath $Src) { $size = (Get-Item -LiteralPath $Src).Length }
    if ($c.code -eq 0 -and ($Bytes -le 0 -or $size -eq $Bytes)) { $ok = $true; break }
    $R.download_errors = "$($R.download_errors) attempt $a curl $($c.code) $($c.err.Trim()) size $size/$Bytes;"
    if ($Bytes -gt 0 -and $size -gt $Bytes) { Remove-Item -LiteralPath $Src }
}
if (-not $ok) { Done 'download failed after 2 attempts'; return }
$R.download_s = [math]::Round($sw.Elapsed.TotalSeconds, 1)
$R.source_bytes = (Get-Item -LiteralPath $Src).Length

$d = Run-Low $Ffprobe ('-v error -show_entries format=duration -of csv=p=0 "' + $Src + '"') 120
$dur = 0.0
[void][double]::TryParse($d.out.Trim(), [System.Globalization.NumberStyles]::Float, [System.Globalization.CultureInfo]::InvariantCulture, [ref]$dur)
$exp = $null
if ($dur -gt 0) { $exp = [math]::Round([math]::Min($dur, $Cap) * $Fps); $R.source_seconds = [math]::Round($dur, 2) }

$sw.Restart()
$fok = $false
for ($a = 1; $a -le 2; $a++) {
    $f = Run-Low $Ffmpeg ('-nostdin -hide_banner -loglevel error -y -t ' + $Cap + ' -i "' + $Src + '" -map 0:v:0 -an -sn -dn -vf "' + $Vf + '" -pix_fmt yuvj420p -c:v mjpeg -q:v ' + $Q + ' -f mjpeg "' + $Part + '"') $FfTimeout
    if ($f.code -eq 0) { $fok = $true; break }
    $R.ffmpeg_errors = "$($R.ffmpeg_errors) attempt $a exit $($f.code) $($f.err.Trim());"
    if (Test-Path -LiteralPath $Part) { Remove-Item -LiteralPath $Part }
}
$R.ffmpeg_s = [math]::Round($sw.Elapsed.TotalSeconds, 1)
if (-not $fok) { Done 'ffmpeg failed after 2 attempts'; return }

# Check what the board's player needs: 480x480, yuvj420p, baseline only (no FF C2), one SOI and one
# SOF0 per frame, the frame count the duration implies, and frames well under the 128 KB read slot.
$sw.Restart()
$pr = Run-Low $Ffprobe ('-v error -count_frames -select_streams v:0 -show_entries stream=nb_read_frames,width,height,pix_fmt -of json "' + $Part + '"') 300
$why = $null
try { $st = ($pr.out | ConvertFrom-Json).streams[0]; $frames = [int]$st.nb_read_frames } catch { $why = 'ffprobe failed: ' + $pr.err.Trim() }
if (-not $why) {
    $scan = [BoardJpgScan]::Scan($Part)
    $size = $scan[3]
    $R.max_frame_kb = [math]::Round($scan[4] / 1024, 1)
    if ($st.width -ne 480 -or $st.height -ne 480) { $why = "size $($st.width)x$($st.height)" }
    elseif ($st.pix_fmt -ne 'yuvj420p') { $why = "pix_fmt $($st.pix_fmt)" }
    elseif ($scan[2] -ne 0) { $why = 'progressive marker FF C2 found' }
    elseif (-not ($scan[0] -eq $scan[1] -and $scan[1] -eq $frames)) { $why = "frames $frames, SOI $($scan[0]), SOF0 $($scan[1]) differ" }
    elseif ($frames -lt 20 -or $frames -gt ($Cap * $Fps + 2)) { $why = "frame count $frames out of range" }
    elseif ($exp -ne $null -and [math]::Abs($frames - $exp) -gt [math]::Max(3, $exp * 0.01)) { $why = "frame count $frames, expected about $exp" }
    elseif ($scan[4] -gt 131072) { $why = "largest frame $($scan[4]) B is over the 128 KB read slot" }
    else {
        $avg = $size / $frames
        if ($avg -lt 1000 -or $avg -gt 150000) { $why = "average frame $([math]::Round($avg)) B not sane" }
    }
}
$R.verify_s = [math]::Round($sw.Elapsed.TotalSeconds, 1)
if ($why) { Done $why; return }
$R.frames = $frames
$R.bytes = $size
$R.seconds = [math]::Round($frames / $Fps, 2)
$R.avg_frame_kb = [math]::Round($size / $frames / 1024, 2)

Move-Item -LiteralPath $Part -Destination $Out -Force
$onD = (Get-Item -LiteralPath $Out).Length
if ($onD -ne $size) { Remove-Item -LiteralPath $Out; Done "D copy size $onD, expected $size"; return }
$R.ok = $true
$R.out = $Out
Done $null
