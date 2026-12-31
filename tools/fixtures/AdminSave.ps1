# Runs the helper that RevPad starts to save a file as administrator. RevPad reads its
# exit code to learn whether the save worked. No administrator rights are needed here.
param([Parameter(Mandatory)][string]$RevPad)
$ErrorActionPreference = 'Stop'
$RevPad = (Resolve-Path $RevPad).Path
$folder = Join-Path ([IO.Path]::GetTempPath()) ('revpad-admin-save-' + [guid]::NewGuid())
New-Item -ItemType Directory $folder | Out-Null
try {
    $source = Join-Path $folder 'source.txt'
    $target = Join-Path $folder ('target ' + [char]0x65e5 + '.txt')
    function Invoke-Helper([long]$stamp) {
        $high = $stamp -shr 32
        $low = $stamp -band 0xffffffffL
        $process = Start-Process $RevPad -PassThru -ArgumentList "/elevate /savepath:`"$target`" /path:`"$source`" /stamp:$high-$low"
        $null = $process.Handle # Keeps the exit code available.
        if (!$process.WaitForExit(30000)) { $process.Kill(); throw 'The helper did not exit.' }
        $process.ExitCode
    }
    [IO.File]::WriteAllText($source, 'new')
    [IO.File]::WriteAllText($target, 'old')
    $stamp = (Get-Item -LiteralPath $target).LastWriteTimeUtc.ToFileTimeUtc()

    $code = Invoke-Helper ($stamp - 1)
    if ($code -ne 1306) { throw "Expected ERROR_REVISION_MISMATCH (1306) for a file changed meanwhile, got $code." }
    if ([IO.File]::ReadAllText($target) -ne 'old') { throw 'The helper replaced a file that had changed.' }

    $code = Invoke-Helper $stamp
    if ($code -ne 0) { throw "The helper saved with exit code $code." }
    if ([IO.File]::ReadAllText($target) -ne 'new') { throw 'The helper did not save the file.' }
    'Administrator save tests passed'
} finally {
    Remove-Item -Recurse -Force -LiteralPath $folder
}
