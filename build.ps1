[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string] $Ue4ssSource,

    [Parameter(Mandatory = $true)]
    [string] $Ue4ssDll,
    [switch] $TraceButcher
)

$ErrorActionPreference = 'Stop'
$source = (Resolve-Path -LiteralPath $Ue4ssSource).Path
$loader = (Resolve-Path -LiteralPath $Ue4ssDll).Path
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudio) { throw 'Visual Studio with the MSVC x64 tools is required.' }
$env:Path = "$(Split-Path -Parent $vswhere);$env:Path"
$vcvars = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'
$environment = & cmd.exe /d /c "call `"$vcvars`" >nul && set"
if ($LASTEXITCODE -ne 0) { throw 'Could not initialize the MSVC x64 tools.' }
foreach ($line in $environment) {
    if ($line -match '^([^=]+)=(.*)$') {
        [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
    }
}

$build = Join-Path $PSScriptRoot 'build'
$package = Join-Path $PSScriptRoot 'dist/EnemyRandomizer'
if ($TraceButcher) {
    $package = Join-Path $PSScriptRoot 'dist/diagnostic/EnemyRandomizer'
    $env:CL = "$env:CL /DTRACE_BUTCHER"
}
$dlls = Join-Path $package 'dlls'
New-Item -ItemType Directory -Force $build, $dlls | Out-Null

# Generate a small import library from the installed loader so the build can
# link against the same UE4SS DLL that will load the mod.
$exports = & dumpbin.exe /nologo /exports $loader
if ($LASTEXITCODE -ne 0) { throw 'Could not read UE4SS DLL exports.' }
$symbols = foreach ($line in $exports) {
    if ($line -match '^\s+\d+\s+[\da-fA-F]+\s+[\da-fA-F]+\s+(\?\S+)') { $Matches[1] }
}
if (-not ($symbols -like '??0CppUserModBase@*')) { throw 'The UE4SS C++ mod constructor export is missing.' }
$definition = Join-Path $build 'UE4SS.def'
$importLibrary = Join-Path $build 'UE4SS.lib'
@('LIBRARY UE4SS.dll', 'EXPORTS') + $symbols | Set-Content -LiteralPath $definition -Encoding Ascii
& lib.exe /nologo /machine:x64 "/def:$definition" "/out:$importLibrary"
if ($LASTEXITCODE -ne 0) { throw 'Could not build the UE4SS import library.' }

function Get-Dependency($Name, $Repository, $Tag, $Header) {
    $checkout = Join-Path $build $Name
    $cache = Join-Path $PSScriptRoot "../OfflineCoop/build/$Name"
    if (Test-Path "$cache/$Header") { return $cache }
    if (-not (Test-Path -LiteralPath (Join-Path $checkout $Header))) {
        & git.exe -c advice.detachedHead=false clone --quiet --depth 1 --branch $Tag $Repository $checkout | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "Could not obtain the UE4SS dependency $Name." }
    }
    return $checkout
}

# These are the header-only build inputs pinned by UE4SS ba9c125.
$imgui = Get-Dependency imgui 'https://github.com/ocornut/imgui.git' 'v1.92.1' 'imgui.h'
$textEdit = Get-Dependency textedit 'https://github.com/UE4SS-RE/ImGuiColorTextEdit.git' 'v1.2.0' 'TextEditor.h'
$fmt = Get-Dependency fmt 'https://github.com/fmtlib/fmt.git' '11.2.0' 'include/fmt/format.h'
$includes = @((Join-Path $source 'UE4SS/include'), $imgui, $textEdit, (Join-Path $fmt 'include'))
$includes += 'include/Unreal', 'include/Unreal/Core', 'generated_include' |
    ForEach-Object { Join-Path $source "deps/first/Unreal/$_" }
$includes += Get-ChildItem -LiteralPath (Join-Path $source 'deps/first') -Directory |
    ForEach-Object { Join-Path $_.FullName 'include' } | Where-Object { Test-Path -LiteralPath $_ }
$zydis = Get-Dependency zydis 'https://github.com/zyantific/zydis.git' 'v4.1.1' 'include/Zydis/Zydis.h'
if (-not (Test-Path "$zydis/dependencies/zycore/include/Zycore/Zycore.h")) {
    & git.exe -C $zydis submodule update --init --depth 1 dependencies/zycore
    if ($LASTEXITCODE -ne 0) { throw 'Could not obtain Zycore headers.' }
}
$includes += @("$zydis/include","$zydis/dependencies/zycore/include")
$includeFlags = $includes | ForEach-Object { "/I$_" }
& cl.exe /nologo /EHsc /std:c++latest /O2 "/Fo:$build/tests.obj" "/Fe:$build/tests.exe" "$PSScriptRoot/tests.cpp"
if ($LASTEXITCODE) { throw "Test compilation failed" }
& "$build/tests.exe"
if ($LASTEXITCODE) { throw "Shuffle tests failed" }
& cl.exe /nologo /LD /MD /EHsc /std:c++latest /O2 /utf-8 /DFMT_HEADER_ONLY /DUNICODE /D_UNICODE /DUE_BUILD_SHIPPING=1 @includeFlags `
    /DPLATFORM_WINDOWS /DPLATFORM_MICROSOFT /DOVERRIDE_PLATFORM_HEADER_NAME=Windows /DUBT_COMPILED_PLATFORM=Win64 `
    "/Fo:$build/main.obj" "/Fe:$dlls/main.dll" (Join-Path $PSScriptRoot 'main.cpp') `
    /link $importLibrary "/IMPLIB:$build/EnemyRandomizer.lib"
if ($LASTEXITCODE -ne 0) { throw 'Could not build EnemyRandomizer.' }

$enabled = Join-Path $package 'enabled.txt'
if (-not (Test-Path -LiteralPath $enabled)) { New-Item -ItemType File -Path $enabled | Out-Null }
Copy-Item "$PSScriptRoot/README.txt" $package -Force
if ($TraceButcher) {
    @'
EnemyRandomizer 0.7.29-trace, standalone and authoritative co-op host test build. Clients skip local rolls.
[EnemySetup] tableRoute=true enables plain rolls on verified equipment-table slots. route=plain logs each redirected initialization.
[EnemyWorld] shows authority. [EnemyBirth] shows original and resulting classes. Armed slots can also draw VGUnarmed plain enemies.
[EnemyBinding] marks incompatible draws skipped for retained team units. [EnemyBirth] compares actual and configured unit classes at possession.
[EnemyRule] compares actual and configured unit classes and the active target rule. [EnemyRuleResume] releases a stalled failed cast with a verified attack target.
[EnemyHold] marks a tracked live pawn preventing a premature spawner reroll.
All eligible families share the resident scan. Original Butcher slots are randomized too. EnemyBirth includes default VGAIUnit spawns. Resident misses use hash-only lookup. Crowded specialist families yield to alternatives on early plain draws.
After 6 seconds idle, tracked replacements can retry ATTACK against their current hostile target twice per target engagement.
[EnemyUnit] shows command (0 standby, 1 move, 2 attack, 254 none), targets and permissions. [EnemyCombat] shows command attempts.
For ordered units only the same active attack target can be refreshed. Other orders are preserved.
[EnemySight] shows AI perception for matching attack targets. [EnemyCombat] retarget reports controller refresh.
[EnemyBoard] records the behavior tree targets. [EnemyBoardRepair] shows empty actor keys restored on confirmed attacks.
[EnemyFacing] reports line of sight, yaw errors, turns and perception listener updates. Only visible targets can trigger turns.
[EnemyAction] logs the base action and event flags. [EnemyTree] checks the assigned tree and tick status. [EnemyOpener] logs a request, not proof it executed.
For a stalled attack, try a visible in-range opener from the active action library, after each fresh idle window (3 seconds after two attempts).
After a verified fallback action, Bloody Butcher can reassess after 0.45s idle on the same target. Native branches retain priority.
[EnemyStride] logs collision-aware movement input after a failed path and measured displacement. [EnemyNav] compares movement settings.
[EnemyApproach] records a projected path toward a visible target. A second stall without an opener can try a short walk. No tree reload.
[EnemyRecovery] path/direct codes are 0 failed, 1 already there, 2 accepted, -1 skipped/unavailable. Direct walking requires a short level step with a projected midpoint. Use a disposable encounter.
In Wasteland, approach the original boss and a randomized Butcher if
available. Stay close for 10 seconds, attack once, and wait 10 seconds.
[EnemyFollow] tracks live pawns including Ghospet every ~750 ms, one per frame.
Save the [EnemyFollow] and [EnemyAI] lines from UE4SS.log before restarting the game.
baseline=true indicates a pawn matching its original class. A dash means no object,
and -1 means unavailable. nav is GetMoveStatus, not proof of path success.
The tree field is the configured spawner asset. running and paused come
from the spawned controller's brain. Restore the regular DLL after testing.
'@ | Set-Content "$package/TRACE.txt" -Encoding ASCII
}
Compress-Archive -Path $package -DestinationPath "$package.zip" -Force
Write-Output $package
