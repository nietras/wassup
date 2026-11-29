$compilerOptions = @(
    '/nologo', '/O1', '/GS-', '/Gs1048576', '/Zl', '/Oi-', '/std:c17', '/Wall',
    '/wd4711', '/wd4820', '/wd5045',
    '/external:anglebrackets', '/external:W3'
)
# wassup uses one thread and fixed stack buffers below 1 MiB, so commit the full
# stack and avoid chkstk.obj while retaining the dependency-free executable.
$linkerOptions = @(
    '/ENTRY:main', '/NODEFAULTLIB', '/MACHINE:X64', '/DYNAMICBASE',
    '/NXCOMPAT', '/ALIGN:16', '/IGNORE:4108', '/OPT:REF', '/OPT:ICF',
    '/STACK:1048576,1048576'
)
$libraries = @('kernel32.lib', 'user32.lib', 'psapi.lib')

Push-Location $PSScriptRoot
try {
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
        throw 'cl.exe was not found. Run this script from a Visual Studio Developer PowerShell.'
    }

    & rc.exe /nologo /fo wassup.res wassup.rc
    if (-not $?) {
        throw 'wassup resource compilation failed.'
    }

    & cl.exe @compilerOptions wassup.c /link @linkerOptions /SUBSYSTEM:CONSOLE `
        @libraries wassup.res
    if (-not $?) {
        throw 'wassup compilation failed.'
    }

    & rc.exe /nologo /fo minwin.res minwin.rc
    if (-not $?) {
        throw 'minwin resource compilation failed.'
    }

    & cl.exe @compilerOptions minwin.c /link @linkerOptions /SUBSYSTEM:WINDOWS `
        kernel32.lib user32.lib minwin.res
    if (-not $?) {
        throw 'minwin compilation failed.'
    }
}
finally {
    Pop-Location
}
