param(
    [Parameter(Mandatory)]
    [string] $BuildDirectory
)

$ErrorActionPreference = 'Stop'
$executables = @('update_install_test.exe', 'fake_update.exe')
$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
& (Join-Path $build $executables[0]) --require-elevated
if ($LASTEXITCODE -ne 0) { throw 'Elevated update rejection test failed' }

# This account and its directory exist only inside the disposable Windows runner.
$id = [Guid]::NewGuid().ToString('N')
$name = 'lgtest-' + $id.Substring(0, 10)
$sandbox = Join-Path $env:PUBLIC "LGInputSwitch-test-$id"
$account = $null
try {
    New-Item -ItemType Directory -Path $sandbox | Out-Null
    $password = ConvertTo-SecureString ('Lu!7-' + [Guid]::NewGuid().ToString('N')) -AsPlainText -Force
    $account = New-LocalUser -Name $name -Password $password
    $usersGroup = [System.Security.Principal.SecurityIdentifier]::new('S-1-5-32-545')
    if (-not (Get-LocalGroupMember -SID $usersGroup | Where-Object SID -eq $account.SID)) {
        Add-LocalGroupMember -SID $usersGroup -Member $account
    }
    & icacls.exe $sandbox /grant:r "*$($account.SID.Value):(OI)(CI)M" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Could not grant access to the updater test directory' }
    foreach ($exe in $executables) {
        Copy-Item -LiteralPath (Join-Path $build $exe) -Destination $sandbox
    }
    $credential = [PSCredential]::new("$env:COMPUTERNAME\$name", $password)
    $start = @{
        FilePath = Join-Path $sandbox $executables[0]
        ArgumentList = '"' + (Join-Path $sandbox $executables[1]) + '"'
        WorkingDirectory = $sandbox
        Credential = $credential
        LoadUserProfile = $true
        RedirectStandardOutput = Join-Path $sandbox 'stdout.log'
        RedirectStandardError = Join-Path $sandbox 'stderr.log'
        Wait = $true
        PassThru = $true
    }
    $process = Start-Process @start
    Get-Content -LiteralPath $start.RedirectStandardOutput, $start.RedirectStandardError
    if ($process.ExitCode -ne 0) { throw "Standard-user updater test failed ($($process.ExitCode))" }
}
finally {
    if ($account) { Remove-LocalUser -SID $account.SID }
    if (Test-Path -LiteralPath $sandbox) { Remove-Item -LiteralPath $sandbox -Recurse -Force }
}
