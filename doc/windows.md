# Windows binaries

Extract the Windows x64 ZIP to a directory of your choice. Start
`bin/fusecraft.exe` for the editor and its waveform editor (**Run > Waveform Editor**).
The command-line tools are in the same directory and run from PowerShell
or Command Prompt. Keep the DLLs and plugin directories beside them.
Run `bin/fusecraft-web.exe C:\path\to\project` for the browser workspace.
Its Stop button terminates the compiler and its fitter subprocesses;
Ctrl+C or Ctrl+Break in the launching console shuts down the workspace.

The FuseCraft binaries are built with Visual C++ 2022. The archive includes the
Visual C++ runtime and Qt libraries; no development environment is needed.
Yosys, GHDL and Icarus are bundled as separate native programs for HDL
synthesis and timing simulation. Keep their directories under
`share/fusecraft` with the application.

The archive includes `share/fusecraft/fusecraft.dl`, the default device library
with 787 device mnemonics. The tools find it beside `bin`; no download or
Python installation is needed to use the binaries.

To build from source, install Visual Studio 2022 with the C++ desktop
workload, CMake 3.21 or newer, Python 3 and a Qt 6 MSVC 2022 x64 kit. For example:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH=C:/Qt/6.8.3/msvc2022_64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Qt is dynamically linked. Its license texts are in `licenses/Qt`; the
matching Qt source is available from <https://download.qt.io/archive/qt/>.
The notices of the code and data compiled into FuseCraft's programs
(Espresso, OpenMACHXL, Project Combine, RE4k) are in `licenses` at the top
of the zip and in `share\fusecraft\licenses`;
Help > About lists all third-party components with links to their notices.
