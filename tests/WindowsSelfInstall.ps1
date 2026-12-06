[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$release = Join-Path $root 'dist\QuotaGadget.exe'
$nativeTests = Join-Path $root 'obj\cpp-release\QuotaGadgetTests.exe'
$fixture = Join-Path $root "obj\QuotaGadget install $([guid]::NewGuid())"
$processes = [Collections.Generic.List[Diagnostics.Process]]::new()
$childImages = @{}

Add-Type -Namespace QuotaGadgetTests -Name Window -MemberDefinition @'
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetClassName(IntPtr window, System.Text.StringBuilder name, int capacity);
    [DllImport("user32.dll")]
    public static extern bool ShowWindowAsync(IntPtr window, int command);
    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr window);
'@

function Start-FixtureProcess([string]$file, [string]$arguments = '', [switch]$noLaunch) {
    $info = [Diagnostics.ProcessStartInfo]::new($file, $arguments)
    $info.UseShellExecute = $false
    $info.WorkingDirectory = Split-Path -Parent $file
    $info.EnvironmentVariables['USERPROFILE'] = $fixture
    $info.EnvironmentVariables['HOME'] = $fixture
    $info.EnvironmentVariables['APPDATA'] = $roaming
    $info.EnvironmentVariables['LOCALAPPDATA'] = Join-Path $fixture 'local'
    $info.EnvironmentVariables['QUOTAGADGET_INSTALL_DIR'] = $installDir
    $info.EnvironmentVariables['QUOTAGADGET_NO_LAUNCH'] = if ($noLaunch) { '1' } else { '0' }
    $process = [Diagnostics.Process]::Start($info)
    $processes.Add($process)
    return $process
}

function Wait-ForValue([string]$description, [scriptblock]$probe) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $value = & $probe
        if ($value) { return $value }
        Start-Sleep -Milliseconds 50
    } while ($timer.ElapsedMilliseconds -lt 5000)
    throw "Timed out waiting for $description."
}

function Assert-ExitZero($process, [int]$timeout = 5000) {
    if (!$process.WaitForExit($timeout)) { throw "Process $($process.Id) did not exit in ${timeout}ms." }
    if ($process.ExitCode -ne 0) { throw "Process $($process.Id) exited with code $($process.ExitCode)." }
}

function Get-InstalledChild($launcher) {
    $filter = "ParentProcessId = $($launcher.Id) AND Name = 'QuotaGadget.exe'"
    foreach ($item in Get-CimInstance Win32_Process -Filter $filter -OperationTimeoutSec 3) {
        $child = Get-Process -Id $item.ProcessId -ErrorAction SilentlyContinue
        if ($child -and !$child.HasExited) {
            [void]$child.Handle
            if ($child.Path -eq $childImages[$launcher]) { return $child }
        }
    }
}

function Get-WidgetWindow($process) {
    Wait-ForValue 'the scoped widget window' {
        $process.Refresh()
        if ($process.HasExited) { throw "Widget $($process.Id) exited before it was ready." }
        $window = $process.MainWindowHandle
        if ($window -ne [IntPtr]::Zero) {
            $class = [Text.StringBuilder]::new(128)
            [void][QuotaGadgetTests.Window]::GetClassName($window, $class, $class.Capacity)
            if ($class.ToString() -match '^QuotaGadget\.Desktop\.Cpp\.[0-9a-f]{8}$') { $window }
        }
    }
}

function Install-FromDownload([string]$arguments = '') {
    $launcher = Start-FixtureProcess $download $arguments
    $childImages[$launcher] = $installed
    Assert-ExitZero $launcher 9000 # Includes the bounded shutdown of a previous instance.
    Remove-Item -LiteralPath $download # First action after exit. No retry or grace period.
    $child = Wait-ForValue 'the running canonical child' { Get-InstalledChild $launcher }
    $processes.Add($child)
    return $child
}

try {
    $roaming = Join-Path $fixture 'roaming'
    $data = Join-Path $roaming 'QuotaGadget'
    $installDir = Join-Path $fixture 'first install'
    $first = Join-Path $installDir 'QuotaGadget.exe'
    $download = Join-Path $fixture 'Downloads\QuotaGadget.exe'
    New-Item -ItemType Directory -Path $data, $installDir, (Split-Path $download) | Out-Null
    '{"accounts":[],"autoUpdateApp":false}' |
        Set-Content -Encoding ascii (Join-Path $data 'accounts.json')

    Copy-Item -LiteralPath $release -Destination $first
    'stale' | Set-Content -LiteralPath "$first.old", "$first.new"
    $relaunchTest = Start-FixtureProcess $nativeTests "--smoke-relaunch `"$first`""
    $childImages[$relaunchTest] = $first
    Assert-ExitZero $relaunchTest 10000
    if ((Test-Path -LiteralPath "$first.old") -or (Test-Path -LiteralPath "$first.new") -or
        !(Test-Path -LiteralPath $first)) { throw 'Canonical startup did not clean the stale update files.' }
    Write-Host 'PASS canonical startup stays running and cleans stale updater files'

    $otherInstance = Start-FixtureProcess $first
    [void](Get-WidgetWindow $otherInstance)
    $installDir = Join-Path $fixture 'second install'
    $installed = Join-Path $installDir 'QuotaGadget.exe'
    Copy-Item -LiteralPath $release -Destination $download
    $instance = Install-FromDownload '--startup --no-tray'
    $window = Get-WidgetWindow $instance
    $command = (Get-CimInstance Win32_Process -Filter "ProcessId = $($instance.Id)" -OperationTimeoutSec 3).CommandLine
    if ($command -notmatch '\s--startup(\s|$)' -or $command -notmatch '\s--no-tray(\s|$)') {
        throw 'The canonical child did not receive both requested startup flags.'
    }
    if ((Get-FileHash $installed).Hash -ne (Get-FileHash $release).Hash) { throw 'Installed image differs.' }
    $linkPath = Join-Path $roaming 'Microsoft\Windows\Start Menu\Programs\QuotaGadget.lnk'
    $link = (New-Object -ComObject WScript.Shell).CreateShortcut($linkPath)
    if ($link.TargetPath -ne $installed -or $link.WorkingDirectory -ne $installDir) {
        throw 'Start Menu shortcut has an incorrect target or working directory.'
    }
    Write-Host 'PASS Downloads copy exits, deletes immediately, forwards both flags, and installs the widget and shortcut'

    [void][QuotaGadgetTests.Window]::ShowWindowAsync($window, 0) # SW_HIDE
    [void](Wait-ForValue 'the fixture window to hide' { ![QuotaGadgetTests.Window]::IsWindowVisible($window) })
    Assert-ExitZero (Start-FixtureProcess $installed '--startup')
    Start-Sleep -Milliseconds 250
    if ([QuotaGadgetTests.Window]::IsWindowVisible($window)) { throw 'Duplicate --startup showed the widget.' }
    Assert-ExitZero (Start-FixtureProcess $installed)
    [void](Wait-ForValue 'manual launch to show the existing window' { [QuotaGadgetTests.Window]::IsWindowVisible($window) })
    Write-Host 'PASS manual second launch shows the original widget and --startup leaves it hidden'

    Copy-Item -LiteralPath $release -Destination $download
    # A PE permits trailing data. Distinguish replacement from simply launching the existing image.
    [IO.File]::AppendAllText($download, 'fixture replacement')
    $expected = (Get-FileHash $download).Hash
    $replacement = Install-FromDownload
    [void](Get-WidgetWindow $replacement)
    if (!$instance.HasExited -or $otherInstance.HasExited -or (Get-FileHash $installed).Hash -ne $expected -or
        (Test-Path -LiteralPath "$installed.old") -or (Test-Path -LiteralPath "$installed.new")) {
        throw 'Replacement did not update only the selected running install and clean its staged files.'
    }
    Write-Host 'PASS replacement updates the selected install and leaves the other fixture instance running'

    $installDir = Join-Path $fixture 'install without launch'
    $installed = Join-Path $installDir 'QuotaGadget.exe'
    Copy-Item -LiteralPath $release -Destination $download
    $launcher = Start-FixtureProcess $download -noLaunch
    $childImages[$launcher] = $installed
    Assert-ExitZero $launcher
    if ((Get-FileHash $installed).Hash -ne (Get-FileHash $release).Hash -or (Get-InstalledChild $launcher)) {
        throw 'QUOTAGADGET_NO_LAUNCH=1 should install without starting the canonical child.'
    }
    Write-Host 'PASS QUOTAGADGET_NO_LAUNCH=1 installs the image without starting it'

    $installDir = Join-Path $fixture 'obstructed install'
    'obstruction' | Set-Content -LiteralPath $installDir
    'stale' | Set-Content -LiteralPath "$download.old", "$download.new"
    $inPlace = Start-FixtureProcess $download
    [void](Get-WidgetWindow $inPlace)
    if ($inPlace.Path -ne $download -or (Get-Content -LiteralPath $installDir) -ne 'obstruction') {
        throw 'Staging failure did not preserve the obstruction and run the downloaded image in place.'
    }
    if ((Test-Path -LiteralPath "$download.old") -or (Test-Path -LiteralPath "$download.new")) {
        throw 'In-place startup did not clean the stale update files beside the running image.'
    }
    Write-Host 'PASS an obstructed install directory runs the downloaded widget in place and cleans its stale update files'
} finally {
    # Stop directly launched processes before locating any child left by an interrupted download test.
    foreach ($process in $processes) {
        if (!$process.HasExited) { $process.Kill(); [void]$process.WaitForExit(5000) }
    }
    foreach ($launcher in $childImages.Keys) {
        $child = Get-InstalledChild $launcher
        if ($child -and !$child.HasExited) { $child.Kill(); [void]$child.WaitForExit(5000) }
    }
    if ((Split-Path $fixture -Parent) -ne (Join-Path $root 'obj')) { throw 'Unexpected fixture directory.' }
    if (Test-Path -LiteralPath $fixture) { Remove-Item -LiteralPath $fixture -Recurse -Force }
}
