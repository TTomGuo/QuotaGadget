param([string]$RenderPreviews, [string]$OutDir, [switch]$LintOnly)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$src = Join-Path $root 'src'
$resources = Join-Path $root 'resources'
$dist = if ($OutDir) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir) }
        else { Join-Path $root 'dist' }
$objDir = if ($OutDir) { Join-Path $dist 'obj' } else { Join-Path $root 'obj\cpp-release' }
$previewDir = if ($RenderPreviews) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($RenderPreviews) }

# Match the regular files selected by find in build-mac.sh, even on Windows where a dot does not hide a file.
function Get-LintSourceFiles([string]$directory) {
    foreach ($entry in Get-ChildItem -LiteralPath $directory -Force -Attributes !ReparsePoint) {
        if ($entry.Name.StartsWith('.')) { continue }
        if ($entry.PSIsContainer) { Get-LintSourceFiles $entry.FullName }
        elseif ($entry.Extension -in '.h', '.cpp', '.mm', '.ps1', '.sh') { $entry }
    }
}

# Read the unmodified text before line splitting can discard carriage returns.
function Assert-SourceHygiene {
    foreach ($folder in 'src', 'tests') {
        # Use the C locale's ASCII identifier boundaries, including next to non-ASCII text.
        $pattern = '\r|[ \t]+(?=\n|\z)'
        if ($folder -eq 'src') { $pattern += '|(?<![A-Za-z0-9_])(TODO|FIXME|HACK|XXX)(?![A-Za-z0-9_])' }
        foreach ($file in Get-LintSourceFiles (Join-Path $root $folder)) {
            $content = [IO.File]::ReadAllText($file.FullName)
            $problem = [regex]::Match($content, $pattern)
            if (!$problem.Success) { continue }
            $line = 1 + [regex]::Matches($content.Substring(0, $problem.Index), '\n').Count
            $reason = if ($problem.Value -eq "`r") { 'expected LF line endings' }
                      elseif ($problem.Value.Trim()) { "unfinished marker $($problem.Value)" }
                      else { 'trailing whitespace' }
            throw "$($file.FullName):${line}: $reason"
        }
    }
    Write-Host 'Source hygiene lint passed'
}

# Keep these source checks in sync with build-mac.sh.
function Assert-SourceArchitecture {
    $rank = @{ core = 0; platform = 1; providers = 2; ui = 3; app = 4; mac = 4 }
    $winHeaders = '(^|/)(windowsx?|winhttp|d2d1[^/]*|dwrite[^/]*|d3d11|dxgi[^/]*|dcomp|dwmapi|wincodec|wrl/[^/]+|shellapi|bcrypt|objbase)\.h$'
    $macHeaders = '^(appkit|cocoa|foundation|coregraphics|coretext|imageio|security|servicemanagement|quartzcore|coreservices)(\.framework)?(/|$)'
    foreach ($file in Get-LintSourceFiles $src) {
        if ($file.Extension -notin '.h', '.cpp', '.mm') { continue }
        $relative = $file.FullName.Substring($src.Length + 1)
        $layer = ($relative -split '\\', 2)[0]
        $number = 0
        foreach ($text in [IO.File]::ReadLines($file.FullName)) {
            ++$number
            $line = $text -replace '//.*', ''
            $location = "src\${relative}:${number}"
            if ($line -cmatch '^\s*#\s*(?:include|import)\s*["<]([^">]+)[">]') {
                $spelling = $Matches[1]
                $header = ''
                foreach ($part in ($spelling.ToLowerInvariant() -split '[/\\]')) {
                    if ($part -eq '..') { $header = $header -replace '[^/]+/$', '' }
                    elseif ($part -and $part -ne '.') { $header += "$part/" }
                }
                $header = $header.TrimEnd('/') -replace '^src/', ''
                $target = ($header -split '/', 2)[0]
                if ($rank.ContainsKey($layer) -and $rank.ContainsKey($target) -and $header.Contains('/') -and
                    ($rank[$target] -gt $rank[$layer] -or ($rank[$target] -eq 4 -and $target -ne $layer))) {
                    throw "${location}: forbidden layer dependency ($layer -> $target): $spelling"
                }
                if ($layer -eq 'core' -and $header -match $winHeaders) {
                    throw "${location}: forbidden Win32/DirectX header in core: $spelling"
                }
                if ($rank.ContainsKey($layer) -and $rank[$layer] -lt 4 -and $header -match $macHeaders) {
                    throw "${location}: forbidden macOS framework header in shared code: $spelling"
                }
            } elseif ($line -cmatch '(?<![A-Za-z0-9_])virtual(?![A-Za-z0-9_])') {
                throw "${location}: forbidden virtual declaration"
            }
        }
    }
    Write-Host 'Source architecture lint passed'
}

function Assert-InboxImports([string]$exe) {
    $report = & dumpbin.exe /nologo /imports $exe
    if ($LASTEXITCODE) { throw "dumpbin /imports failed ($LASTEXITCODE)" }
    $inbox = '^(ADVAPI32|bcrypt|d2d1|d3d11|dcomp|dwmapi|DWrite|dxgi|GDI32|KERNEL32|ole32|SHELL32|ucrtbase|USER32|windowscodecs|WINHTTP|api-ms-win-crt-[a-z0-9-]+)\.dll$'
    # DLL names are on their own lines in the regular and delay-load import tables.
    $dlls = @(foreach ($line in $report) {
        if ($line -match '^\s*(\S.*?\.dll)\s*$') { $Matches[1] }
    })
    if (!$dlls) { throw 'dumpbin /imports reported no DLLs' }
    $unexpected = @($dlls -notmatch $inbox)
    if ($unexpected) { throw "Non-inbox DLL imports: $($unexpected -join ', ')" }
    if ($dlls.Count -gt 20) { throw "Windows inbox DLL budget exceeded ($($dlls.Count) > 20)" }
    Write-Host "Windows inbox DLL check passed ($($dlls.Count) DLLs)"
}

Assert-SourceHygiene
Assert-SourceArchitecture
if ($LintOnly) { return }

[void](New-Item -ItemType Directory -Force $objDir, $dist)

. "$PSScriptRoot\toolchain.ps1"
# Rebuilding the icons here would make the release depend on local GDI+ rasterization.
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
    Assert-InboxImports $exe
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
                        'dark-reset-menu','light-reset-menu','dark-reset-confirm','light-reset-confirm','dark-card','light-card',
                        'opacity-showcase'
        foreach ($name in $previewNames) {
            if (!(Test-Path -LiteralPath (Join-Path $previewDir "$name.png"))) { throw "Missing preview $name.png" }
        }
        foreach ($name in 'dark-pill','light-pill','dark-tooltip-normal','light-tooltip-normal') {
            $retiredPreview = Join-Path $previewDir "$name.png"
            if (Test-Path -LiteralPath $retiredPreview -PathType Leaf) { Remove-Item -LiteralPath $retiredPreview }
        }
        Write-Host "Verified $($previewNames.Count) required preview files in $previewDir"
    }
} finally { Pop-Location }
