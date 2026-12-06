param([string]$RenderPreviews, [string]$OutDir)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$src = Join-Path $root 'src'
$resources = Join-Path $root 'resources'
$dist = if ($OutDir) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir) }
        else { Join-Path $root 'dist' }
$objDir = if ($OutDir) { Join-Path $dist 'obj' } else { Join-Path $root 'obj\cpp-release' }
$previewDir = if ($RenderPreviews) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($RenderPreviews) }
[void](New-Item -ItemType Directory -Force $objDir, $dist)

. "$PSScriptRoot\toolchain.ps1"
# Use the checked-in, losslessly compressed icon resources for the release.
Push-Location $resources
try {
    & rc.exe /nologo "/fo$objDir\Gadget.res" Gadget.rc
    if ($LASTEXITCODE) { throw "Resource compiler failed ($LASTEXITCODE)" }
} finally { Pop-Location }

function Run-Program([string]$file, [string]$arguments) {
    $start = [Diagnostics.ProcessStartInfo]::new($file, $arguments)
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($start)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(90000)) { $process.Kill(); throw "$file timed out" }
        [Console]::Write($stdout.GetAwaiter().GetResult())
        [Console]::Error.Write($stderr.GetAwaiter().GetResult())
        if ($process.ExitCode) { throw "$file exited with code $($process.ExitCode)" }
    } finally { $process.Dispose() }
}

$sharedFiles = @('core', 'platform', 'providers', 'ui' | ForEach-Object {
    Get-ChildItem (Join-Path $src $_) -Filter '*.cpp' -File
})
$appFile = Get-Item (Join-Path $src 'app\main.cpp')
$testFiles = @(Get-ChildItem (Join-Path $root 'tests') -Filter '*.cpp' -File)
if (!$testFiles -or !$sharedFiles) { throw 'Missing application or test source files' }
$sources = ($sharedFiles + $appFile + $testFiles).FullName
$objectNames = $sources | ForEach-Object { [IO.Path]::GetFileNameWithoutExtension($_) }
if (@($objectNames | Sort-Object -Unique).Count -ne $sources.Count) {
    throw 'C++ source basenames must be unique in the shared object directory'
}
$flags = @('/nologo','/std:c++20','/O1','/Oi','/Os','/Ob1','/GL','/Gy','/Gw','/MT','/EHsc','/GR-','/W4','/WX','/utf-8',
           '/Zc:throwingNew','/D_USE_STD_VECTOR_ALGORITHMS=0',
           '/DUNICODE','/D_UNICODE','/DNOMINMAX','/DWIN32_LEAN_AND_MEAN','/DNDEBUG',"/I$src")
$link = @('/nologo','/MACHINE:X64','/LTCG','/OPT:REF','/OPT:ICF=10','/INCREMENTAL:NO','/WX','/MANIFEST:NO',
          'd2d1.lib','dwrite.lib','d3d11.lib','dxgi.lib','dcomp.lib','windowscodecs.lib','dwmapi.lib',
          '/NODEFAULTLIB:libucrt.lib','ucrt.lib','winhttp.lib','bcrypt.lib','shell32.lib','advapi32.lib','user32.lib','gdi32.lib',
          'ole32.lib','uuid.lib')
$shared = @($sharedFiles | ForEach-Object { $_.BaseName + '.obj' }) + 'Gadget.res'
$appObjects = $shared + 'main.obj'
$testObjects = $shared + @($testFiles | ForEach-Object { $_.BaseName + '.obj' })

Push-Location $objDir
try {
    & cl.exe @flags /MP /c @sources
    if ($LASTEXITCODE) { throw "Compilation failed ($LASTEXITCODE)" }
    & link.exe @link /SUBSYSTEM:CONSOLE /OUT:QuotaGadgetTests.exe @testObjects
    if ($LASTEXITCODE) { throw "Test link failed ($LASTEXITCODE)" }
    Run-Program "$objDir\QuotaGadgetTests.exe" ''
    $exe = Join-Path $dist 'QuotaGadget.exe'
    & link.exe @link /SUBSYSTEM:WINDOWS "/OUT:$exe" @appObjects
    if ($LASTEXITCODE) { throw "Application link failed ($LASTEXITCODE)" }
    $bytes = (Get-Item -LiteralPath $exe).Length
    Write-Host "$exe ($bytes bytes)"
    # Explorer caches icons by path, even after a build replaces the executable.
    $shellProbe = Join-Path $objDir ("icon-check-" + [guid]::NewGuid() + ".exe")
    Copy-Item -LiteralPath $exe -Destination $shellProbe
    try {
        Run-Program "$objDir\QuotaGadgetTests.exe" ('--check-explorer-icon "' + $shellProbe + '" "' + $objDir + '\explorer-256-icon.png"')
    } finally { Remove-Item -LiteralPath $shellProbe }
    if ($previewDir) {
        [void](New-Item -ItemType Directory -Force $previewDir)
        $previewArgs = '--render-previews "' + $previewDir.TrimEnd('\') + '"'
        Run-Program "$objDir\QuotaGadgetTests.exe" $previewArgs
        $previewNames = 'dark-radial','dark-radial-hover','dark-compact','dark-settings','dark-menu',
                        'light-radial','light-radial-hover','light-compact','light-settings','light-menu','icon-b1-sheet',
                        'dark-tooltip-normal','light-tooltip-normal','dark-tooltip-compact','light-tooltip-compact',
                        'dark-reset-menu','light-reset-menu','dark-reset-confirm','light-reset-confirm','dark-card','light-card',
                        'opacity-showcase'
        foreach ($name in $previewNames) {
            if (!(Test-Path -LiteralPath (Join-Path $previewDir "$name.png"))) { throw "Missing preview $name.png" }
        }
        foreach ($name in 'dark-pill','light-pill') {
            $retiredPreview = Join-Path $previewDir "$name.png"
            if (Test-Path -LiteralPath $retiredPreview -PathType Leaf) { Remove-Item -LiteralPath $retiredPreview }
        }
        Write-Host "Rendered $($previewNames.Count) PNGs in $previewDir"
    }
} finally { Pop-Location }
