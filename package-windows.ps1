param(
    [string]$BuildDirectory = "$PSScriptRoot/build/windows",
    [string]$MsysPrefix = "C:/msys64/ucrt64",
    [string]$Destination = "$PSScriptRoot/build/visual-cpp2-windows-x64"
)

$ErrorActionPreference = 'Stop'
$runtime = Join-Path $MsysPrefix 'bin'
$objdump = Join-Path $runtime 'objdump.exe'
$application = Join-Path $BuildDirectory 'Visual CPP2.exe'
$loaders = 'lib/gdk-pixbuf-2.0/2.10.0'
foreach ($required in @($objdump, $application, (Join-Path $MsysPrefix "$loaders/loaders.cache"))) {
    if (!(Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required file is missing: $required"
    }
}

$bin = Join-Path $Destination 'bin'
New-Item -ItemType Directory -Force -Path $bin | Out-Null
Copy-Item -LiteralPath $application -Destination $bin
foreach ($directory in @($loaders, 'share/glib-2.0/schemas', 'share/icons', 'share/licenses')) {
    New-Item -ItemType Directory -Force -Path (Join-Path $Destination $directory) | Out-Null
}

$loaderDestination = Join-Path $Destination $loaders
Copy-Item -LiteralPath (Join-Path $MsysPrefix "$loaders/loaders.cache") -Destination $loaderDestination
$modules = @(Get-ChildItem -LiteralPath (Join-Path $MsysPrefix "$loaders/loaders") -Filter '*.dll' -File)
$moduleDestination = Join-Path $loaderDestination 'loaders'
New-Item -ItemType Directory -Force -Path $moduleDestination | Out-Null
foreach ($module in $modules) {
    Copy-Item -LiteralPath $module.FullName -Destination $moduleDestination
}

$dependencies = [System.Collections.Generic.Queue[string]]::new()
$dependencies.Enqueue($application)
foreach ($module in $modules) { $dependencies.Enqueue($module.FullName) }
$seen = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
while ($dependencies.Count) {
    $binary = $dependencies.Dequeue()
    $imports = & $objdump -p $binary
    if ($LASTEXITCODE -ne 0) { throw "Cannot inspect imports of $binary" }
    foreach ($line in $imports) {
        if ($line -notmatch '^\s*DLL Name:\s*(\S+)') { continue }
        $dll = $Matches[1]
        if (!$seen.Add($dll)) { continue }
        $source = Join-Path $runtime $dll
        if (Test-Path -LiteralPath $source -PathType Leaf) {
            Copy-Item -LiteralPath $source -Destination $bin
            $dependencies.Enqueue($source)
        } elseif ($dll -notmatch '^(api|ext)-ms-' -and
                  !(Test-Path -LiteralPath (Join-Path "$env:SystemRoot/System32" $dll))) {
            throw "Could not resolve $dll imported by $binary"
        }
    }
}

Copy-Item -LiteralPath (Join-Path $MsysPrefix 'share/glib-2.0/schemas/gschemas.compiled') `
    -Destination (Join-Path $Destination 'share/glib-2.0/schemas')
Copy-Item -LiteralPath (Join-Path $MsysPrefix 'share/gtksourceview-5') -Recurse `
    -Destination (Join-Path $Destination 'share') -Force
foreach ($theme in @('Adwaita', 'hicolor')) {
    Copy-Item -LiteralPath (Join-Path $MsysPrefix "share/icons/$theme") -Recurse `
        -Destination (Join-Path $Destination 'share/icons') -Force
}
foreach ($license in (Get-ChildItem -LiteralPath (Join-Path $MsysPrefix 'share/licenses'))) {
    Copy-Item -LiteralPath $license.FullName -Recurse -Destination (Join-Path $Destination 'share/licenses') -Force
}
$assetLicenses = Join-Path $Destination 'share/licenses/classic-cpp-crystalsvg'
New-Item -ItemType Directory -Force -Path $assetLicenses | Out-Null
Copy-Item -LiteralPath @("$PSScriptRoot/assets/crystal/NOTICE.txt", "$PSScriptRoot/assets/crystal/COPYING.LIB") `
    -Destination $assetLicenses

Write-Output (Join-Path $bin (Split-Path -Leaf $application))
