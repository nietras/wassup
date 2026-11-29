Push-Location $PSScriptRoot
try {
    Get-ChildItem -File |
        Where-Object Extension -In '.exe', '.obj', '.pdb', '.res' |
        Remove-Item -Force
}
finally {
    Pop-Location
}
