# Windows 10+ can use ntdll TppWorkerThread instances to load DLLs in parallel.
# MaxLoaderThreads is read from this per-executable Image File Execution
# Options key before DllMain and the main entry point run. Value 1 keeps loading
# on the initial thread; 0 selects Windows' default loader-thread behavior.
#
# This is an undocumented loader compatibility option, not a thread-pool API:
# https://ntdoc.m417z.com/rtl_user_process_parameters
# https://stackoverflow.com/questions/42789199/
#
# The HKLM setting requires elevation and applies to every launch with the same
# executable file name. Use -Remove to restore Windows' default behavior.
[CmdletBinding(DefaultParameterSetName = 'Set')]
param(
    [string] $Executable = 'minwin.exe',
    [Parameter(ParameterSetName = 'Set')]
    [ValidateRange(0, 16)]
    [int] $LoaderThreads = 1,
    [Parameter(ParameterSetName = 'Remove')]
    [switch] $Remove
)

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = [Security.Principal.WindowsPrincipal]::new($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    $arguments = @(
        '-NoProfile',
        '-ExecutionPolicy', 'Bypass',
        '-File', "`"$PSCommandPath`"",
        '-Executable', "`"$Executable`""
    )
    if ($Remove) {
        $arguments += '-Remove'
    } else {
        $arguments += @('-LoaderThreads', $LoaderThreads)
    }

    $process = Start-Process powershell.exe -Verb RunAs `
        -ArgumentList $arguments -Wait -PassThru
    exit $process.ExitCode
}

$executableName = [IO.Path]::GetFileName($Executable)
if ([string]::IsNullOrWhiteSpace($executableName)) {
    throw 'Executable must contain a file name.'
}

$key = "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\" `
    + "Image File Execution Options\$executableName"

if ($Remove) {
    if (Test-Path -LiteralPath $key) {
        $properties = (Get-ItemProperty -LiteralPath $key).PSObject.Properties.Name
        if ($properties -contains 'MaxLoaderThreads') {
            Remove-ItemProperty -LiteralPath $key -Name MaxLoaderThreads
        }
    }
    Write-Output "Removed MaxLoaderThreads for $executableName."
    return
}

New-Item -Path $key -Force | Out-Null
New-ItemProperty -Path $key -Name MaxLoaderThreads -PropertyType DWord `
    -Value $LoaderThreads -Force | Out-Null
Write-Output "Set MaxLoaderThreads=$LoaderThreads for $executableName."
