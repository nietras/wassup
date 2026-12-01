$artifacts = @('wassup', 'minwin')

Push-Location $PSScriptRoot
try {
    $releaseDirectory = Join-Path $PWD 'release'
    New-Item -ItemType Directory -Force -Path $releaseDirectory | Out-Null
    $version = $null

    foreach ($artifact in $artifacts) {
        $executablePath = Join-Path $PWD "$artifact.exe"
        if (-not (Test-Path -LiteralPath $executablePath -PathType Leaf)) {
            throw "$artifact.exe was not found. Run build.ps1 first."
        }

        $fileVersion = (Get-Item -LiteralPath $executablePath).VersionInfo.FileVersion
        if ($null -eq $version) {
            $version = $fileVersion
        } elseif ($fileVersion -ne $version) {
            throw "$artifact.exe has version '$fileVersion', expected '$version'."
        }

        $stream = [IO.File]::OpenRead($executablePath)
        try {
            $reader = [IO.BinaryReader]::new($stream)
            if ($reader.ReadUInt16() -ne 0x5A4D) {
                throw "$artifact.exe is not a valid Windows executable."
            }
            $stream.Position = 0x3C
            $peOffset = $reader.ReadInt32()
            $stream.Position = $peOffset
            if ($reader.ReadUInt32() -ne 0x00004550) {
                throw "$artifact.exe has an invalid PE header."
            }
            $machine = $reader.ReadUInt16()
        }
        finally {
            $stream.Dispose()
        }

        if ($machine -ne 0x8664) {
            throw "$artifact.exe is not an x64 executable."
        }

        $archivePath = Join-Path $releaseDirectory "$artifact-win-x64.zip"
        Compress-Archive -LiteralPath $executablePath -DestinationPath $archivePath -Force
        Write-Output "Created $archivePath"
    }
}
finally {
    Pop-Location
}
