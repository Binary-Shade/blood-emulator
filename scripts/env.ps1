$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$env:TEMP = (New-Item -Force -ItemType Directory "$root\.tools\tmp").FullName
$env:TMP = $env:TEMP
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -products '*' -latest -all -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'MSVC Build Tools not found' }
$dev = "$vs\Common7\Tools\VsDevCmd.bat"
$vars = & cmd.exe /d /s /c "call ""$dev"" -no_logo -arch=x64 -host_arch=x64 >nul && set"
if ($LASTEXITCODE) { throw 'Cannot initialize x64 tools' }
foreach ($line in $vars) {
    if ($line -match '^(PATH|INCLUDE|LIB|LIBPATH|WindowsSdkDir|WindowsSDKVersion|VCToolsInstallDir|VCToolsVersion|UniversalCRTSdkDir|UCRTVersion)=(.*)$') {
        [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
    }
}
$env:PATH = "$root\.tools\bin;$vs\VC\Tools\Llvm\x64\bin;$env:PATH"
$env:LOCALAPPDATA = "$root\.tools"
$env:BLOOD_OFFLINE = '1'
