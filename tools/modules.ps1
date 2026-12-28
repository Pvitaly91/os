# The same finite registry is compiled into the kernel and host tools.
function Get-ModuleSpecs {
    $seen=@{}
    foreach ($line in Get-Content -LiteralPath "$PSScriptRoot\..\src\core\modules.def") {
        if ($line -match '^\s*(//.*)?$') { continue }
        if ($line -cnotmatch '^OS_MODULE\((\d+), (\w+), "([A-Z0-9]{1,8}\.(?:DRV|APP|LIB))", (Driver|Program|Panel|Library), (0x[0-9a-f]+), (DRIVERS|LIBS|APPS|SYSTEM|TOOLS|SETTINGS)\)$') {
            throw "Bad module declaration: $line"
        }
        $name=$Matches[3]
        $role=$Matches[4]
        $address=$Matches[5]
        $folder=$Matches[6]
        if (($role -eq 'Driver' -and $folder -cne 'DRIVERS') -or ($role -eq 'Library' -and $folder -cne 'LIBS') -or ($role -in 'Program','Panel' -and $folder -notin 'APPS','SYSTEM','TOOLS','SETTINGS')) { throw "Invalid install folder: $name / $folder" }
        if ($seen.ContainsKey($name)) { throw "Duplicate module $name" }
        $seen[$name]=$true
        $stem=[IO.Path]::GetFileNameWithoutExtension($name).ToLowerInvariant()
        if ($name -ceq 'FILES.APP') { $stem='manager' }
        $entry=if ($role -eq 'Driver') { 'driver_main' } elseif ($role -eq 'Panel') { 'panel_main' } elseif ($role -eq 'Library') { "$($stem)_main" } else { 'app_main' }
        $source=if ($role -eq 'Driver') { "platform/x86/drivers/$stem.c" } elseif ($role -eq 'Library') { "src/libs/$stem.c" } else { "src/apps/$stem.cpp" }
        if ($name -ceq 'GUI.LIB') { $source='src/libs/gui.cpp' }
        [pscustomobject]@{ Name=$name; Role=$role; Folder=$folder; Base=$address; Stem=$stem; Source=$source; Entry=$entry }
    }
    if (!$seen.Count) { throw 'Empty module registry' }
}

