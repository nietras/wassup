$version = '0.0.3'
$versionParts = $version.Split('.')
if ($versionParts.Count -ne 3) {
    throw "Version '$version' must contain major, minor, and patch components."
}

$resourceOptions = @(
    "/dAPP_VERSION_MAJOR=$($versionParts[0])",
    "/dAPP_VERSION_MINOR=$($versionParts[1])",
    "/dAPP_VERSION_PATCH=$($versionParts[2])"
)

$compilerOptions = @(
    '/nologo', '/O1', '/GS-', '/Zl', '/Oi-', '/std:c17', '/Wall',
    '/wd4711', '/wd4820', '/wd5045',
    '/external:anglebrackets', '/external:W3'
)
$linkerOptions = @(
    '/ENTRY:main', '/NODEFAULTLIB', '/DYNAMICBASE',
    '/NXCOMPAT', '/ALIGN:16', '/IGNORE:4108', '/OPT:REF', '/OPT:ICF'
)
$libraries = @('kernel32.lib', 'user32.lib', 'psapi.lib')

Push-Location $PSScriptRoot
try {
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
        throw 'cl.exe was not found. Run this script from a Visual Studio Developer PowerShell.'
    }

    & rc.exe /nologo @resourceOptions /fo wassup.res wassup.rc
    if (-not $?) {
        throw 'wassup resource compilation failed.'
    }

    # wassup uses one thread and fixed stack buffers below 1 MiB, so commit the
    # full stack and avoid chkstk.obj while retaining the dependency-free executable.
    & cl.exe @compilerOptions /Gs1048576 wassup.c /link @linkerOptions `
        /STACK:1048576,1048576 /SUBSYSTEM:CONSOLE `
        @libraries wassup.res
    if (-not $?) {
        throw 'wassup compilation failed.'
    }

    & rc.exe /nologo @resourceOptions /fo whenup.res whenup.rc
    if (-not $?) {
        throw 'whenup resource compilation failed.'
    }

    & cl.exe @compilerOptions whenup.c /link @linkerOptions /SUBSYSTEM:CONSOLE `
        kernel32.lib user32.lib dwmapi.lib whenup.res
    if (-not $?) {
        throw 'whenup compilation failed.'
    }

    & rc.exe /nologo @resourceOptions /fo minwin.res minwin.rc
    if (-not $?) {
        throw 'minwin resource compilation failed.'
    }

    & cl.exe @compilerOptions minwin.c /link @linkerOptions /SUBSYSTEM:WINDOWS `
        kernel32.lib user32.lib minwin.res
    if (-not $?) {
        throw 'minwin compilation failed.'
    }

    & cl.exe @compilerOptions mincli.c /link @linkerOptions /SUBSYSTEM:CONSOLE `
        kernel32.lib
    if (-not $?) {
        throw 'mincli compilation failed.'
    }
}
finally {
    Pop-Location
}
