#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Fit and simulate designs whose source paths contain spaces and quotes."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', required=True, type=Path)
    parser.add_argument('--library', required=True, type=Path)
    parser.add_argument('--yosys', default=os.environ.get('LINCUPL_YOSYS') or shutil.which('yosys'))
    parser.add_argument('--icarus-prefix', type=Path)
    args = parser.parse_args()
    suffix = '.exe' if os.name == 'nt' else ''
    bindir = args.bin.resolve()
    library = args.library.resolve()
    env = dict(os.environ, LINCUPL_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    if args.icarus_prefix:
        iverilog = args.icarus_prefix.resolve() / 'bin' / ('iverilog' + suffix)
    else:
        iverilog = shutil.which('iverilog')
    rtl = bool(args.yosys and iverilog and Path(iverilog).is_file())
    if rtl:
        env['LINCUPL_IVERILOG'] = str(iverilog)
    checks = 0

    # Relative arguments keep the short-path case short even when the OS's
    # temporary directory has a long name. The long case exercises the
    # compiler's change-directory adaptation as well.
    cases = [('short dir', 'plain'), ('short dir', "logic's part"),
             ('long ' + 'x' * 80, "logic's part")]
    with tempfile.TemporaryDirectory(prefix='lincupl fitter ') as directory:
        root = Path(directory)

        def run(tool, command):
            result = subprocess.run([str(bindir / (tool + suffix)), *map(str, command)],
                                    cwd=root, env=env, capture_output=True,
                                    text=True, timeout=90)
            output = result.stdout + result.stderr
            assert result.returncode == 0, (command, result.returncode, output[-8000:])
            return output

        for device, clock, data, output in (
                ('f1502ispplcc44', 43, 1, 16), ('f1504ispplcc44', 43, 1, 16),
                ('f1508ispplcc84', 83, 1, 16), ('xc9536xlpc44', 5, 2, 19)):
            device_cases = cases.copy()
            # The ATF150x fitter's own command parser does not yet accept a
            # literal double quote. Exercise the launch protocol with a
            # fitter that accepts this valid POSIX filename.
            if os.name != 'nt' and device.startswith('xc'):
                device_cases.append(('short dir', 'logic"part'))
            for subdirectory, basename in device_cases:
                for source_type in (('pld', 'v') if rtl else ('pld',)):
                    relative = Path(device) / subdirectory / (basename + '.' + source_type)
                    path = root / relative
                    path.parent.mkdir(parents=True, exist_ok=True)
                    if source_type == 'pld':
                        path.write_text(f'Name pathcheck; Device {device};\n'
                                        f'Pin {clock}=clk; Pin {data}=d; Pin {output}=q;\n'
                                        'q.d=d; q.ck=clk;\n')
                        options = ['-jan']
                    else:
                        path.write_text('module rtl_top(input clk, input d, output reg q);\n'
                                        'always @(posedge clk) q <= d;\nendmodule\n')
                        path.with_suffix('.pins').write_text(
                            f'clk : {clock}\nd : {data}\nq : {output}\n')
                        options = ['-ja', '--top', 'rtl_top', '--yosys', args.yosys]
                    # Remove the previous language's result, so a failed fit
                    # cannot accidentally pass by leaving an old fuse map.
                    path.with_suffix('.jed').unlink(missing_ok=True)
                    run('cupl', [*options, '-u', library, device, relative])
                    assert path.with_suffix('.jed').is_file(), path
                    path.with_suffix('.si').write_text(
                        f'ORDER:P{clock},P{data},P{output};\nVECTORS:\nC0L\nC1H\nC0L\n')
                    run('csim', ['-fl', '-u', library, device, relative.with_suffix('')])
                    checks += 1
    print(f'PASS: {checks} fitter path cases and JEDEC simulation')
    if not rtl:
        print('Verilog cases need Yosys and Icarus Verilog; CUPL cases passed')


if __name__ == '__main__':
    main()
