# Is the built website (frontend/dist) newer than the sources?
# Prints "fresh" or "stale" - start-website.bat uses it to decide between serving the
# built app (starts in about a second) and rebuilding it first.
$ErrorActionPreference = 'SilentlyContinue'
$fe = Join-Path (Split-Path -Parent $PSScriptRoot) 'frontend'
$targets = @('src', 'index.html', 'vite.config.ts', 'package.json') | ForEach-Object { Join-Path $fe $_ }
$newest = Get-ChildItem -Path $targets -Recurse -File |
  ForEach-Object { $_.LastWriteTimeUtc } |
  Sort-Object -Descending |
  Select-Object -First 1
$dist = Join-Path $fe 'dist\index.html'
if (-not (Test-Path $dist)) { Write-Output 'stale'; exit 0 }
$distTime = (Get-Item $dist).LastWriteTimeUtc
if ($newest -and $newest -gt $distTime) { Write-Output 'stale' } else { Write-Output 'fresh' }
