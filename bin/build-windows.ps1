# Run in the Qt 6.8.3 MinGW 64-bit environment.
param([switch]$Run, [switch]$Test, [switch]$Package, [ValidateRange(1, 256)][int]$Jobs = 4)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/..").Path
$build = Join-Path $root 'build/windows'

function Build-Project($name, $project) {
    $dir = Join-Path $build $name
    New-Item -ItemType Directory -Force $dir | Out-Null
    Push-Location $dir
    try {
        & qmake $project CONFIG+=portable CONFIG+=release CONFIG-=debug_and_release
        if ($LASTEXITCODE) { throw "qmake failed for $project" }
        & mingw32-make "-j$Jobs"
        if ($LASTEXITCODE) { throw "Compilation failed for $project" }
    } finally { Pop-Location }
}

Build-Project app "$root/tenfold.pro"
$app = Join-Path $build 'app/tenfold.exe'
foreach ($model in Get-ChildItem "$root/extras/*.tfq") {
    $destination = Join-Path (Split-Path $app) $model.Name
    if (!(Test-Path $destination) -or (Get-Item $destination).LastWriteTimeUtc -ne $model.LastWriteTimeUtc) {
        Copy-Item $model.FullName $destination -Force
    }
}

if ($Test) {
    Build-Project tests "$root/tests/tenfold_tests.pro"
    $tests = Join-Path $build 'tests/tenfold_tests.exe'
    $oldTier = $env:TENFOLD_TIER
    $oldTests = $env:TENFOLD_TESTS
    $oldStems = $env:TENFOLD_STEMS_MODEL
    $oldRestore = $env:TENFOLD_RESTORE_MODEL
    try {
        $env:TENFOLD_STEMS_MODEL = "$root/extras/htdemucs.tfq"
        $env:TENFOLD_RESTORE_MODEL = "$root/extras/apollo.tfq"
        $env:TENFOLD_TIER = 'dev'
        $list = & $tests --list dev
        if ($LASTEXITCODE -or !$list) { throw 'Could not list the dev tier' }
        foreach ($line in $list) {
            $fields = $line.Split(' ')
            $env:TENFOLD_TESTS = $fields[1]
            # Splat an array even when a suite names just one case.
            $cases = $fields[2..($fields.Length - 1)]
            & $tests @cases
            if ($LASTEXITCODE) { throw "$line failed" }
        }
    } finally {
        $env:TENFOLD_TIER = $oldTier
        $env:TENFOLD_TESTS = $oldTests
        $env:TENFOLD_STEMS_MODEL = $oldStems
        $env:TENFOLD_RESTORE_MODEL = $oldRestore
    }
}

if ($Package) {
    # Start with an empty staging folder so removed plugins cannot leak into a ZIP.
    $stage = Join-Path $build ("stage-" + [guid]::NewGuid())
    New-Item -ItemType Directory $stage | Out-Null
    try {
        Copy-Item $app, "$root/extras/*.tfq", "$root/LICENSE", "$root/extras/LICENSE-*", "$root/src/fonts/OFL.txt" $stage
        & windeployqt --release --compiler-runtime --qmldir "$root/src" "$stage/tenfold.exe"
        if ($LASTEXITCODE) { throw 'Qt deployment failed' }
        # The screenshot and check commands also need the offscreen platform.
        $plugins = & qmake -query QT_INSTALL_PLUGINS
        if ($LASTEXITCODE) { throw 'Could not locate Qt plugins' }
        Copy-Item "$plugins/platforms/qoffscreen.dll" "$stage/platforms" -Force
        $zip = Join-Path $build 'tenfold-windows-x64.zip'
        Compress-Archive "$stage/*" $zip -Force
        Write-Host $zip
    } finally { Remove-Item -LiteralPath $stage -Recurse -Force }
}

if ($Run) {
    Start-Process -FilePath $app
}
