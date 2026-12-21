param([string]$OutputDir = ".")
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Speech
$s = New-Object System.Speech.Synthesis.SpeechSynthesizer
try {
    $s.SelectVoice("Microsoft Huihui Desktop")
    $format = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(16000,[System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen,[System.Speech.AudioFormat.AudioChannel]::Mono)
    foreach ($item in @(@("ask.pcm","请给我讲一个两分钟的童话故事。"),@("interrupt.pcm","停一下，请告诉我现在几点了。"))) {
        $buf = New-Object IO.MemoryStream
        $s.SetOutputToAudioStream($buf,$format)
        $s.Speak($item[1])
        $s.SetOutputToNull()
        $path = Join-Path (Resolve-Path $OutputDir).ProviderPath $item[0]
        [IO.File]::WriteAllBytes($path,$buf.ToArray())
        Get-Item $path | Select-Object Name,Length
        $buf.Dispose()
    }
} finally { $s.Dispose() }
