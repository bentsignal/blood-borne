# Signs a file for vpk when it is ours: every program, and bbhost.dll.
param([Parameter(Mandatory)][string]$Signer, [Parameter(Mandatory)][string]$File)
$ErrorActionPreference = 'Stop'
$name = Split-Path -Leaf $File
if ($name -like '*.dll' -and $name -ne 'bbhost.dll') { exit 0 }
& $Signer -NoCache -Path $File
