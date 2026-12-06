# Load from an x64 Native Tools prompt, or use the portable MSVC packages under obj.
$ErrorActionPreference = 'Stop'
if ((Get-Command cl.exe -ErrorAction SilentlyContinue) -and $env:INCLUDE -and
    $env:LIB -and (Get-Command rc.exe -ErrorAction SilentlyContinue)) {
    if ($env:VSCMD_ARG_TGT_ARCH -and $env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
        throw 'Open the x64 Native Tools prompt to build the x64 executable.'
    }
    return
}

$obj = Join-Path (Split-Path $PSScriptRoot) 'obj'
$stage = Join-Path $obj 'cpp-toolchain'
[void](New-Item -ItemType Directory -Force $stage)
function Find-StagedFile($name, $suffix) {
    $match = Get-ChildItem $obj -Filter $name -Recurse -File |
        Where-Object { $_.FullName.EndsWith($suffix, [StringComparison]::OrdinalIgnoreCase) } |
        Select-Object -First 1
    if (!$match) { throw "Missing staged $name. Install the VS C++ workload and build in its x64 Native Tools prompt." }
    return $match.DirectoryName
}
function Expand-ToolPackage($label, $url, $hash, $folder, $members) {
    $zip = Join-Path $stage "$label.zip"
    if (!(Test-Path $zip) -or (Get-FileHash $zip).Hash -ne $hash) {
        & curl.exe --fail --silent --show-error --location --retry 3 --retry-all-errors --max-time 300 --output $zip $url
        if ($LASTEXITCODE -ne 0) { throw "Download failed for $label" }
        if ((Get-FileHash $zip).Hash -ne $hash) { throw "Unexpected checksum for $label" }
    }
    [void](New-Item -ItemType Directory -Force $folder)
    & tar.exe -xf $zip -C $folder @members
    if ($LASTEXITCODE -ne 0) { throw "Extraction failed for $label" }
}

$msvc = 'Contents\VC\Tools\MSVC\14.44.35207'
$bin = Find-StagedFile 'cl.exe' "\$msvc\bin\Hostx64\x64\cl.exe"
$crtLib = Find-StagedFile 'libcmt.lib' '\lib\x64\libcmt.lib'
$oldNames = Find-StagedFile 'oldnames.lib' '\lib\x64\oldnames.lib'
$sdkLib = Find-StagedFile 'kernel32.lib' '\um\x64\kernel32.lib'
$ucrtLib = Find-StagedFile 'libucrt.lib' '\ucrt\x64\libucrt.lib'

# The portable compiler's English diagnostics ship separately from its binaries.
if (!(Test-Path "$bin\1033\clui.dll")) {
    $folder = Join-Path $stage 'compiler'
    $completeBin = Join-Path $folder "$msvc\bin\Hostx64\x64"
    if (!(Test-Path "$completeBin\1033\clui.dll")) {
        $sha = 'aa79883c5534acad5f506f66a6e4f40c0a1f89b6867c3733d82583c34d7f0b30'
        $file = 'Microsoft.VC.14.44.17.14.Tools.HostX64.TargetX64.Res.base.enu.vsix'
        Expand-ToolPackage 'compiler-res' "https://download.visualstudio.microsoft.com/download/pr/68398668-2749-47a9-a7be-0f777acfa4bf/$sha/$file" $sha $folder @()
    }
    if (!(Test-Path "$completeBin\cl.exe")) { Copy-Item "$bin\*" $completeBin -Recurse -Force }
    $bin = $completeBin
}

$crt = Join-Path $stage "headers\$msvc\include"
if (!(Test-Path "$crt\vcruntime.h")) {
    $sha = '852382a9aa73502b7849c1bcadfb603ba7175c4e8b60e6aba03c7de711d4ece5'
    $file = 'Microsoft.VC.14.44.17.14.CRT.Headers.base.vsix'
    Expand-ToolPackage 'headers' "https://download.visualstudio.microsoft.com/download/pr/c610cd8c-801b-44b8-a80a-82cc382aeb43/$sha/$file" $sha "$stage\headers" @()
}
$sdk = Join-Path $stage 'sdk\c\Include\10.0.22621.0'
$rcBin = Join-Path $stage 'sdk\c\bin\10.0.22621.0\x64'
if (!(Test-Path "$sdk\um\windows.h") -or !(Test-Path "$rcBin\rcdll.dll")) {
    $pkg = 'microsoft.windows.sdk.cpp'
    $ver = '10.0.22621.3233'
    $sha = 'e4efe1768ea61f4f999dbef61b09895320629f975f9ceed8290a9633e0c31623'
    Expand-ToolPackage 'sdk' "https://api.nuget.org/v3-flatcontainer/$pkg/$ver/$pkg.$ver.nupkg" $sha "$stage\sdk" @('c/Include/*', 'c/bin/*/x64/rc*')
}
$env:PATH = "$bin;$rcBin;$env:PATH"
$env:INCLUDE = "$crt;$sdk\ucrt;$sdk\shared;$sdk\um;$sdk\winrt"
$env:LIB = "$crtLib;$oldNames;$sdkLib;$ucrtLib"
