& {
    $ErrorActionPreference = 'Stop'
    $ReleaseBase = if ($env:QUOTAGADGET_RELEASE_BASE) { $env:QUOTAGADGET_RELEASE_BASE.TrimEnd('/\') }
                   else { 'https://github.com/TTomGuo/QuotaGadget/releases/latest/download' }
    $InstallDir = if ($env:QUOTAGADGET_INSTALL_DIR) { $env:QUOTAGADGET_INSTALL_DIR }
                   else { Join-Path $env:LOCALAPPDATA 'Programs\QuotaGadget' }
    $temp = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString())
    [void][IO.Directory]::CreateDirectory($temp)
    try {
        foreach ($asset in 'QuotaGadget.exe', 'SHA256SUMS.txt') {
            $target = Join-Path $temp $asset
            if ($ReleaseBase -match '^https?://') {
                Invoke-WebRequest -UseBasicParsing -TimeoutSec 120 -Uri "$ReleaseBase/$asset" -OutFile $target
            } else {
                Copy-Item -LiteralPath (Join-Path $ReleaseBase $asset) -Destination $target
            }
        }
        $tempExe = Join-Path $temp 'QuotaGadget.exe'
        $expected = @(Get-Content -LiteralPath (Join-Path $temp 'SHA256SUMS.txt') | ForEach-Object {
            if ($_ -cmatch '^([0-9a-fA-F]{64})[ \t]+\*?QuotaGadget\.exe[ \t]*$') { $Matches[1] }
        })
        if ($expected.Count -ne 1) { throw 'Expected one SHA-256 entry for QuotaGadget.exe.' }
        if ((Get-FileHash -LiteralPath $tempExe -Algorithm SHA256).Hash -ine $expected[0]) {
            throw 'SHA-256 mismatch for QuotaGadget.exe.'
        }

        $InstallDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($InstallDir)
        $exe = Join-Path $InstallDir 'QuotaGadget.exe'
        $launch = $env:QUOTAGADGET_NO_LAUNCH -ne '1'
        if ($launch) {
            $sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
            $session = [Diagnostics.Process]::GetCurrentProcess().SessionId
            foreach ($process in Get-Process QuotaGadget -ErrorAction SilentlyContinue) {
                if ($process.Path -ne $exe -and $process.SessionId -ne $session) { continue }
                $instance = Get-CimInstance Win32_Process -Filter "ProcessId = $($process.Id)"
                if ($null -eq $instance) { continue }
                $owner = Invoke-CimMethod -InputObject $instance -MethodName GetOwnerSid
                if ($owner.ReturnValue -eq 0 -and $owner.Sid -eq $sid -and !$process.HasExited) {
                    Stop-Process -InputObject $process -Force
                    if (!$process.WaitForExit(5000)) { throw 'Timed out stopping QuotaGadget.' }
                }
            }
        }
        [void][IO.Directory]::CreateDirectory($InstallDir)
        Move-Item -LiteralPath $tempExe -Destination $exe -Force
        if ($launch) {
            $programs = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs'
            [void][IO.Directory]::CreateDirectory($programs)
            $shell = New-Object -ComObject WScript.Shell
            $shortcut = $shell.CreateShortcut((Join-Path $programs 'QuotaGadget.lnk'))
            $shortcut.TargetPath = $exe
            $shortcut.WorkingDirectory = $InstallDir
            $shortcut.Save()
            Start-Process -FilePath $exe -WorkingDirectory $InstallDir
        }
        Write-Host "Installed QuotaGadget to $exe"
    } finally {
        Remove-Item -LiteralPath $temp -Recurse -Force
    }
}
