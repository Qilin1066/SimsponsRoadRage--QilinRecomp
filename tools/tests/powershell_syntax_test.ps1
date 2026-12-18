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
foreach ($name in @("Quote-GamePath", "Get-VsGenerator", "Read-DiscFolder")) {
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
# Visual Studio 2026 is built with its own generator, not 2022's.
Assert-Same "Get-VsGenerator 2022" (Get-VsGenerator "2022") "Visual Studio 17 2022"
Assert-Same "Get-VsGenerator 2026" (Get-VsGenerator "2026") "Visual Studio 18 2026"
Assert-Same "Get-VsGenerator unknown" (Get-VsGenerator "2019") ""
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
} finally {
    [IO.Directory]::Delete($scratch, $true)
}
Write-Host "build-roadrage.ps1's helpers work"
