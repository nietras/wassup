Push-Location $PSScriptRoot
try {
    $apps = @('.\minwin.exe', 'winver.exe', 'notepad.exe', 'mspaint.exe') |
        Where-Object { Get-Command $_ -ErrorAction SilentlyContinue }
    if ($apps.Count -eq 0) {
        throw 'No supported Windows apps were found.'
    }

    foreach ($app in $apps) {
        $processName = [IO.Path]::GetFileNameWithoutExtension($app)
        if (Get-Process $processName -ErrorAction SilentlyContinue) {
            throw "Close $app before running tests."
        }
    }

    foreach ($app in $apps) {
        & .\wassup.exe -n 5 -k -- $app
        if (-not $?) {
            throw "Profiling $app failed."
        }
    }
}
finally {
    Pop-Location
}
