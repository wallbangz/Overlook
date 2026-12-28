# Checks Overlook.zip before it is published: exactly the four files, each with something in it, the exe that was
# built and tested in this run, and for a tag the tag's own version.
# Usage: check-zip.ps1 -Zip Overlook.zip -Exe bin\Overlook.exe -Ref refs/tags/v0.2.0
param([Parameter(Mandatory)][string]$Zip, [Parameter(Mandatory)][string]$Exe, [string]$Ref = '')
$ErrorActionPreference = 'Stop'

$dir = Join-Path ([IO.Path]::GetTempPath()) ([Guid]::NewGuid())
Expand-Archive -Path $Zip -DestinationPath $dir
$files = @(Get-ChildItem $dir -Recurse -File | Sort-Object Name)
$names = $files.Name -join ', '
if ($names -ne 'LICENSE, OFL.txt, Overlook.exe, README.md') { throw "The zip holds: $names" }
foreach ($f in $files) { if ($f.Length -eq 0) { throw "$($f.Name) is empty" } }

$inZip = Join-Path $dir 'Overlook.exe'
$hash = (Get-FileHash $inZip -Algorithm SHA256).Hash
if ($hash -ne (Get-FileHash $Exe -Algorithm SHA256).Hash) { throw 'The exe in the zip is not the one that was tested' }
$version = (Get-Item $inZip).VersionInfo.ProductVersion
if ($Ref -like 'refs/tags/*' -and $Ref -ne "refs/tags/v$version") { throw "$Ref, but the exe says $version" }
"Overlook $version, exe SHA-256 $hash, zip SHA-256 $((Get-FileHash $Zip -Algorithm SHA256).Hash)"
