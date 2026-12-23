# SPDX-License-Identifier: BSD-2-Clause
"""Embed the built interface and a runnable example in the native service."""
from pathlib import Path
import sys
import xml.etree.ElementTree as ET

assets, examples, output = map(Path, sys.argv[1:])
modules = Path(__file__).parent / 'frontend/node_modules'
notices = []
for package in ('react', 'react-dom', 'scheduler', 'lucide-react',
                'monaco-editor', '@vscode/diff', 'dompurify', 'marked',
                'fflate',
                '@fontsource-variable/inter', '@fontsource-variable/jetbrains-mono'):
    folder = modules / package
    license_file = next((folder / name for name in ('LICENSE', 'LICENSE.md', 'LICENSE.txt')
                         if (folder / name).is_file()), None)
    if not license_file:
        raise SystemExit(f'Missing license for {package}')
    notices.append(f'=== {package} ===\n\n{license_file.read_text(encoding="utf-8")}')
    extra = folder / 'ThirdPartyNotices.txt'
    if extra.is_file():
        notices.append(extra.read_text(encoding='utf-8'))
# The code and data compiled into FuseCraft's own programs, which both the
# native service and the browser build run.
source = Path(__file__).resolve().parents[2]
for title, path in (('Espresso', 'third_party/espresso/COPYRIGHT'),
                    ('XC9500XL device tables (Project Combine)', 'third_party/prjcombine/LICENSE-0BSD.txt'),
                    ('ispMACH 4000 device tables (RE4k)', 'third_party/re4k/LICENSE-MIT.txt')):
    notices.append(f'=== {title} ===\n\n' + (source / path).read_text(encoding='utf-8'))
(assets / 'licenses.txt').write_text('\n\n'.join(notices), encoding='utf-8')
if str(output) == '-':
    with (assets / 'licenses.txt').open('a', encoding='utf-8') as stream:
        stream.write('\n\n=== FuseCraft ===\n\n' + (source / 'LICENSE').read_text(encoding='utf-8'))
        if (assets / 'wasm/OpenMACHXL-LICENSE.txt').is_file():
            stream.write('\n\n=== OpenMACHXL ===\n\n' +
                         (assets / 'wasm/OpenMACHXL-LICENSE.txt').read_text(encoding='utf-8'))
        stream.write('\n\n=== Emscripten runtime ===\n\n' +
                     (assets / 'wasm/Emscripten-LICENSE.txt').read_text(encoding='utf-8'))
        stream.write('\n\n=== Yosys and ABC ===\n\n'
                     'The Verilog synthesizer is a separate program.\n'
                     'Its sources: wasm/yosys/sources/yosys-0.71.tar.gz\n\n' +
                     (assets / 'wasm/yosys/LICENSES.txt').read_text(encoding='utf-8'))
        stream.write('\n\n=== Icarus Verilog ===\n\n'
                     'The timing simulator is a separate GPL-licensed program.\n'
                     'Complete corresponding sources, build scripts and patches:\n'
                     'wasm/iverilog-v13_0-sources.tar.gz\n\n')
        for name in ('Icarus-COPYING.txt', 'Icarus-COPYING.lesser.txt'):
            stream.write((assets / 'wasm' / name).read_text(encoding='utf-8') + '\n')
        stream.write('\n\n=== GHDL ===\n\n'
                     'The VHDL synthesizer is a separate GPL-licensed program.\n'
                     'Complete corresponding sources, adapters and build recipes:\n'
                     'wasm/ghdl/sources/ghdl-6.1.0-sources.tar.gz\n\n')
        stream.write((assets / 'wasm/ghdl/LICENSES.txt').read_text(encoding='utf-8') + '\n')
    raise SystemExit(0)
root = ET.Element('RCC')
web = ET.SubElement(root, 'qresource', prefix='/web')
for path in sorted(assets.rglob('*')):
    if path.is_file():
        ET.SubElement(web, 'file', alias=path.relative_to(assets).as_posix()).text = str(path)
demo = ET.SubElement(root, 'qresource', prefix='/examples')
for name in ('counter.pld', 'counter.si'):
    ET.SubElement(demo, 'file', alias=name).text = str(examples / name)
ET.ElementTree(root).write(output, encoding='utf-8', xml_declaration=True)
