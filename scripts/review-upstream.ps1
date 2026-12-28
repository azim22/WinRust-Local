param([Parameter(Mandatory)][ValidatePattern('^v\d+\.\d+\.\d+$')][string]$Tag)
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath (Split-Path $PSScriptRoot -Parent)
if ((git remote get-url upstream).Trim() -ne 'https://github.com/HuhDept/WinRust.git') { throw 'Unexpected upstream URL' }
$ref = "refs/tags/upstream-$Tag"
git fetch --no-tags upstream "refs/tags/${Tag}:$ref"
if ($LASTEXITCODE) { throw 'Fetch failed; no source merged' }
git show -s --format='%H %s' $ref
git diff --stat b2ee254914cfebaad4c1947e008626592fca28b8 $ref
git diff --name-status b2ee254914cfebaad4c1947e008626592fca28b8 $ref
Write-Output 'Read-only review completed. No merge, cherry-pick, build or publication was performed.'
