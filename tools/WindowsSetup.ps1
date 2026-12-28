param(
    [Parameter(Mandatory)][string]$Archive,
    [Parameter(Mandatory)][string]$EditorMsi,
    [Parameter(Mandatory)][string]$ReleaseTag,
    [Parameter(Mandatory)][string]$WixTools
)
$ErrorActionPreference = 'Stop'
Push-Location (Split-Path $PSScriptRoot -Parent)
try {
    function Invoke-Wix($tool, [string[]]$arguments) {
        & (Join-Path $WixTools "$tool.exe") @arguments | Out-Host
        if ($LASTEXITCODE) { throw "$tool failed with code $LASTEXITCODE." }
    }
    $editor = Get-Item -LiteralPath $EditorMsi
    $zip = Get-Item -LiteralPath $Archive
    if ($zip.Name -notmatch '^clangd-windows-(\d+\.\d+\.\d+)\.zip$') { throw 'Unexpected clangd archive name.' }
    $toolsVersion = $Matches[1]
    $stage = New-Item -ItemType Directory -Force "obj\release-packaging\setup-$toolsVersion"
    Expand-Archive -LiteralPath $zip.FullName -DestinationPath $stage.FullName -Force
    $source = Join-Path $stage.FullName "clangd_$toolsVersion"
    $fragment = Join-Path $stage.FullName 'ClangdFiles.wxs'
    Invoke-Wix heat @('dir',$source,'-nologo','-ag','-srd','-scom','-sreg','-dr','CLANGDDIR','-cg','ClangdFiles','-var','var.ClangdSource','-out',$fragment)
    $productObj = Join-Path $stage.FullName 'Clangd.wixobj'
    $filesObj = Join-Path $stage.FullName 'ClangdFiles.wixobj'
    Invoke-Wix candle @('-nologo','-arch','x64',"-dToolsVersion=$toolsVersion",'-out',$productObj,'src\Setup\Clangd.wxs')
    Invoke-Wix candle @('-nologo','-arch','x64',"-dClangdSource=$source",'-out',$filesObj,$fragment)
    $toolsName = "RevPad-clangd-$toolsVersion-x64.msi"
    $toolsMsi = Join-Path $editor.DirectoryName $toolsName
    Invoke-Wix light @('-nologo','-out',$toolsMsi,'-spdb',$productObj,$filesObj)
    $theme = Join-Path $stage.FullName 'theme.xml'
    $mb = [math]::Ceiling((Get-Item $toolsMsi).Length / 1000000)
    $xml = [IO.File]::ReadAllText((Resolve-Path 'src\Setup\WindowsSetupTheme.xml')).Replace('DOWNLOAD_MB', [string]$mb)
    [IO.File]::WriteAllText($theme, $xml)
    $version = $ReleaseTag.Substring(1)
    $url = "https://github.com/blunderitis/RevPad/releases/download/$ReleaseTag/$toolsName"
    $bundleObj = Join-Path $stage.FullName 'WindowsSetup.wixobj'
    Invoke-Wix candle @('-nologo','-ext','WixBalExtension',"-dVersion=$version.0", "-dEditorMsi=$($editor.FullName)",
        "-dToolsMsi=$toolsMsi","-dToolsUrl=$url","-dTheme=$theme",'-out',$bundleObj,'src\Setup\WindowsSetup.wxs')
    $setup = Join-Path $editor.DirectoryName "RevPad-$version-x64-Setup.exe"
    Invoke-Wix light @('-nologo','-ext','WixBalExtension','-out',$setup,'-spdb',$bundleObj)
    $setup
    $toolsMsi
} finally {
    Pop-Location
}
