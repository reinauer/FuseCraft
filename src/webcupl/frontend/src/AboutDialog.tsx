// SPDX-License-Identifier: BSD-2-Clause
import { useEffect, useId, useRef } from 'react';
import { ArrowUpRight } from 'lucide-react';
import appIcon from '../../../gui/common/icons/png/lincupl-256.png';
import './about-dialog.css';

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
            <h2 id={`${id}-title`}>WebCUPL</h2>
            <p className="about-version">LinCUPL · Version {version}</p>
          </div>
        </header>
        <p className="about-description" id={`${id}-description`}>
          Design, compile and simulate programmable logic.
        </p>
        <p className="about-features">
          Write CUPL, ABEL-HDL, PALASM, Verilog or VHDL, assign device pins and generate JEDEC files
          for SPLDs and CPLDs.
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
        <footer className="about-footer">
          <div>
            <a className="about-website" href="https://cupl.dev/" target="_blank" rel="noreferrer">
              cupl.dev <ArrowUpRight size={15} aria-hidden="true" />
            </a>
            <p className="about-license">
              LinCUPL: BSD-2-Clause ·{' '}
              <a href="./licenses.txt" target="_blank" rel="noreferrer">
                Third-party notices
              </a>
              {__LINCUPL_BROWSER__ && (
                <>
                  {' '}
                  ·{' '}
                  <a href="./wasm/iverilog-v13_0-sources.tar.gz" download>
                    Icarus source materials
                  </a>
                  {' · '}
                  <a href="./wasm/yosys/LICENSES.txt" target="_blank" rel="noreferrer">
                    Yosys notices
                  </a>
                  {' · '}
                  <a href="./wasm/yosys/sources/yosys-0.71.tar.gz" download>
                    Yosys source materials
                  </a>
                  {' · '}
                  <a href="./wasm/ghdl/sources/ghdl-6.1.0-sources.tar.gz" download>
                    GHDL source materials
                  </a>
                </>
              )}
            </p>
          </div>
          <button ref={close} type="button" className="about-close" onClick={onClose}>
            Close
          </button>
        </footer>
      </div>
    </dialog>
  );
}
