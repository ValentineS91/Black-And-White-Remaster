#requires -Version 7.0
# Build and check only in a new output folder. No install step.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateNotNullOrEmpty()][string]$OutputDirectory
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (!$IsWindows) { throw 'Windows and the .NET Framework 4.x compiler are required.' }
$csc = Join-Path ([Environment]::GetFolderPath('Windows')) 'Microsoft.NET\Framework\v4.0.30319\csc.exe'
if (![IO.File]::Exists($csc)) { throw 'Install the .NET Framework 4.x compiler.' }
$dest = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$parent = [IO.Directory]::GetParent($dest)
if (!$parent -or !$parent.Exists -or $dest -notmatch '^[A-Za-z]:\\' -or $dest.Substring(2).Contains(':')) {
    throw 'Use a fresh output folder on a local drive with an existing parent.'
}
while ($parent) {
    if ($parent.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Linked output directory refused.' }
    $parent = $parent.Parent
}
if (Test-Path -LiteralPath $dest) { throw 'The output folder must be new.' }
$manifest = Join-Path $PSScriptRoot 'src/nexus.manifest'
$sources = @(
    Join-Path $PSScriptRoot 'src/AdvancedCatalog.cs'
    Join-Path $PSScriptRoot 'src/AdvancedGraphicsForm.cs'
    Join-Path $PSScriptRoot 'src/AssemblyInfo.cs'
    Join-Path $PSScriptRoot 'src/EnhancedEdition.cs'
    Join-Path $PSScriptRoot 'tests/EnhancedSelectorTests.cs'
    Join-Path $PSScriptRoot 'src/EnhancedSelectors.cs'
    Join-Path $PSScriptRoot 'src/EnhancedStartup.cs'
    Join-Path $PSScriptRoot 'tests/EnhancedTests.cs'
    Join-Path $PSScriptRoot 'src/GameSessionLifecycle.cs'
    Join-Path $PSScriptRoot 'src/GraphicsOptions.cs'
    Join-Path $PSScriptRoot 'src/HardwareReport.cs'
    Join-Path $PSScriptRoot 'src/LargeAddress.cs'
    Join-Path $PSScriptRoot 'tests/LargeAddressTests.cs'
    Join-Path $PSScriptRoot 'src/LauncherCore.cs'
    Join-Path $PSScriptRoot 'tests/LauncherSelfTest.cs'
    Join-Path $PSScriptRoot 'src/LauncherUi.cs'
    Join-Path $PSScriptRoot 'src/ProfileState.cs'
    Join-Path $PSScriptRoot 'src/Program.cs'
    Join-Path $PSScriptRoot 'src/RealWeatherService.cs'
    Join-Path $PSScriptRoot 'src/ReparsePath.cs'
    Join-Path $PSScriptRoot 'src/SaveMessages.cs'
    Join-Path $PSScriptRoot 'src/SaveService.cs'
    Join-Path $PSScriptRoot 'tests/SessionLifecycleTests.cs'
    Join-Path $PSScriptRoot 'src/WindowPresentation.cs'
    Join-Path $PSScriptRoot 'src/ZipIntegrity.cs'
)
foreach ($path in @($manifest) + $sources) {
    if (![IO.File]::Exists($path)) { throw "Missing source file $path" }
}
$null = New-Item -ItemType Directory -Path $dest
$outExe = Join-Path $dest 'Play Black & White.exe'
$argsList = @(
    '/nologo', '/codepage:65001', '/target:winexe', '/platform:x86', '/optimize+', '/warn:4', '/warnaserror+',
    ('/out:' + $outExe),
    ('/win32manifest:' + $manifest),
    '/reference:System.dll',
    '/reference:System.Core.dll',
    '/reference:System.Drawing.dll',
    '/reference:System.Windows.Forms.dll',
    '/reference:System.IO.Compression.dll',
    '/reference:System.IO.Compression.FileSystem.dll',
    '/reference:System.Xml.dll',
    '/reference:System.Xml.Linq.dll'
) + $sources

$icon = Join-Path $dest 'launcher.ico'
& (Join-Path $PSScriptRoot 'New-LauncherIcon.ps1') -Path $icon
& $csc '/define:REMASTER_ICON,STANDARD_TERRAIN_DEFAULT' "/win32icon:$icon" @argsList
if ($LASTEXITCODE -ne 0) { throw "Launcher compilation failed ($LASTEXITCODE)" }

$fixtures = Join-Path $dest 'fixtures'
$p = Start-Process -FilePath $outExe -ArgumentList ('--self-test "' + $fixtures + '"') -WorkingDirectory $dest -WindowStyle Hidden -Wait -PassThru
$report = Join-Path $fixtures 'launcher-self-test.txt'
if ($p.ExitCode -ne 0 -or ![IO.File]::Exists($report)) { throw 'Launcher self-test failed.' }
$passed = @(Get-Content -LiteralPath $report | Where-Object { $_ -cmatch '^PASS ' })
if (!$passed.Count) { throw 'Empty launcher fixture report.' }
"PASS $($passed.Count) launcher checks"
foreach ($pair in @('EnhancedStartup,StartupTests','HardwareReport,HardwareReportTests')) {
    $unit, $fixture = $pair.Split(',')
    $testExe = Join-Path $fixtures "$fixture.exe"
    $source = Join-Path $PSScriptRoot "src/$unit.cs"
    $test = Join-Path $PSScriptRoot "tests/$fixture.cs"
    & $csc /nologo /codepage:65001 /target:exe /platform:x86 /warn:4 /warnaserror+ "/out:$testExe" $source $test
    if ($LASTEXITCODE) { throw "Could not compile $fixture" }
    $lines = @(& $testExe $fixtures)
    if ($LASTEXITCODE -or !$lines.Count) { throw "$fixture failed" }
    $lines | Set-Content -LiteralPath (Join-Path $fixtures "$fixture.txt") -Encoding utf8
    $lines[-1]
}
Get-FileHash -LiteralPath $outExe -Algorithm SHA256
