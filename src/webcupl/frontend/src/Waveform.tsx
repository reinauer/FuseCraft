// SPDX-License-Identifier: BSD-2-Clause
import { useEffect, useRef, useState } from 'react';
import { ZoomIn, ZoomOut, Scan, Activity, ChevronRight, CornerDownRight } from 'lucide-react';
import type { WaveData } from './workspace';
import { signalMatches } from './timing';
const colors = ['#81CBB9', '#D5B0EC', '#8CB6E4', '#E3BF7E', '#ACBE8C', '#7ED7CF', '#C8A7EE'];
export default function Waveform({
  data,
  theme,
  run,
  busy,
  selectedSignals = [],
}: {
  data: WaveData | null;
  theme: string;
  run: () => void;
  busy: boolean;
  selectedSignals?: string[];
}) {
  const host = useRef<HTMLDivElement>(null),
    canvas = useRef<HTMLCanvasElement>(null);
  const [unit, setUnit] = useState(40),
    [cursor, setCursor] = useState(0),
    [width, setWidth] = useState(800);
  const [scroll, setScroll] = useState(0);
  useEffect(() => {
    const element = host.current;
    if (!element) return;
    const observer = new ResizeObserver(() => setWidth(element.clientWidth));
    observer.observe(element);
    return () => observer.disconnect();
  }, [data]);
  useEffect(() => {
    setCursor(0);
    setScroll(0);
    if (host.current) host.current.scrollLeft = 0;
  }, [data]);
  useEffect(() => {
    const el = canvas.current;
    if (!el || !data) return;
    const ratio = devicePixelRatio || 1,
      height = 32 + data.signals.length * 36;
    el.width = width * ratio;
    el.height = height * ratio;
    el.style.width = `${width}px`;
    el.style.height = `${height}px`;
    const c = el.getContext('2d')!;
    c.scale(ratio, ratio);
    const light = theme === 'light';
    c.fillStyle = light ? '#FAFCFB' : '#12191F';
    c.fillRect(0, 0, width, height);
    c.font = '10px "JetBrains Mono Variable", monospace';
    const first = Math.max(0, Math.floor(scroll / unit)),
      last = Math.min(data.count, Math.ceil((scroll + width) / unit) + 1);
    const gridStep = Math.max(1, Math.ceil(35 / unit));
    for (let i = first; i <= last; i++) {
      const x = i * unit - scroll + 0.5;
      c.strokeStyle = light ? '#E5EBE9' : '#243039';
      c.lineWidth = 1;
      c.beginPath();
      c.moveTo(x, 25);
      c.lineTo(x, height);
      c.stroke();
      if (i % gridStep === 0) {
        c.fillStyle = light ? '#72837B' : '#637580';
        c.fillText(String(i + 1).padStart(2, '0'), x + 7, 18);
      }
    }
    data.signals.forEach((signal, index) => {
      const y = 32 + index * 36,
        color = colors[index % colors.length];
      if (signalMatches(signal.name, selectedSignals)) {
        c.fillStyle = light ? '#237a5d10' : '#9ce2c710';
        c.fillRect(0, y, width, 36);
      }
      c.strokeStyle = light ? '#E7EDEA' : '#202A32';
      c.beginPath();
      c.moveTo(0, y + 35.5);
      c.lineTo(width, y + 35.5);
      c.stroke();
      c.strokeStyle = light ? ['#2A8871', '#8862AF', '#477CBA', '#997626'][index % 4] : color;
      c.lineWidth = 1.4;
      for (let i = first; i < last; i++) {
        const value = signal.values[i] || 'X',
          x = i * unit - scroll,
          end = x + unit;
        const high = ['1', 'H'].includes(value),
          low = ['0', 'L'].includes(value),
          pulse = ['C', 'K', 'P', 'N'].includes(value);
        if (signal.bus || (!high && !low && !pulse)) {
          c.fillStyle = light ? '#E8F2EE' : `${color}10`;
          c.beginPath();
          c.moveTo(x, y + 18);
          c.lineTo(x + 4, y + 7);
          c.lineTo(end - 4, y + 7);
          c.lineTo(end, y + 18);
          c.lineTo(end - 4, y + 29);
          c.lineTo(x + 4, y + 29);
          c.closePath();
          c.fill();
          c.stroke();
          c.fillStyle = light ? '#3B6556' : color;
          c.font = '11px "JetBrains Mono Variable", monospace';
          if (unit > 24) {
            c.save();
            c.beginPath();
            c.rect(x + 5, y, unit - 10, 36);
            c.clip();
            c.fillText(value, x + unit / 2 - c.measureText(value).width / 2, y + 22);
            c.restore();
          }
        } else {
          c.beginPath();
          if (pulse) {
            const invert = ['K', 'N'].includes(value),
              a = invert ? y + 8 : y + 28,
              b = invert ? y + 28 : y + 8;
            c.moveTo(x, a);
            c.lineTo(x + unit * 0.25, a);
            c.lineTo(x + unit * 0.25, b);
            c.lineTo(x + unit * 0.75, b);
            c.lineTo(x + unit * 0.75, a);
            c.lineTo(end, a);
          } else {
            const level = high ? y + 8 : y + 28,
              previous = signal.values[i - 1];
            if (i > 0 && ['0', '1', 'L', 'H'].includes(previous))
              c.moveTo(x, ['1', 'H'].includes(previous) ? y + 8 : y + 28);
            else c.moveTo(x, level);
            c.lineTo(x, level);
            c.lineTo(end, level);
            if (high) {
              c.fillStyle = light ? '#318F7414' : `${color}0C`;
              c.fillRect(x, y + 8, unit, 20);
            }
          }
          c.stroke();
        }
      }
    });
    for (const error of data.errors) {
      const x = error.vector * unit - scroll;
      c.fillStyle = '#E9887720';
      c.fillRect(x, 32, unit, height - 32);
    }
    const x = (cursor + 0.5) * unit - scroll;
    if (x >= 0 && x <= width) {
      c.strokeStyle = light ? '#25866B' : '#A1E4C9';
      c.lineWidth = 1;
      c.setLineDash([3, 3]);
      c.beginPath();
      c.moveTo(x, 26);
      c.lineTo(x, height);
      c.stroke();
      c.setLineDash([]);
      c.fillStyle = light ? '#25866B' : '#A1E4C9';
      c.beginPath();
      c.moveTo(x - 4, 26);
      c.lineTo(x + 4, 26);
      c.lineTo(x, 31);
      c.fill();
    }
  }, [data, unit, cursor, scroll, width, theme, selectedSignals]);
  if (!data)
    return (
      <div className="wave-empty">
        <div className="wave-empty-icon">
          <Activity size={28} />
        </div>
        <h3>See your logic in motion.</h3>
        <p>Run the simulation to inspect signals, buses and expected results.</p>
        <button className="button subtle" onClick={run} disabled={busy}>
          Run simulation <CornerDownRight size={14} />
        </button>
      </div>
    );
  return (
    <div className="waveform">
      <div className="wave-toolbar">
        <span className={`tiny-dot ${data.errors.length ? 'amber' : ''}`} />
        <span>
          {data.errors.length ? `${data.errors.length} mismatches` : 'Simulation results'}
        </span>
        <span className="muted">{data.count} vectors</span>
        <div className="spacer" />
        <span className="cursor-readout">
          Cursor <b>{String(cursor + 1).padStart(2, '0')}</b>
        </span>
        <div className="tool-group">
          <button aria-label="Zoom out" onClick={() => setUnit((u) => Math.max(14, u / 1.4))}>
            <ZoomOut size={15} />
          </button>
          <button
            aria-label="Fit all vectors"
            onClick={() => {
              setUnit(Math.max(14, width / data.count));
              if (host.current) host.current.scrollLeft = 0;
            }}
          >
            <Scan size={15} />
          </button>
          <button aria-label="Zoom in" onClick={() => setUnit((u) => Math.min(180, u * 1.4))}>
            <ZoomIn size={15} />
          </button>
        </div>
      </div>
      <div className="wave-body">
        <div className="signal-labels">
          <div className="signal-heading">
            SIGNAL <span>VALUE</span>
          </div>
          {data.signals.map((s, i) => (
            <div
              className={`signal-row ${signalMatches(s.name, selectedSignals) ? 'timing-selected' : ''}`}
              key={s.name}
              aria-selected={signalMatches(s.name, selectedSignals)}
            >
              <span style={{ color: colors[i % colors.length] }}>
                {s.bus ? <ChevronRight size={13} /> : <Activity size={12} />}
              </span>
              <span>{s.name}</span>
              <small>{s.bus ? `[${s.width - 1}:0]` : ''}</small>
              <b>{s.values[cursor]}</b>
            </div>
          ))}
        </div>
        <div
          className="wave-scroll"
          ref={host}
          onScroll={(e) => setScroll(e.currentTarget.scrollLeft)}
        >
          <div
            style={{
              width: Math.max(width, data.count * unit),
              height: 32 + data.signals.length * 36,
            }}
          >
            <canvas
              ref={canvas}
              aria-label="Simulation waveform. Click a vector to inspect its values."
              role="img"
              onPointerDown={(e) => {
                const rect = e.currentTarget.getBoundingClientRect();
                setCursor(
                  Math.max(
                    0,
                    Math.min(data.count - 1, Math.floor((e.clientX - rect.left + scroll) / unit)),
                  ),
                );
              }}
            />
          </div>
        </div>
      </div>
      <div className="wave-footer">
        <span>Vector steps · no propagation timing</span>
        <label>
          Inspect vector{' '}
          <input
            aria-label="Inspect vector"
            type="number"
            min="1"
            max={data.count}
            value={cursor + 1}
            onChange={(e) =>
              setCursor(Math.max(0, Math.min(data.count - 1, Number(e.target.value) - 1)))
            }
          />
        </label>
      </div>
    </div>
  );
}
