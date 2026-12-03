# Profile-guided build of libmain.so (Android).
#   -Step gen    instrumented build in generated\android-build-pgogen, staged for the APK
#                (install it, play the battle you want optimized; counters go to the run's log
#                folder, Basara2Heroes[-Beta]/Logs/<run>/log/libmain.profraw, every 30 s)
#   -Step pull   adb pull of every profraw given/found, merged into generated\b\pgo\libmain.profdata
#                (several phones, weighted: tools/b-pgo-collect.sh)
#   -Step use    reconfigures generated\android-build with that profile (+ ThinLTO) and builds it
#   -Step off    reconfigures generated\android-build back to a plain build
param(
    [ValidateSet('gen', 'pull', 'use', 'off')][string]$Step,
    [string]$Serial = $env:BASARA_ADB_SERIAL,
    # Empty: every run's libmain.profraw on the phone (pgo_dump.cpp writes it to BASARA_LOG_DIR, the
    # run's log folder, or to the data dir when the app has no "All files access").
    [string[]]$Profraw = @(),
    [switch]$NoLto,
    [int]$Jobs = 6,
    [int]$TranslatedJobs = 3,
    [string]$Ndk = (Join-Path $env:LOCALAPPDATA 'Android\Sdk\ndk\28.2.13676358')
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$android = Join-Path $PSScriptRoot 'b-android.ps1'
$pgoDir = Join-Path $root 'generated\b\pgo'
$profdata = Join-Path $pgoDir 'libmain.profdata'
New-Item -ItemType Directory -Force $pgoDir | Out-Null

switch ($Step) {
    'gen' {
        & $android -Mode configure -BuildDir 'generated\android-build-pgogen' -Extra '-DMKW_PGO=generate' -TranslatedJobs $TranslatedJobs
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        & $android -Mode build -BuildDir 'generated\android-build-pgogen' -Jobs $Jobs
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        & $android -Mode stage -BuildDir 'generated\android-build-pgogen'
        'Instrumented libmain.so staged; build the APK, play, then: tools\b-pgo.ps1 -Step pull'
    }
    'pull' {
        $adb = @(); if ($Serial) { $adb = @('-s', $Serial) }
        $raws = @()
        $i = 0
        if (-not $Profraw) {
            $globs = '/sdcard/Basara2Heroes*/Logs/*/log/libmain.profraw /sdcard/Android/data/com.shiinobu.basara*/files/Logs/*/log/libmain.profraw /sdcard/Android/data/com.shiinobu.basara*/files/libmain.profraw'
            $ErrorActionPreference = 'Continue'
            $Profraw = @(& adb @adb shell "ls $globs 2>/dev/null" 2>$null | ForEach-Object { $_.Trim() } | Where-Object { $_ })
            $ErrorActionPreference = 'Stop'
        }
        foreach ($remote in $Profraw) {
            $local = Join-Path $pgoDir ("libmain-$i.profraw"); ++$i
            if (Test-Path $remote) { Copy-Item $remote $local -Force; $raws += $local; continue }
            $ErrorActionPreference = 'Continue'
            & adb @adb pull $remote $local 2>&1 | Out-Null
            $ErrorActionPreference = 'Stop'
            if ($LASTEXITCODE -eq 0 -and (Test-Path $local)) { $raws += $local; "pulled $remote" }
        }
        if (-not $raws) { throw 'no .profraw found' }
        $tool = Join-Path $Ndk 'toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-profdata.exe'
        & $tool merge -o $profdata @raws
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        # A file-local function's key starts with its source file, and the runtime's unity files are
        # in the instrumented tree (android-build-pgogen), so those keys never matched the release
        # tree (android-build) and the functions built without the profile (SB3Utage, same scripts:
        # 723 of 825 such keys). The unity files are identical in both trees: move the keys over.
        $text = "$profdata.txt"
        & $tool merge --text $profdata -o $text
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        $body = [IO.File]::ReadAllText($text)
        $body = $body.Replace('/generated/android-build-pgogen/', '/generated/android-build/').Replace('\generated\android-build-pgogen\', '\generated\android-build\')
        [IO.File]::WriteAllText($text, $body)
        & $tool merge $text -o $profdata
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        Remove-Item $text
        Get-Item $profdata | ForEach-Object { '{0:N1} MB {1}' -f ($_.Length / 1MB), $_.FullName }
    }
    'use' {
        if (-not (Test-Path $profdata)) { throw "missing $profdata (run -Step pull)" }
        $p = [IO.Path]::GetFullPath($profdata).Replace('\', '/')
        $lto = if ($NoLto) { 'OFF' } else { 'ON' }
        & $android -Mode configure -Extra @('-DMKW_PGO=use', "-DMKW_PGO_PROFILE=$p", "-DMKW_THINLTO=$lto") -TranslatedJobs $TranslatedJobs
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        # ninja does not track the .profdata: objects left from an older profile carry another
        # ProfileSummary and ThinLTO refuses to link them with the new ones.
        & (Join-Path $root 'third_party\ninja\ninja.exe') -C (Join-Path $root 'generated\android-build') -t clean | Out-Null
        & $android -Mode build -Jobs $Jobs
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        & $android -Mode stage
    }
    'off' {
        & $android -Mode configure -Extra @('-DMKW_PGO=off', '-DMKW_THINLTO=OFF')
        'Reconfigured without PGO/LTO; run b-android.ps1 -Mode build'
    }
}
