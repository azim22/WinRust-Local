# Runs real file/encoder tests as a fresh standard user on an ephemeral GitHub-hosted Windows runner.
# Never creates accounts or changes ACLs on a developer's computer.
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'This test is restricted to disposable GitHub-hosted runners.'
}
function Find-TestExe([string]$package, [string]$target, [string[]]$extra) {
    $lines = & cargo test --locked --release -p $package @extra --no-run --message-format=json
    if ($LASTEXITCODE) { throw "Could not compile $package test binary" }
    $found = @($lines | ForEach-Object {
        $x = $_ | ConvertFrom-Json
        if ($x.reason -eq 'compiler-artifact' -and $x.target.name -eq $target -and $x.profile.test -and $x.executable) { $x.executable }
    } | Select-Object -Unique)
    if ($found.Count -ne 1) { throw "Expected one test executable for $package; found $($found.Count)" }
    return $found[0]
}
$common = Find-TestExe 'winrust-common' 'winrust_common' @('--lib')
$topbar = Find-TestExe 'topbar' 'topbar' @('--bin','topbar')
$name = 'wrqa' + [Guid]::NewGuid().ToString('N').Substring(0,10)
$pass = ConvertTo-SecureString ('Aa7!' + [Guid]::NewGuid().ToString('N')) -AsPlainText -Force
$acct = New-LocalUser -Name $name -Password $pass -Description 'Disposable WinRust standard-user regression'
try {
    $users = Get-LocalGroup -SID 'S-1-5-32-545'
    if (-not (Get-LocalGroupMember -Group $users | Where-Object SID -eq $acct.SID)) {
        Add-LocalGroupMember -Group $users -Member $acct
    }
    $sid = $acct.SID.Value
    $qa = Join-Path $env:PUBLIC ('WinRust-QA-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $qa | Out-Null
    $readRights = '*{0}:(OI)(CI)RX' -f $sid
    $writeRights = '*{0}:(OI)(CI)M' -f $sid
    & icacls $qa /inheritance:r /grant:r '*S-1-5-32-544:(OI)(CI)F' '*S-1-5-18:(OI)(CI)F' $readRights
    if ($LASTEXITCODE) { throw 'Could not restrict QA root' }
    $scratch = Join-Path $qa 'scratch'
    $protected = Join-Path $qa 'protected'
    New-Item -ItemType Directory -Path $scratch,$protected | Out-Null
    & icacls $scratch /grant:r $writeRights
    if ($LASTEXITCODE) { throw 'Could not grant standard user scratch access' }
    $fixture = Join-Path $protected 'keep.txt'
    [IO.File]::WriteAllText($fixture, 'keep')
    Copy-Item -LiteralPath $common -Destination (Join-Path $qa 'common-tests.exe')
    Copy-Item -LiteralPath $topbar -Destination (Join-Path $qa 'topbar-tests.exe')
    @'
$ErrorActionPreference = 'Stop'
$env:TEMP = Join-Path $PSScriptRoot 'scratch'
$env:TMP = $env:TEMP
$env:WINRUST_QA_PROTECTED = Join-Path $PSScriptRoot 'protected'
$log = Join-Path $env:TEMP 'result.log'
Start-Transcript -Path $log
try {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    if (([Security.Principal.WindowsPrincipal]::new($id)).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'The test process is unexpectedly an administrator.'
    }
    & (Join-Path $PSScriptRoot 'common-tests.exe') user_fs::tests --nocapture
    if ($LASTEXITCODE) { throw 'Standard user file tests failed' }
    & (Join-Path $PSScriptRoot 'common-tests.exe') --ignored --exact user_fs::tests::standard_qa_cannot_modify_protected_fixture --nocapture
    if ($LASTEXITCODE) { throw 'Denied-access fixture test failed' }
    & (Join-Path $PSScriptRoot 'topbar-tests.exe') --exact shot::capture::a_picture_is_written_in_every_format_and_replaces_the_old_one --nocapture
    if ($LASTEXITCODE) { throw 'Standard user screenshot encoding failed' }
    Write-Host 'STANDARD USER QA PASSED'
} finally {
    Stop-Transcript
}
'@ | Set-Content -LiteralPath (Join-Path $qa 'child.ps1') -Encoding utf8
    $cred = [PSCredential]::new(('.\' + $name), $pass)
    $exe = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    $child = Join-Path $qa 'child.ps1'
    $argsLine = '-NoProfile -NonInteractive -File "{0}"' -f $child
    $service = Get-Service -Name seclogon
    if ($service.Status -ne "Running") { Start-Service -Name seclogon }
    $p = Start-Process -FilePath $exe -Credential $cred -LoadUserProfile -WorkingDirectory $qa -ArgumentList $argsLine -PassThru -Wait
    $log = Join-Path $scratch 'result.log'
    if (-not (Test-Path -LiteralPath $log)) { throw "Standard user did not produce a log (exit $($p.ExitCode))" }
    $output = Get-Content -LiteralPath $log -Raw
    Write-Host $output
    if ($p.ExitCode -ne 0 -or $output -notmatch 'STANDARD USER QA PASSED' -or [IO.File]::ReadAllText($fixture) -ne 'keep') {
        throw "Standard user regression failed (exit $($p.ExitCode))"
    }
} finally {
    # Disable just the temporary test account; the hosted runner is discarded after CI.
    Disable-LocalUser -Name $name
}
