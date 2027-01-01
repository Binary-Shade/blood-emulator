. "$PSScriptRoot\env.ps1"
Get-Command blood,clang,lld-link,cmake,ninja,cl,git | Select-Object Name,Source
blood --version
clang --version
cmake --version
ninja --version
"MSVC $env:VCToolsVersion SDK $env:WindowsSDKVersion"
Get-Item "$env:WindowsSdkDir\Lib\$env:WindowsSDKVersion\um\x64\WinHvPlatform.lib","$env:windir\System32\WinHvPlatform.dll" | Select-Object FullName
'Run test.ps1 -Suite WhpSmoke to verify actual execution.'
