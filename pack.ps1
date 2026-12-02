$artifacts = @('wassup', 'minwin', 'whenup')

Push-Location $PSScriptRoot
try {
    $releaseDirectory = Join-Path $PWD 'release'
    New-Item -ItemType Directory -Force -Path $releaseDirectory | Out-Null
    $version = $null
    $architecture = $null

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

        $executableArchitecture = if ($machine -eq 0x8664) {
            'x64'
        } elseif ($machine -eq 0xAA64) {
            'arm64'
        } else {
            throw "$artifact.exe uses unsupported PE machine type 0x$($machine.ToString('X4'))."
        }

        if ($null -eq $architecture) {
            $architecture = $executableArchitecture
        } elseif ($executableArchitecture -ne $architecture) {
            throw "$artifact.exe targets $executableArchitecture, expected $architecture."
        }

        $archivePath = Join-Path $releaseDirectory "$artifact-win-$architecture.zip"
        Compress-Archive -LiteralPath $executablePath -DestinationPath $archivePath -Force
        Write-Output "Created $archivePath"
    }
}
finally {
    Pop-Location
}
