# Publishes a Hypercast release on GitHub, so installed copies find the update.
#   .\release.ps1 1.2.0      sets the version, builds, signs the installer, pushes the code, uploads the release
# Needs: gh (logged in with "gh auth login"), git, and the release key in %USERPROFILE%\.hypercast-release.
param([Parameter(Mandatory = $true)][string]$Version, [string]$Notes = '')
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location $root

gh auth status 2>$null | Out-Null
if ($LASTEXITCODE) { throw 'Log in to GitHub first: gh auth login' }
$login = gh api user --jq .login
$id = gh api user --jq .id
$repo = "$login/hypercast"
$key = Join-Path $env:USERPROFILE '.hypercast-release\update-key.bin'
if (-not (Test-Path $key)) { throw "The release key is missing: $key. Updates can only be signed with the key whose public half is in src\update_key.h." }

Set-Content "$root\version.txt" $Version -Encoding ascii
Set-Content "$root\update-repo.txt" $repo -Encoding ascii

# The code: one repository, created on the first release.
if (-not (Test-Path "$root\.git")) {
    git init -q -b main
    git config user.name $login
    git config user.email "$id+$login@users.noreply.github.com"     # GitHub's private address, not a real mailbox
}
$ErrorActionPreference = 'Continue'
gh repo view $repo 2>$null | Out-Null
$exists = $LASTEXITCODE -eq 0
$ErrorActionPreference = 'Stop'
if (-not $exists) { gh repo create $repo --public --description 'Android phone mirroring for streamers: low delay, frame generation, AI upscaling, a stage for OBS.' | Out-Null }
if (-not (git remote 2>$null | Select-String -Quiet '^origin$')) { git remote add origin "https://github.com/$repo.git" }

& "$root\build.ps1"
if ($LASTEXITCODE) { throw 'build failed' }
& "$root\build\signer.exe" sign $key "$root\release\Hypercast-Setup.exe" "$root\release\Hypercast-Setup.exe.sig"
if ($LASTEXITCODE) { throw 'signing failed' }

# git reports harmless things such as line ending notes on the error stream; judge by exit codes instead
$ErrorActionPreference = 'Continue'
git add -A 2>&1 | Out-Null
git diff --cached --quiet
if ($LASTEXITCODE) { git commit -q -m "Hypercast $Version" 2>&1 | Out-Null; if ($LASTEXITCODE) { throw 'commit failed' } }
git push -q -u origin main 2>&1 | ForEach-Object { "$_" }
if ($LASTEXITCODE) { throw 'push failed' }
if (-not $Notes) { $Notes = "Hypercast $Version. Download Hypercast-Setup.exe and run it; installed copies update themselves." }
# The notes go through a file: Windows PowerShell breaks quotation marks inside arguments to other programs.
$notesFile = Join-Path $env:TEMP "hypercast-notes-$Version.md"
[IO.File]::WriteAllText($notesFile, $Notes, (New-Object Text.UTF8Encoding $false))
gh release create "v$Version" "$root\release\Hypercast-Setup.exe" "$root\release\Hypercast-Setup.exe.sig" "$root\release\Hypercast-$Version-win64.zip" --title "Hypercast $Version" --notes-file $notesFile
if ($LASTEXITCODE) { throw 'release failed' }
$ErrorActionPreference = 'Stop'
"released https://github.com/$repo/releases/tag/v$Version"
