# Builds the qilin tool and runs the first analysis on your copy of the game.
#
#   powershell -ExecutionPolicy Bypass -File tools\analyse-game.ps1 [-Game <path>] [-ChooseGame] [-Pull] [-AnyBuild]
#
# On Windows, "Analyse game.bat" in the project's folder runs it for you:
# double-click it. It needs Visual Studio 2022 17.10 or newer, or Visual
# Studio 2026 (with "Desktop development with C++"), and finds its CMake and
# Git itself, from any window.
# -Game is your copy: a disc image (.iso), an extracted disc's folder (the one
# holding default.xbe) or default.xbe itself. With no -Game it uses the one it
# used last (build\game-path.txt), else asks with a file picker. Everything it
# writes goes to analysis-out\<game-key>\ (never committed): the disc's file list and
# default.xbe if your copy is an image, the executable's summary and SHA-256,
# the kernel functions it imports, its functions and control flow, how its
# functions are aligned, the byte accounting, and the instruction listings.
#
# Keep this file ASCII-only and Windows PowerShell 5.1-compatible.
param(
    [string]$Game = "",
    [switch]$ChooseGame,
    [switch]$Pull,
    # Another release than the supported one (the European, say): read all
    # the same. Without it qilin stops at the first step with exit code 4.
    [switch]$AnyBuild
)
$ErrorActionPreference = "Stop"
trap {   # any failure: say what in one red line, and end with an error code
    Write-Host ""
    Write-Host "Stopped: $_" -ForegroundColor Red
    exit 1
}
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build"
$out = Join-Path $root "analysis-out"
$gameFile = Join-Path $build "game-path.txt"
$onWindows = ($PSVersionTable.PSEdition -eq "Desktop") -or $IsWindows   # Windows PowerShell 5.1 has no $IsWindows

function Invoke-Step([string]$what, [string]$exe, [string[]]$arguments) {
    Write-Host "== $what" -ForegroundColor Cyan
    & $exe @arguments
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit code $LASTEXITCODE)" }
}

# qilin's output to a file. Its messages (stderr) stay on the screen.
# $alsoOk: one more exit code that is a result, not a failure.
function Save-Output([string]$what, [string]$exe, [string[]]$arguments, [string]$file, [int]$alsoOk = 0) {
    Write-Host "== $what" -ForegroundColor Cyan
    $lines = & $exe @arguments
    if ($LASTEXITCODE -ne 0 -and $LASTEXITCODE -ne $alsoOk) { throw "$what failed (exit code $LASTEXITCODE)" }
    Set-Content -LiteralPath $file -Value $lines -Encoding UTF8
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

# A build folder CMake can't use any more: the project's folder was moved,
# renamed or copied since, or the Visual Studio it was configured for is
# gone (CMake refused it, on every try). Its configuration is made again.
function Reset-StaleBuild([string]$folder) {
    $cache = Join-Path $folder "CMakeCache.txt"
    if (-not (Test-Path -LiteralPath $cache -PathType Leaf)) { return }
    $stale = $false
    foreach ($line in @(Get-Content -LiteralPath $cache -Encoding UTF8)) {
        if ($line -match '^CMAKE_CACHEFILE_DIR:INTERNAL=(.+)$') {
            # The same folder by another name (a link to it, a short name) isn't
            # a move: a file made here is seen there.
            $mark = "here-" + [guid]::NewGuid().ToString("N")
            [IO.File]::WriteAllText((Join-Path $folder $mark), "")
            if (-not (Test-Path -LiteralPath ($Matches[1].TrimEnd('/') + "/" + $mark))) { $stale = $true }
            Remove-Item -LiteralPath (Join-Path $folder $mark)
        }
        if ($line -match '^CMAKE_GENERATOR_INSTANCE:INTERNAL=(.+)$' -and -not (Test-Path -LiteralPath $Matches[1])) { $stale = $true }
    }
    if (-not $stale) { return }
    Write-Host "The project's folder or Visual Studio has changed since the last build: configuring again." -ForegroundColor Yellow
    Remove-Item -LiteralPath $cache
    $files = Join-Path $folder "CMakeFiles"
    if (Test-Path -LiteralPath $files) { Remove-Item -LiteralPath $files -Recurse -Force }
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
Reset-StaleBuild $build
$generator = ""
if ($onWindows) {
    $vs = ""
    $vsLine = ""
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path -LiteralPath $vswhere) {
        # The newest Visual Studio with the C++ compiler, 2022 17.10 or later.
        $vsArgs = @("-latest", "-products", "*", "-version", "[17.10,", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64")
        $vs = & $vswhere @vsArgs -property installationPath | Select-Object -First 1
        $vsLine = & $vswhere @vsArgs -property catalog_productLineVersion | Select-Object -First 1
        if (-not $vs) {
            $other = & $vswhere -latest -products * -property displayName | Select-Object -First 1
            if ($other) { throw "$other can't build qilin: it needs Visual Studio 2022 17.10 or newer with 'Desktop development with C++'. Add that (and update it) in the Visual Studio Installer." }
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
    # Each reason a pull can't be done, said as it is (git's own words to a
    # redirected error stream would end the script in Windows PowerShell).
    $ErrorActionPreference = "Continue"
    $said = ((& git -C $root rev-parse --is-inside-work-tree 2>&1 | ForEach-Object { "$_" }) -join "`n")
    $inside = $LASTEXITCODE
    & git -C $root rev-parse --abbrev-ref --symbolic-full-name "@{u}" 2>&1 | Out-Null
    $upstream = $LASTEXITCODE
    $ErrorActionPreference = "Stop"
    if ($inside -ne 0 -and $said -match "dubious ownership") {
        throw "Git won't use this folder, because another Windows account owns it. To allow it, run: git config --global --add safe.directory `"$($root.Replace('\', '/'))`""
    }
    if ($inside -ne 0) { throw "this folder isn't a git clone (a downloaded .zip, say), so it can't update itself: get the project with 'git clone', or download the latest again." }
    if ($upstream -ne 0) { throw "this clone's branch follows no branch on GitHub, so there's nothing to pull: 'git checkout main' first." }
    & git -C $root pull --ff-only
    if ($LASTEXITCODE -ne 0) { throw "git pull failed (exit code $LASTEXITCODE). If you changed files in the project folder, that's why." }
}

# Your copy of the game: the one used last, else ask. (-LiteralPath: a disc
# image is often named like "Road Rage (USA) [!].iso", whose [ and ] -Path
# reads as a wildcard, and it then wasn't found.)
if (-not $Game -and -not $ChooseGame -and (Test-Path -LiteralPath $gameFile)) { $Game = ([string](Get-Content -LiteralPath $gameFile -Raw -Encoding UTF8)).Trim() }
if (-not $Game -or -not (Test-Path -LiteralPath $Game)) {
    if ($Game) { Write-Host "$Game isn't there any more: choose your copy again." -ForegroundColor Yellow }
    if (-not $onWindows) { throw "give your copy of the game with -Game <path>" }
    Add-Type -AssemblyName System.Windows.Forms
    $dialog = New-Object System.Windows.Forms.OpenFileDialog
    $dialog.Title = "Choose an Xbox disc image or default.xbe from an extracted disc"
    $dialog.Filter = "Xbox game (*.iso;*.xiso;*.001;*.xbe)|*.iso;*.xiso;*.001;*.xbe|All files (*.*)|*.*"
    $owner = New-Object System.Windows.Forms.Form -Property @{ TopMost = $true }   # else the picker can open behind the console
    try { $answer = $dialog.ShowDialog($owner) } finally { $owner.Dispose() }
    if ($answer -ne [System.Windows.Forms.DialogResult]::OK) {
        # Cancelled: what the player asked for, not a failure in red.
        Write-Host "Nothing chosen: nothing analysed."
        exit 0
    }
    $Game = $dialog.FileName
}

# Whole: without the backslash at a folder's end, which Windows PowerShell
# gives a program escaping its closing quote ("D:\My Disc" ran into the
# next argument).
$Game = (Resolve-Path -LiteralPath $Game).ProviderPath
if ($Game.TrimEnd([char]'\', [char]'/') -and -not $Game.TrimEnd([char]'\', [char]'/').EndsWith(":")) { $Game = $Game.TrimEnd([char]'\', [char]'/') }

$configure = @("-S", $root, "-B", $build)
if ($onWindows -and -not (Test-Path -LiteralPath (Join-Path $build "CMakeCache.txt"))) {
    if ($generator) { $configure += @("-G", $generator) }
    $configure += @("-A", "x64")
}
if (-not $onWindows) { $configure += "-DCMAKE_BUILD_TYPE=Release" }
Invoke-Step "Configuring" "cmake" $configure
Set-Content -LiteralPath $gameFile -Value $Game -Encoding UTF8
Invoke-Step "Building the qilin tool" "cmake" @("--build", $build, "--config", "Release", "--target", "qilin", "--parallel")
$exe = if ($onWindows) { ".exe" } else { "" }
$qilin = @((Join-Path $build "Release/qilin$exe"), (Join-Path $build "qilin$exe")) | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $qilin) { throw "built, but qilin$exe isn't where it should be" }

# qilin writes UTF-8: without this, names outside the console's code page
# came out garbled in the results.
try { [Console]::OutputEncoding = New-Object System.Text.UTF8Encoding($false) } catch { Write-Verbose "no console: $_" }
$any = @(if ($AnyBuild) { "--any-build" })
$info = & $qilin (@("info", $Game) + $any)
if ($LASTEXITCODE -eq 4 -and -not $AnyBuild) {
    # (It was "Reading the executable failed (exit code 4)", with no way on.)
    throw "this copy isn't the release the project supports (qilin says why above). Run it again with -AnyBuild to analyse it all the same, or with -ChooseGame to choose another."
}
if ($LASTEXITCODE -ne 0) {
    $code = $LASTEXITCODE
    # Not remembered: the next start asks again, not for the same bad file.
    Remove-Item -LiteralPath $gameFile
    throw "Reading the executable failed (exit code $code). Start this again to choose another copy."
}
$gameKey = $info | ForEach-Object { if ($_ -match '^game key: ([a-z0-9-]+)$') { $Matches[1] } }
if (-not $gameKey -and $AnyBuild) { $gameKey = "other-build" }   # a release no game key names
if (-not $gameKey) { throw "The executable did not match a registered game. Run qilin games for the list." }
$out = Join-Path $out $gameKey
New-Item -ItemType Directory -Force -Path $out | Out-Null
Set-Content -LiteralPath (Join-Path $out "info.txt") -Value $info -Encoding UTF8
$isFolder = Test-Path -LiteralPath $Game -PathType Container
if (-not $isFolder -and $Game -notmatch '\.xbe$') {
    # A disc image: its file list, and default.xbe out of it (a few megabytes;
    # the rest of the game stays in the image).
    Save-Output "What the disc holds" $qilin @("disc", $Game) (Join-Path $out "disc.txt")
    Invoke-Step "Extracting default.xbe" $qilin @("extract", $Game, "--out", (Join-Path $out "extracted"), "--only", "default.xbe")
}
Save-Output "Its kernel imports" $qilin (@("imports", $Game) + $any) (Join-Path $out "imports.txt")
Save-Output "Its functions and control flow (this one can take a few minutes)" $qilin (@("cfg", $Game) + $any) (Join-Path $out "cfg.txt")
Save-Output "How its functions are aligned" $qilin (@("align", $Game) + $any) (Join-Path $out "align.txt")
Save-Output "The byte accounting" $qilin (@("coverage", $Game, "--list") + $any) (Join-Path $out "coverage.txt") 3
Save-Output "Functions to review" $qilin (@("suspects", $Game) + $any) (Join-Path $out "suspects.txt")
Invoke-Step "Every reachable instruction" $qilin (@("insns", $Game, "-o", (Join-Path $out "reach.insns.txt")) + $any)
Invoke-Step "Every code section, swept" $qilin (@("insns", $Game, "--linear", "-o", (Join-Path $out "linear.insns.txt")) + $any)

Write-Host ""
Write-Host "Done. The results are in $out" -ForegroundColor Green
Write-Host "They are derived from the game: keep them on this PC (the folder is never committed)."
