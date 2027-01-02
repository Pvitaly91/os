param([switch]$Update)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
. "$root\tools\modules.ps1"
$lines=@('// Generated from assets/icons by tools/uifx/icon-sources.ps1.','#pragma once','static const char* const ui_icon_sources[]={')
foreach($name in Get-UiIconNames){
    $svg=[IO.File]::ReadAllText("$root\assets\icons\$name").Trim()
    if(!$svg.Length -or $svg.Length -gt 2048 -or $svg -match '[^\x20-\x7e]'){throw "Invalid SVG source: $name"}
    $lines+='    "'+$svg.Replace('\','\\').Replace('"','\"')+'",'
}
$lines+='};'
$expected=($lines -join "`n")+"`n"
$target="$root\src\graphics\ui_icon_sources.h"
if($Update){[IO.File]::WriteAllText($target,$expected,[Text.UTF8Encoding]::new($false))}
if([IO.File]::ReadAllText($target).Replace("`r`n","`n") -cne $expected){throw 'SVG fallback mismatch. Run icon-sources.ps1 -Update'}
Write-Host "PASS unified SVG resource source registry"
