# persistent in-memory winrt ocr worker over stdin/stdout (zero disk image files)
param(
    [string]$LangTag = "en-US"
)
$ErrorActionPreference = "Stop"
[Console]::InputEncoding = [System.Text.Encoding]::UTF8
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

Add-Type -AssemblyName System.Runtime.WindowsRuntime
[Windows.Media.Ocr.OcrEngine, Windows.Foundation, ContentType=WindowsRuntime] | Out-Null
[Windows.Globalization.Language, Windows.Globalization, ContentType=WindowsRuntime] | Out-Null
[Windows.Graphics.Imaging.SoftwareBitmap, Windows.Foundation, ContentType=WindowsRuntime] | Out-Null
[Windows.Graphics.Imaging.BitmapPixelFormat, Windows.Foundation, ContentType=WindowsRuntime] | Out-Null
[Windows.Graphics.Imaging.BitmapAlphaMode, Windows.Foundation, ContentType=WindowsRuntime] | Out-Null
[Windows.Storage.Streams.Buffer, Windows.Foundation, ContentType=WindowsRuntime] | Out-Null

$asTaskGeneric = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
    $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1'
})[0]

function Await-WinRt($op, $resultType) {
    $t = $asTaskGeneric.MakeGenericMethod($resultType).Invoke($null, @($op))
    $t.Wait(-1) | Out-Null
    return $t.Result
}

$lang = [Windows.Globalization.Language]::new($LangTag)
$engine = [Windows.Media.Ocr.OcrEngine]::TryCreateFromLanguage($lang)
if ($null -eq $engine) {
    $engine = [Windows.Media.Ocr.OcrEngine]::TryCreateFromUserProfileLanguages()
}
if ($null -eq $engine) {
    [Console]::Out.WriteLine('{"ok":false,"error":"no_ocr_engine"}')
    [Console]::Out.Flush()
    exit 2
}

[Console]::Out.WriteLine('{"ready":true,"lang":"' + $engine.RecognizerLanguage.LanguageTag + '"}')
[Console]::Out.Flush()

# loop: read line "<w> <h> <base64_bgra>" or "QUIT"
while ($true) {
    $line = [Console]::In.ReadLine()
    if ($null -eq $line -or $line -eq "QUIT") { break }
    $parts = $line.Split(' ', 3)
    if ($parts.Length -lt 3) {
        [Console]::Out.WriteLine('{"ok":false,"error":"bad_frame"}')
        [Console]::Out.Flush()
        continue
    }
    try {
        $sw = [System.Diagnostics.Stopwatch]::StartNew()
        $w = [int]$parts[0]
        $h = [int]$parts[1]
        $bytes = [Convert]::FromBase64String($parts[2])
        $expected = $w * $h * 4
        if ($bytes.Length -lt $expected -or $w -le 0 -or $h -le 0 -or $w -gt 4096 -or $h -gt 4096) {
            [Console]::Out.WriteLine('{"ok":false,"error":"bad_dim"}')
            [Console]::Out.Flush()
            continue
        }
        $ibuf = [System.Runtime.InteropServices.WindowsRuntime.WindowsRuntimeBufferExtensions]::AsBuffer($bytes)
        $bmp = [Windows.Graphics.Imaging.SoftwareBitmap]::CreateCopyFromBuffer(
            $ibuf,
            [Windows.Graphics.Imaging.BitmapPixelFormat]::Bgra8,
            $w, $h,
            [Windows.Graphics.Imaging.BitmapAlphaMode]::Ignore
        )
        $res = Await-WinRt ($engine.RecognizeAsync($bmp)) ([Windows.Media.Ocr.OcrResult])
        $bmp.Dispose()
        $sw.Stop()

        $linesOut = New-Object System.Collections.Generic.List[object]
        foreach ($ol in $res.Lines) {
            $minX = 1e9; $minY = 1e9; $maxX = 0.0; $maxY = 0.0
            foreach ($ow in $ol.Words) {
                $r = $ow.BoundingRect
                if ($r.X -lt $minX) { $minX = $r.X }
                if ($r.Y -lt $minY) { $minY = $r.Y }
                if (($r.X + $r.Width) -gt $maxX) { $maxX = $r.X + $r.Width }
                if (($r.Y + $r.Height) -gt $maxY) { $maxY = $r.Y + $r.Height }
            }
            if ($minX -gt $maxX) { $minX = 0; $minY = 0; $maxX = 0; $maxY = 0 }
            $linesOut.Add(@{
                text = $ol.Text
                x = [Math]::Round($minX, 1)
                y = [Math]::Round($minY, 1)
                w = [Math]::Round($maxX - $minX, 1)
                h = [Math]::Round($maxY - $minY, 1)
            })
        }
        $payload = @{
            ok = $true
            ms = [Math]::Round($sw.Elapsed.TotalMilliseconds, 2)
            text = $res.Text
            lines = $linesOut
        }
        $json = $payload | ConvertTo-Json -Compress -Depth 4
        [Console]::Out.WriteLine($json)
        [Console]::Out.Flush()
    } catch {
        $err = $_.Exception.Message -replace '"', "'" -replace '\r|\n', ' '
        [Console]::Out.WriteLine('{"ok":false,"error":"' + $err + '"}')
        [Console]::Out.Flush()
    }
}
