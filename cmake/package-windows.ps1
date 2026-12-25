$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

$version = if ($env:GITHUB_REF_TYPE -eq 'tag') {
    $env:GITHUB_REF_NAME.Replace('/', '-')
} else {
    'git-' + $env:GITHUB_SHA.Substring(0, 12)
}
$name = "fusecraft-$version-windows-x86_64"
$package = Join-Path $PWD "package/$name"
Move-Item package/stage $package

$tools = 'cupl', 'csim', 'cbld', 'backpin', 'cfitr', 'jedinspect',
         'jededit', 'jedcompare', 'jedsim', 'jed2atf', 'jed2pld', 'jed2svf', 'fit1502', 'fit1504', 'fit1508', 'xc95fit', 'max7fit', 'machfitr',
         'fusecraft', 'fusecraft-web'
foreach ($tool in $tools) {
    if (!(Test-Path "$package/bin/$tool.exe")) {
        throw "Missing executable: $tool.exe"
    }
}
foreach ($gui in 'fusecraft', 'fusecraft-web') {
    & "$env:QT_ROOT/bin/windeployqt.exe" --release --no-translations `
        --no-compiler-runtime --include-plugins qsvgicon,qsvg "$package/bin/$gui.exe"
}
foreach ($dll in 'msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll') {
    if (!(Test-Path "$package/bin/$dll")) {
        throw "Missing Visual C++ runtime: $dll"
    }
}
foreach ($plugin in 'platforms/qwindows.dll', 'iconengines/qsvgicon.dll', 'imageformats/qsvg.dll') {
    if (!(Test-Path "$package/bin/$plugin")) {
        throw "Missing Qt plugin: $plugin"
    }
}
$icarus = "$package/share/fusecraft/iverilog"
foreach ($tool in 'bin/iverilog.exe', 'bin/vvp.exe', 'lib/ivl/ivl.exe', 'lib/ivl/ivlpp.exe') {
    if (!(Test-Path "$icarus/$tool")) {
        throw "Missing bundled timing simulator: $tool"
    }
}
if (!(Test-Path "$icarus/share/fusecraft/icarus-sources/iverilog-v13_0-sources.tar.gz")) {
    throw 'Missing Icarus source archive'
}
$ghdl = "$package/share/fusecraft/ghdl"
foreach ($file in 'bin/ghdl.exe', 'fusecraft-ghdl.json', 'lib/ghdl',
                  'sources/LICENSES.txt', 'sources/ghdl-6.1.0-sources.tar.gz') {
    if (!(Test-Path "$ghdl/$file")) {
        throw "Missing bundled VHDL synthesis file: $file"
    }
}
foreach ($library in 'atf150x_cells.v', 'xc95xl_cells.v', 'lc4k_cells.v', 'fusecraft_timing_checks.v') {
    if (!(Test-Path "$package/share/fusecraft/verilog/$library")) {
        throw "Missing timing cell library: $library"
    }
}
Copy-Item README.md, LICENSE, wincupl-extract-data $package
Copy-Item doc/windows.md "$package/WINDOWS.md"
# The notices of the code and data compiled into the programs come with the
# installation (share/fusecraft/licenses); the About dialogs link to them.
foreach ($notice in 'espresso-COPYRIGHT.txt', 'openmachxl-LICENSE.txt', 'prjcombine-LICENSE.txt', 're4k-LICENSE.txt') {
    if (!(Test-Path "$package/share/fusecraft/licenses/$notice")) {
        throw "Missing third-party notice: share/fusecraft/licenses/$notice"
    }
}
if (!(Test-Path "$icarus/share/fusecraft/icarus-sources/licenses/COPYING")) {
    throw 'Missing Icarus license'
}
if (!(Test-Path "$package/share/fusecraft/yosys/sources/LICENSES.txt")) {
    throw 'Missing Yosys notices'
}
New-Item -ItemType Directory -Force "$package/licenses", dist | Out-Null
# A copy at the top of the zip, where people who unpack it look.
Copy-Item "$package/share/fusecraft/licenses/*.txt" "$package/licenses/"
python cmake/qt-notices.py "$env:RUNNER_TEMP/QtSources" "$package/licenses/Qt"
if (!(Get-ChildItem -Recurse -File "$package/licenses/Qt" -Filter 'LGPL-3.0-only.txt' |
      Where-Object { $_.FullName -match '[\\/]qtbase[\\/]' })) {
    throw 'Missing Qt license: licenses/Qt/.../qtbase/LICENSES/LGPL-3.0-only.txt'
}

$archive = Join-Path $PWD "dist/$name.zip"
Compress-Archive -Path $package -DestinationPath $archive
"WINDOWS_ARCHIVE=$archive" >> $env:GITHUB_ENV
