// SPDX-License-Identifier: BSD-2-Clause
import { useEffect, useId, useRef } from 'react';
import { ArrowUpRight } from 'lucide-react';
import appIcon from '../../../gui/common/icons/png/fusecraft-256.png';
import './about-dialog.css';

// What the page carries besides FuseCraft's own code, as in the About dialog of
// the desktop apps. NOTICES holds every text; the browser build also serves
// each program's own notice beside its WebAssembly.
const NOTICES = './licenses.txt';
const THIRD_PARTY: {
  name: string;
  license: string;
  notice?: string;
  source?: string;
  browser?: boolean;
}[] = [
  {
    name: 'Berkeley Espresso 2.5.1',
    license: 'BSD-style (UC Berkeley)',
    notice: './wasm/Espresso-COPYRIGHT.txt',
  },
  {
    name: 'OpenMACHXL',
    license: 'BSD-2-Clause',
    notice: './wasm/OpenMACHXL-LICENSE.txt',
    browser: true,
  },
  { name: 'Project Combine', license: '0BSD', notice: './wasm/prjcombine-LICENSE.txt' },
  { name: 'RE4k', license: 'MIT', notice: './wasm/re4k-LICENSE.txt' },
  {
    name: 'Yosys 0.71',
    license: 'ISC',
    notice: './wasm/yosys/LICENSES.txt',
    source: './wasm/yosys/sources/yosys-0.71.tar.gz',
    browser: true,
  },
  {
    name: 'ABC (in Yosys)',
    license: 'BSD-style (UC Berkeley)',
    notice: './wasm/yosys/LICENSES.txt',
    source: './wasm/yosys/sources/yosys-0.71.tar.gz',
    browser: true,
  },
  {
    name: 'Icarus Verilog 13.0',
    license: 'GPL-2.0-or-later',
    notice: './wasm/Icarus-COPYING.txt',
    source: './wasm/iverilog-v13_0-sources.tar.gz',
    browser: true,
  },
  {
    name: 'GHDL 6.1.0',
    license: 'GPL-2.0-or-later',
    notice: './wasm/ghdl/LICENSES.txt',
    source: './wasm/ghdl/sources/ghdl-6.1.0-sources.tar.gz',
    browser: true,
  },
  {
    name: 'GNAT runtime (in GHDL)',
    license: 'GPL-3.0-or-later WITH GCC-exception-3.1',
    notice: './wasm/ghdl/LICENSES.txt',
    browser: true,
  },
  {
    name: 'Emscripten runtime',
    license: 'MIT, NCSA',
    notice: './wasm/Emscripten-LICENSE.txt',
    browser: true,
  },
  { name: 'React', license: 'MIT' },
  { name: 'Monaco Editor', license: 'MIT' },
  { name: 'DOMPurify', license: 'MPL-2.0 or Apache-2.0' },
  { name: 'Marked', license: 'MIT' },
  { name: 'Lucide', license: 'ISC' },
  { name: 'fflate', license: 'MIT' },
  { name: 'Inter, JetBrains Mono', license: 'OFL-1.1' },
];

export default function AboutDialog({
  version,
  library,
  deviceCount,
  onClose,
}: {
  version: string;
  library?: string;
  deviceCount?: number;
  onClose(): void;
}) {
  const dialog = useRef<HTMLDialogElement>(null);
  const close = useRef<HTMLButtonElement>(null);
  const id = useId();

  useEffect(() => {
    const element = dialog.current!;
    const previous = document.activeElement as HTMLElement | null;
    element.showModal();
    close.current?.focus();
    return () => {
      element.close();
      previous?.focus();
    };
  }, []);

  return (
    <dialog
      ref={dialog}
      className="about-dialog"
      aria-labelledby={`${id}-title`}
      aria-describedby={`${id}-description`}
      onCancel={(event) => {
        event.preventDefault();
        onClose();
      }}
      onKeyDown={(event) => event.stopPropagation()}
      onClick={(event) => {
        if (event.target === event.currentTarget) onClose();
      }}
    >
      <div className="about-content">
        <header className="about-identity">
          <img src={appIcon} width="72" height="72" alt="" />
          <div>
            <h2 id={`${id}-title`}>FuseCraft Web</h2>
            <p className="about-version">FuseCraft · Version {version}</p>
          </div>
        </header>
        <p className="about-description" id={`${id}-description`}>
          Design, compile and simulate programmable logic.
        </p>
        <p className="about-features">
          Logic design: write equations or HDL, assign pins, fit, simulate and generate JEDEC files.
        </p>
        {library && (
          <details className="about-library">
            <summary>Library details</summary>
            <p>
              <strong>Active Library:</strong> {library}
              {deviceCount !== undefined && ` (${deviceCount.toLocaleString()} devices)`}
            </p>
          </details>
        )}
        <details className="about-library about-third-party">
          <summary>Third-party software</summary>
          <table>
            <tbody>
              {THIRD_PARTY.filter((item) => __FUSECRAFT_BROWSER__ || !item.browser).map((item) => (
                <tr key={item.name}>
                  <td>{item.name}</td>
                  <td>{item.license}</td>
                  <td>
                    <a
                      href={__FUSECRAFT_BROWSER__ ? (item.notice ?? NOTICES) : NOTICES}
                      target="_blank"
                      rel="noreferrer"
                    >
                      License
                    </a>
                    {item.source && (
                      <>
                        {' · '}
                        <a href={item.source} download>
                          Source
                        </a>
                      </>
                    )}
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </details>
        <footer className="about-footer">
          <div>
            <a className="about-website" href="https://fusecraft.dev/" target="_blank" rel="noreferrer">
              fusecraft.dev <ArrowUpRight size={15} aria-hidden="true" />
            </a>
            <p className="about-license">FuseCraft: BSD-2-Clause</p>
          </div>
          <button ref={close} type="button" className="about-close" onClick={onClose}>
            Close
          </button>
        </footer>
      </div>
    </dialog>
  );
}
