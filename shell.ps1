Push-Location $PSScriptRoot
try {
    foreach ($preset in 'run', 'start', 'quick-settings', 'search', 'notification-center') {
        & .\whenup.exe $preset -n 5 -t 1 -c
        if (-not $?) {
            throw "Profiling shell preset '$preset' failed."
        }
    }
}
finally {
    Pop-Location
}
