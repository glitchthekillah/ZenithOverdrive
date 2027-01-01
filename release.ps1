# Publishes ZenithOverdrive <Version>: the two exes go to the release-files branch under v<Version>/, then the
# tag is pushed and GitHub (publish.yml) makes the release with release-notes\v<Version>.md.
# Usage: .\release.ps1 1.2.2   (build the UI first with build-ui.ps1; pass -Core <exe> for a new core, else the last release's is reused)
param([Parameter(Mandatory)][string]$Version, [string]$Core = '')
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$tag = "v$Version"
$has = if ((Get-Content src\main.c -Raw) -match '#define\s+OD_VERSION\s+L"([^"]+)"') { $Matches[1] } else { 'nothing' }
if ($has -cne $Version) { throw "OD_VERSION in src\main.c says $has, not $Version. Change it, build the tray app again and pass it with -Core." }
if (!(Test-Path "release-notes\$tag.md")) { throw "Write release-notes\$tag.md first." }
$tmp = Join-Path $env:TEMP "od-release-$tag"; Remove-Item $tmp -Recurse -Force -EA SilentlyContinue
New-Item -ItemType Directory "$tmp\$tag" | Out-Null
$core = if ($Core) { $Core } else { gh release download -p ZenithOverdrive.exe -D $tmp; "$tmp\ZenithOverdrive.exe" }
Copy-Item $core "$tmp\$tag\ZenithOverdrive.exe"; Copy-Item ZenithOverdrive-UI.exe "$tmp\$tag\ZenithOverdrive-UI.exe"
Remove-Item "$tmp\ZenithOverdrive.exe" -EA SilentlyContinue
$remote = git remote get-url origin; $name = git config user.name; $mail = git config user.email
Push-Location $tmp
git init -q -b release-files; git config user.name $name; git config user.email $mail
git add -A; git commit -q -m "Release files for $tag"; git push -q --force $remote release-files
Pop-Location; Remove-Item $tmp -Recurse -Force
git tag $tag 2>$null; git push -q origin $tag
"Sent. GitHub publishes $tag in about a minute."
