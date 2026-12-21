# Builds the game in one go from the source, as the build scripts of
# ApbArcade--QilinRecomp and PunchOutWii--QilinRecomp do: the recompiler, the lift of your disc's
# default.xbe, then the game. Run it again after a `git pull`: only what
# changed is rebuilt (the lift leaves unchanged files alone).
#
#   powershell -ExecutionPolicy Bypass -File tools\build-roadrage.ps1 [-Disc <folder>] [-Run] [-Pull] [-ChooseDisc] [-Play]
#
# On Windows, "Play Road Rage.bat" and "Update Road Rage.bat" in the project's
# folder run it for you: double-click them. It needs Visual Studio 2022
# 17.10 or newer, or Visual Studio 2026 (with "Desktop development with
# C++"), and finds its CMake and Git itself, from any window. With no -Disc it uses the folder it used
# last (build-game\disc-folder.txt), else asks with a folder picker: the
# extracted disc, the folder holding default.xbe. -Run starts the game after;
# -Pull fetches the latest code first; -Play starts it straight away if it's
# already built. The game's messages go to build-game\run.log.
param(
    [string]$Disc = "",
    [switch]$Run,
    [switch]$Pull,
    [switch]$ChooseDisc,
    [switch]$Play
)
$ErrorActionPreference = "Stop"
trap {
    Write-Host ""
    Write-Host "Stopped: $_" -ForegroundColor Red
    exit 1
}
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build-game"
$gen = Join-Path $build "gen"
$discFile = Join-Path $build "disc-folder.txt"
$log = Join-Path $build "run.log"
$onWindows = ($PSVersionTable.PSEdition -eq "Desktop") -or $IsWindows   # Windows PowerShell 5.1 has no $IsWindows
$exe = if ($onWindows) { ".exe" } else { "" }

function Find-Built([string]$name) {
    @((Join-Path $build "Release/$name$exe"), (Join-Path $build "$name$exe")) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } |
        ForEach-Object { [IO.Path]::GetFullPath($_) } | Select-Object -First 1
}

# As UTF-8, as it is written: Windows PowerShell would otherwise read a file
# without a byte order mark (PowerShell 7 writes none) in the system's code
# page, and a folder with an accented letter in its name wasn't found.
function Read-DiscFolder {
    if (Test-Path -LiteralPath $discFile -PathType Leaf) { return ([string](Get-Content -LiteralPath $discFile -Raw -Encoding UTF8)).Trim() }
    return ""
}

# The CMake generator for a Visual Studio product line (vswhere's
# catalog_productLineVersion); none for one this script doesn't know, and
# CMake picks the newest Visual Studio itself.
function Get-VsGenerator([string]$productLine) {
    switch ($productLine) {
        "2022" { return "Visual Studio 17 2022" }
        "2026" { return "Visual Studio 18 2026" }
    }
    return ""
}

# The game, if this build of it is running (Windows: its log is open and its
# program can't be replaced while it runs, which failed the build at the link).
function Get-RunningGame([string]$game) {
    if (-not $onWindows -or -not $game) { return $null }
    $full = [IO.Path]::GetFullPath($game)
    Get-Process -Name ([IO.Path]::GetFileNameWithoutExtension($full)) -ErrorAction SilentlyContinue |
        Where-Object { try { $_.Path -and [string]::Equals([IO.Path]::GetFullPath($_.Path), $full, [StringComparison]::OrdinalIgnoreCase) } catch { $false } } |
        Select-Object -First 1
}

# Paths are named with -LiteralPath: -Path reads [ and ] as wildcards, and an
# extracted disc's folder is often named like "Road Rage (USA) [!]", which
# then matched nothing (default.xbe "missing", asked for again and again).
# Start-Process reads its folder and redirect paths as wildcards too, so
# those are given escaped (a log file must exist for its escaped name to
# resolve). Its argument list is joined into one command line unquoted, so
# a folder with a space in it is quoted; backslashes before the closing
# quote are doubled so a drive's root stays whole.
function Get-LiteralPattern([string]$path) { [Management.Automation.WildcardPattern]::Escape($path) }
function Quote-GamePath([string]$path) { '"' + [regex]::Replace($path, '(\\+)$', '$1$1') + '"' }

function Start-Game([string]$game, [string]$disc) {
    if (Get-RunningGame $game) {
        Write-Host "The Simpsons: Road Rage is already running." -ForegroundColor Yellow
        return
    }
    if ($onWindows) {
        $command = "`"`"$game`" $(Quote-GamePath $disc) > `"$log`" 2>&1`""
        Start-Process -FilePath "cmd.exe" -ArgumentList @("/s", "/c", $command) -WorkingDirectory (Get-LiteralPattern (Split-Path -Parent $game)) -WindowStyle Hidden
    } else {
        Set-Content -LiteralPath $log -Value $null
        Start-Process -FilePath $game -ArgumentList @((Quote-GamePath $disc)) -RedirectStandardOutput (Get-LiteralPattern $log)
    }
    Write-Host "The game's messages go to $log"
}

if ($Play) {
    $built = Find-Built "qilin_run"
    $last = Read-DiscFolder
    # A disc folder moved or renamed since: the game started hidden and
    # stopped at once with nothing on the screen. Asked for again below.
    if ($built -and $last -and (Test-Path -LiteralPath (Join-Path $last "default.xbe") -PathType Leaf)) {
        Start-Game $built $last
        exit 0
    }
    if ($built -and $last) { Write-Host "$last isn't there any more: choose the disc's folder again." -ForegroundColor Yellow }
    else { Write-Host "The Simpsons: Road Rage isn't built yet: building it now. The first build takes 10 to 40 minutes." }
    $Run = $true
}

function Invoke-Step([string]$what, [string]$program, [string[]]$arguments) {
    Write-Host "== $what" -ForegroundColor Cyan
    & $program @arguments
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit code $LASTEXITCODE)" }
}

# CMake and Git: on the PATH, else the ones Visual Studio installs, else the usual places.
function Add-Tool([string]$name, [string[]]$folders) {
    if (Get-Command $name -ErrorAction SilentlyContinue) { return $true }
    foreach ($f in $folders) {
        if ($f -and (Test-Path -LiteralPath (Join-Path $f "$name.exe"))) {
            $env:PATH = "$f;$env:PATH"
            return $true
        }
    }
    return $false
}
$generator = ""
if ($onWindows) {
    $vs = ""
    $vsLine = ""
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path -LiteralPath $vswhere) {
        # The newest Visual Studio with the C++ compiler, 2022 17.10 or later: one
        # without "Desktop development with C++" can't build, and was picked
        # when it was the newest installed.
        $vsArgs = @("-latest", "-products", "*", "-version", "[17.10,", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64")
        $vs = & $vswhere @vsArgs -property installationPath | Select-Object -First 1
        $vsLine = & $vswhere @vsArgs -property catalog_productLineVersion | Select-Object -First 1
        if (-not $vs) {
            $other = & $vswhere -latest -products * -property displayName | Select-Object -First 1
            $otherVersion = & $vswhere -latest -products * -property installationVersion | Select-Object -First 1
            if ($other) {
                throw "$other ($otherVersion) can't build the game: it needs Visual Studio 2022 17.10 or newer with 'Desktop development with C++'. Add that (and update it) in the Visual Studio Installer."
            }
        }
    }
    $ide = if ($vs) { Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft" } else { "" }
    $haveCmake = Add-Tool "cmake" @($(if ($ide) { Join-Path $ide "CMake\CMake\bin" }), (Join-Path $env:ProgramFiles "CMake\bin"))
    $haveGit = Add-Tool "git" @((Join-Path $env:ProgramFiles "Git\cmd"), $(if ($ide) { Join-Path $ide "TeamFoundation\Team Explorer\Git\cmd" }))
    if (-not $vs) { throw "Visual Studio 2022 (17.10 or newer) or 2026 wasn't found. Install it (the free Community edition) with 'Desktop development with C++'." }
    if (-not $haveCmake) { throw "CMake wasn't found. In the Visual Studio Installer, add 'C++ CMake tools for Windows'." }
    $generator = Get-VsGenerator $vsLine
    # An older CMake on the PATH may not know the newest Visual Studio: its own CMake does.
    if ($generator -and -not (Test-Path -LiteralPath (Join-Path $build "CMakeCache.txt")) -and
        -not ((& cmake --help) -join "`n").Contains($generator)) {
        $bundled = Join-Path $ide "CMake\CMake\bin"
        if (-not (Test-Path -LiteralPath (Join-Path $bundled "cmake.exe"))) {
            throw "This CMake ($((Get-Command cmake).Source)) doesn't know $generator. Update CMake, or add 'C++ CMake tools for Windows' in the Visual Studio Installer."
        }
        $env:PATH = "$bundled;$env:PATH"
    }
    if ($Pull -and -not $haveGit) { throw "Git wasn't found. Install Git for Windows (git-scm.com), or add 'Git for Windows' in the Visual Studio Installer." }
} elseif (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    throw "CMake isn't installed."
}

if ($Pull) {
    Write-Host "== Getting the latest code" -ForegroundColor Cyan
    if (-not (Get-Command git -ErrorAction SilentlyContinue)) { throw "Git isn't installed, so the code can't be updated." }
    # Each reason a pull can't be done, said as it is.
    & git -C $root rev-parse --is-inside-work-tree 2>$null | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "this folder isn't a git clone (a downloaded .zip, say), so it can't update itself: get the project with 'git clone', or download the latest again." }
    & git -C $root rev-parse --abbrev-ref --symbolic-full-name "@{u}" 2>$null | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "this clone's branch follows no branch on GitHub, so there's nothing to pull: 'git checkout main' first." }
    $before = & git -C $root rev-parse HEAD
    & git -C $root pull --ff-only
    if ($LASTEXITCODE -ne 0) { throw "git pull failed (exit code $LASTEXITCODE). If you changed files in the project folder, that's why ('git status' lists them)." }
    $after = & git -C $root rev-parse HEAD
    if ($before -ne $after) {
        # This copy of the script was read before the pull: the new one builds the new code.
        $again = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $PSCommandPath)
        if ($Disc) { $again += @("-Disc", $Disc) }
        if ($Run) { $again += "-Run" }
        if ($ChooseDisc) { $again += "-ChooseDisc" }
        & (Get-Process -Id $PID).Path @again
        exit $LASTEXITCODE
    }
}

# The extracted disc: the one used last, else ask.
if (-not $Disc -and -not $ChooseDisc -and (Test-Path -LiteralPath $discFile -PathType Leaf)) { $Disc = Read-DiscFolder }
while (-not $Disc -or -not (Test-Path -LiteralPath (Join-Path $Disc "default.xbe") -PathType Leaf)) {
    if ($Disc -and (Test-Path -LiteralPath $Disc -PathType Leaf) -and ([IO.Path]::GetExtension($Disc) -in @(".iso", ".xiso"))) {
        Write-Host "$Disc is an Xbox disc image: the source build takes the extracted disc. Extract it (extract-xiso, xdvdfs, or this project's 'qilin extract <image> --out <folder>') and choose that folder." -ForegroundColor Yellow
    } elseif ($Disc) { Write-Host "$Disc has no default.xbe: choose the extracted disc's folder (it holds default.xbe, the .rcf files and the art, movies and sound folders)." -ForegroundColor Yellow }
    if (-not $onWindows) { throw "give the extracted disc with -Disc <folder>" }
    Add-Type -AssemblyName System.Windows.Forms
    $dialog = New-Object System.Windows.Forms.FolderBrowserDialog
    $dialog.Description = "Choose your extracted The Simpsons: Road Rage disc: the folder that holds default.xbe"
    $dialog.ShowNewFolderButton = $false
    $owner = New-Object System.Windows.Forms.Form -Property @{ TopMost = $true }   # else the picker can open behind the console
    try { $answer = $dialog.ShowDialog($owner) } finally { $owner.Dispose() }
    if ($answer -ne [System.Windows.Forms.DialogResult]::OK) { throw "no disc folder chosen" }
    $Disc = $dialog.SelectedPath
}
# Whole: a relative -Disc was saved and passed as it was, and the game,
# started in its own folder, then looked for the disc there; and "E:\"
# trimmed to "E:" named that drive's current folder, not its root.
$Disc = (Resolve-Path -LiteralPath $Disc).ProviderPath
$xbe = Join-Path $Disc "default.xbe"

# The recompiler first, then the lift, then the game from the lifted code.
$configure = @("-S", $root, "-B", $build, "-DQILIN_GEN_DIR=$gen")
if ($onWindows -and -not (Test-Path -LiteralPath (Join-Path $build "CMakeCache.txt"))) {
    if ($generator) { $configure += @("-G", $generator) }
    $configure += @("-A", "x64")
}
if (-not $onWindows) { $configure += "-DCMAKE_BUILD_TYPE=Release" }
New-Item -ItemType Directory -Force -Path $gen | Out-Null
Invoke-Step "Configuring" "cmake" $configure
Set-Content -LiteralPath $discFile -Value $Disc -Encoding UTF8
Invoke-Step "Building the recompiler" "cmake" @("--build", $build, "--config", "Release", "--target", "qilin", "--parallel")
$qilin = Find-Built "qilin"
if (-not $qilin) { throw "built, but qilin$exe isn't where it should be" }
# What the folder is, in a sentence for the player, as build-roadrage.sh
# asks it: another game or release, or a copy missing its art, movies or
# sound (which built for half an hour, then showed the game's disc error).
Write-Host "== Checking the disc" -ForegroundColor Cyan
$identity = (& $qilin identify $Disc --json --build roadrage) -join "`n"
if ($LASTEXITCODE -ne 0) {
    $message = try { ($identity | ConvertFrom-Json).message } catch { "" }
    if (-not $message) { $message = "$Disc can't be used (qilin identify: $identity)" }
    throw "$message This port needs The Simpsons: Road Rage, the USA release (EA-019), extracted to a folder."
}
Invoke-Step "Recompiling default.xbe into C++" $qilin @("lift", $xbe, "--out", $gen)
if ((Test-Path -LiteralPath (Join-Path $gen "failures.txt") -PathType Leaf) -and (Get-Item -LiteralPath (Join-Path $gen "failures.txt")).Length -gt 0) {
    throw "qilin couldn't recompile all of default.xbe (see $(Join-Path $gen "failures.txt"))"
}
Invoke-Step "Configuring with the recompiled code" "cmake" @("-S", $root, "-B", $build)
if (Get-RunningGame (Find-Built "qilin_run")) {
    throw "The Simpsons: Road Rage is running, so it can't be rebuilt: close it, then start this again."
}
Invoke-Step "Building The Simpsons: Road Rage (the first time compiles the whole game: 10 to 40 minutes)" "cmake" @("--build", $build, "--config", "Release", "--target", "qilin_run", "--parallel")
$game = Find-Built "qilin_run"
if (-not $game) { throw "built, but qilin_run$exe isn't where it should be" }

Write-Host "Built: $game" -ForegroundColor Green
if ($Run) {
    Write-Host "Starting The Simpsons: Road Rage..."
    Start-Game $game $Disc
} else {
    Write-Host "Run it with:  & `"$game`" `"$Disc`""
}
