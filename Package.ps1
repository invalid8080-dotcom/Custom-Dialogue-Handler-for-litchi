param([string]$Msys = 'F:/msys64')
$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    $bin = Join-Path $Msys 'ucrt64/bin'
    $env:Path = "$bin;" + $env:Path
    $compiler = (Join-Path $bin 'g++.exe').Replace('\','/')
    $ninja = (Join-Path $bin 'ninja.exe').Replace('\','/')
    & (Join-Path $bin 'cmake.exe') -S . -B build/windows-x64 -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_COMPILER=$compiler" "-DCMAKE_MAKE_PROGRAM=$ninja"
    if ($LASTEXITCODE) { throw 'Configure failed.' }
    cmake.exe --build build/windows-x64
    if ($LASTEXITCODE) { throw 'Build failed.' }

    $version = [regex]::Match((Get-Content CMakeLists.txt -Raw), 'project\(CustomDialogueHandler VERSION ([\d.]+)').Groups[1].Value
    if (!$version) { throw 'Project version could not be determined.' }
    $release = New-Item -ItemType Directory -Force (Join-Path $PSScriptRoot 'release')
    $work = New-Item -ItemType Directory -Path (Join-Path $release.FullName ("stage-" + [guid]::NewGuid().ToString('N')))
    $windows = New-Item -ItemType Directory (Join-Path $work.FullName "Custom-Dialogue-Handler-v$version-Windows-x64")
    $source = New-Item -ItemType Directory (Join-Path $work.FullName "Custom-Dialogue-Handler-v$version-Source")
    $exe = Join-Path $windows.FullName 'Custom Dialogue Handler.exe'
    Copy-Item -LiteralPath 'build/windows-x64/Custom Dialogue Handler.exe' -Destination $exe
    Copy-Item -LiteralPath 'README.md','LICENSE' -Destination $windows.FullName
    windeployqt.exe --release --no-translations --no-compiler-runtime --no-system-d3d-compiler --no-opengl-sw $exe
    if ($LASTEXITCODE) { throw 'Qt deployment failed.' }

    $files = [Collections.Generic.Queue[string]]::new()
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    Get-ChildItem -LiteralPath $windows.FullName -File -Recurse |
        Where-Object Extension -In '.dll','.exe' | ForEach-Object { $files.Enqueue($_.FullName) }
    while ($files.Count) {
        foreach ($entry in (objdump.exe -p $files.Dequeue())) {
            if ($entry -notmatch 'DLL Name:\s+(\S+\.dll)' -or !$seen.Add($Matches[1])) { continue }
            $dll = Join-Path $bin $Matches[1]
            $target = Join-Path $windows.FullName $Matches[1]
            if (!(Test-Path -LiteralPath $dll) -or (Test-Path -LiteralPath $target)) { continue }
            Copy-Item -LiteralPath $dll -Destination $target
            $files.Enqueue($target)
        }
    }

    Copy-Item -LiteralPath 'src','CMakeLists.txt','README.md','LICENSE','Package.ps1','.gitignore' -Destination $source.FullName -Recurse
    $licenses = New-Item -ItemType Directory (Join-Path $windows.FullName 'licenses')
    $licenseRoot = Join-Path $Msys 'ucrt64/share/licenses'
    foreach ($folder in 'qt6-base','zstd') {
        $path = Join-Path $licenseRoot $folder
        if (Test-Path -LiteralPath $path) { Copy-Item -LiteralPath $path -Destination $licenses.FullName -Recurse }
    }

    $process = [Diagnostics.ProcessStartInfo]::new()
    $process.FileName = $exe
    $process.Arguments = '--smoke'
    $process.UseShellExecute = $false
    $process.CreateNoWindow = $true
    $process.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    $process.Environment['QT_PLUGIN_PATH'] = ''
    $process.Environment['QT_QPA_PLATFORM'] = 'windows'
    $smoke = [Diagnostics.Process]::Start($process)
    if (!$smoke.WaitForExit(10000)) { $smoke.Kill(); throw 'Portable startup test timed out.' }
    if ($smoke.ExitCode) { throw "Portable startup failed ($($smoke.ExitCode))." }

    foreach ($folder in $windows,$source) {
        $archive = Join-Path $release.FullName ($folder.Name + '.zip')
        Compress-Archive -LiteralPath $folder.FullName -DestinationPath $archive -CompressionLevel Optimal -Force
        Get-Item -LiteralPath $archive | Select-Object FullName,Length
    }
} finally {
    Pop-Location
}
