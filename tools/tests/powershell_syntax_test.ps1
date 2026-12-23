# Parse our launchers on every machine with PowerShell, without game files.
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
foreach ($relative in @("tools/build-roadrage.ps1", "tools/analyse-game.ps1")) {
    $tokens = $null
    $parseErrors = $null
    $ast = [System.Management.Automation.Language.Parser]::ParseFile(
        (Join-Path $root $relative), [ref]$tokens, [ref]$parseErrors)
    if ($parseErrors.Count) {
        throw "${relative}: $($parseErrors | Out-String)"
    }
    # A disc's or the project's folder may have [ or ] in its name, which
    # -Path and Start-Process's folder and redirect paths read as wildcards:
    # files are named with -LiteralPath, and Start-Process is given escaped
    # paths (Get-LiteralPattern).
    $commands = $ast.FindAll({ param($n) $n -is [System.Management.Automation.Language.CommandAst] }, $true)
    foreach ($command in $commands) {
        $name = $command.GetCommandName()
        $line = $command.Extent.StartLineNumber
        $elements = $command.CommandElements
        if ($name -in @("Set-Content", "Get-Content", "Test-Path", "Add-Content", "Out-File")) {
            $literal = $elements | Where-Object {
                $_ -is [System.Management.Automation.Language.CommandParameterAst] -and $_.ParameterName -eq "LiteralPath" }
            if (-not $literal) { throw "${relative}:${line}: $name without -LiteralPath" }
        }
        if ($name -eq "Start-Process") {
            for ($k = 0; $k -lt $elements.Count; ++$k) {
                $p = $elements[$k]
                if ($p -isnot [System.Management.Automation.Language.CommandParameterAst]) { continue }
                if ($p.ParameterName -notin @("RedirectStandardOutput", "RedirectStandardError", "RedirectStandardInput", "WorkingDirectory")) { continue }
                $value = if ($p.Argument) { $p.Argument } else { $elements[$k + 1] }
                if ($value.Extent.Text -notmatch '^\(Get-LiteralPattern ') {
                    throw "${relative}:${line}: Start-Process -$($p.ParameterName) $($value.Extent.Text) isn't escaped (Get-LiteralPattern)"
                }
            }
        }
    }
    Write-Host "Parsed $relative"
}

# build-roadrage.ps1's helpers that need no Visual Studio, game or window,
# taken from the script and run here.
$tokens = $null
$parseErrors = $null
$script = [System.Management.Automation.Language.Parser]::ParseFile(
    (Join-Path $root "tools/build-roadrage.ps1"), [ref]$tokens, [ref]$parseErrors)
foreach ($name in @("Quote-GamePath", "Get-VsGenerator", "Read-DiscFolder", "Remove-LastSeparator", "Find-DiscImage", "Reset-StaleBuild",
                  "Invoke-Quietly", "Get-FailureHint", "Get-FirstErrors", "Get-PullFailure")) {
    $definition = $script.Find({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq $name }, $true)
    if (-not $definition) { throw "build-roadrage.ps1 has no function $name" }
    . ([scriptblock]::Create($definition.Extent.Text))
}
function Assert-Same($what, $got, $want) {
    if ($got -cne $want) { throw "${what}: got [$got], want [$want]" }
}
# A drive's root keeps its backslash, doubled so the closing quote isn't escaped.
Assert-Same "Quote-GamePath root" (Quote-GamePath 'E:\') '"E:\\"'
Assert-Same "Quote-GamePath folder" (Quote-GamePath 'D:\My Games\Road Rage [USA]') '"D:\My Games\Road Rage [USA]"'
# A folder's last backslash goes, or it would escape the quote Windows
# PowerShell puts after it; a drive's root keeps its own.
Assert-Same "Remove-LastSeparator folder" (Remove-LastSeparator 'D:\My Disc\') 'D:\My Disc'
Assert-Same "Remove-LastSeparator plain" (Remove-LastSeparator 'D:\My Disc') 'D:\My Disc'
Assert-Same "Remove-LastSeparator root" (Remove-LastSeparator 'E:\') 'E:\'
Assert-Same "Remove-LastSeparator Unix root" (Remove-LastSeparator '/') '/'
# Visual Studio 2026 is built with its own generator, not 2022's.
Assert-Same "Get-VsGenerator 2022" (Get-VsGenerator "2022") "Visual Studio 17 2022"
Assert-Same "Get-VsGenerator 2026" (Get-VsGenerator "2026") "Visual Studio 18 2026"
Assert-Same "Get-VsGenerator unknown" (Get-VsGenerator "2019") ""
# A failed step is told by its cause, and by its first error among other files' progress.
$output = @("  lifted_01.cpp", "D:\g\lifted_07.cpp(12,3): fatal error C1060: compiler is out of heap space [D:\g\qilin_run.vcxproj]", "  lifted_08.cpp", "  0 errors: none")
if (-not (Get-FailureHint ($output -join "`n")).Contains("memory")) { throw "Get-FailureHint: out of memory isn't told" }
if (-not (Get-FailureHint "LINK : fatal error LNK1104: cannot open file 'D:\g\Release\qilin_run.exe'").Contains("in use")) { throw "Get-FailureHint: a file in use isn't told" }
Assert-Same "Get-FailureHint unknown" (Get-FailureHint "lifted.cpp(1): error C2065: undeclared") ""
Assert-Same "Get-FirstErrors" ((Get-FirstErrors $output 5) -join "|") $output[1]
if (-not (Get-PullFailure "fatal: unable to access 'https://github.com/': Could not resolve host: github.com").Contains("internet")) { throw "Get-PullFailure: no connection isn't told" }
if (-not (Get-PullFailure "error: Your local changes to the following files would be overwritten by merge:").Contains("changed")) { throw "Get-PullFailure: changed files aren't told" }
if (-not (Get-PullFailure "fatal: Not possible to fast-forward, aborting.").Contains("commits")) { throw "Get-PullFailure: own commits aren't told" }
# A program that fails with a message ends neither the script nor silently.
$said = Invoke-Quietly (Get-Process -Id $PID).Path @("-NoProfile", "-Command", "[Console]::Error.WriteLine('fatal: said so'); exit 3")
Assert-Same "Invoke-Quietly exit code" $LASTEXITCODE 3
if (-not $said.Contains("fatal: said so")) { throw "Invoke-Quietly: got [$said]" }
$scratch = Join-Path ([IO.Path]::GetTempPath()) ("qilin-ps-test-" + [guid]::NewGuid().ToString("N") + " [1]")
[IO.Directory]::CreateDirectory($scratch) | Out-Null
try {
    # The remembered disc folder, written as UTF-8 without a byte order mark
    # (PowerShell 7's Set-Content), read back whole by Windows PowerShell too.
    $remembered = "C:\Spiele\R" + [char]0xF6 + "ad Rage [" + [char]0x30B0 + "]"
    $discFile = Join-Path $scratch "disc-folder.txt"
    [IO.File]::WriteAllText($discFile, $remembered + "`r`n", (New-Object System.Text.UTF8Encoding($false)))
    Assert-Same "Read-DiscFolder" (Read-DiscFolder) $remembered
    $discFile = Join-Path $scratch "none.txt"
    Assert-Same "Read-DiscFolder missing" (Read-DiscFolder) ""
    # A disc image: chosen itself, or the only one in the folder chosen (a
    # split one is its first part); not of an extracted disc's folder, and
    # not when there are several.
    $first = Join-Path $scratch "Road Rage.1.iso"
    [IO.File]::WriteAllText($first, "x")
    Assert-Same "Find-DiscImage file" (Find-DiscImage $first) $first
    Assert-Same "Find-DiscImage folder" (Find-DiscImage $scratch) $first
    [IO.File]::WriteAllText((Join-Path $scratch "Road Rage.2.iso"), "x")
    Assert-Same "Find-DiscImage split" (Find-DiscImage $scratch) $first
    [IO.File]::WriteAllText((Join-Path $scratch "Other.xiso"), "x")
    Assert-Same "Find-DiscImage several" (Find-DiscImage $scratch) ""
    [IO.File]::Delete((Join-Path $scratch "Other.xiso"))
    [IO.File]::WriteAllText((Join-Path $scratch "default.xbe"), "x")
    Assert-Same "Find-DiscImage extracted" (Find-DiscImage $scratch) ""
    Assert-Same "Find-DiscImage nothing" (Find-DiscImage (Join-Path $scratch "gone")) ""
    # A build folder: left alone where it was made and its Visual Studio is
    # there; configured again once moved, or once that Visual Studio is gone.
    $made = Join-Path $scratch "build"
    $cache = Join-Path $made "CMakeCache.txt"
    $here = $made.Replace("\", "/")
    foreach ($case in @(
            @("in place", "CMAKE_CACHEFILE_DIR:INTERNAL=$here`nCMAKE_GENERATOR_INSTANCE:INTERNAL=$here`n", $true),
            @("moved", "CMAKE_CACHEFILE_DIR:INTERNAL=$here-before`n", $false),
            @("no Visual Studio", "CMAKE_CACHEFILE_DIR:INTERNAL=$here`nCMAKE_GENERATOR_INSTANCE:INTERNAL=$here/gone`n", $false))) {
        [IO.Directory]::CreateDirectory((Join-Path $made "CMakeFiles")) | Out-Null
        [IO.File]::WriteAllText($cache, $case[1])
        Reset-StaleBuild $made
        Assert-Same "Reset-StaleBuild $($case[0])" (Test-Path -LiteralPath $cache) $case[2]
        Assert-Same "Reset-StaleBuild $($case[0]), CMakeFiles" (Test-Path -LiteralPath (Join-Path $made "CMakeFiles")) $case[2]
    }
} finally {
    [IO.Directory]::Delete($scratch, $true)
}
Write-Host "build-roadrage.ps1's helpers work"
