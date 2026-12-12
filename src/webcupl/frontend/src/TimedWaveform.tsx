// SPDX-License-Identifier: BSD-2-Clause
import { useEffect, useMemo, useRef, useState } from 'react';
import { ChevronLeft, ChevronRight, Scan, Search, ZoomIn, ZoomOut } from 'lucide-react';
import { signalMatches } from './timing';
import {
  displayValue,
  formatTime,
  pixelToTime,
  timeToPixel,
  valueAt,
  type VcdDocument,
} from './vcd';
import './timed-waveform.css';
const colors = ['#81CBB9', '#D5B0EC', '#8CB6E4', '#E3BF7E', '#ACBE8C'];
const clamp = (value: bigint, minimum: bigint, maximum: bigint) =>
  value < minimum ? minimum : value > maximum ? maximum : value;
export default function TimedWaveform({
  data,
  theme,
  selectedSignals = [],
}: {
  data: VcdDocument;
  theme: string;
  selectedSignals?: string[];
}) {
  const end = data.end || 1n;
  const [start, setStart] = useState(0n),
    [span, setSpan] = useState(end);
  const [a, setA] = useState(0n),
    [b, setB] = useState(data.end);
  const [active, setActive] = useState<'A' | 'B'>('A');
  const [filter, setFilter] = useState(''),
    [onlySelected, setOnlySelected] = useState(false);
  const [radix, setRadix] = useState<'hex' | 'binary' | 'decimal'>('hex');
  const [width, setWidth] = useState(600);
  const host = useRef<HTMLDivElement>(null),
    canvas = useRef<HTMLCanvasElement>(null);
  const matching = useMemo(
    () =>
      data.signals.filter(
        (signal) =>
          signal.name.toLowerCase().includes(filter.toLowerCase()) &&
          (!onlySelected || signalMatches(signal.name, selectedSignals)),
      ),
    [data, filter, onlySelected, selectedSignals],
  );
  const visible = matching.slice(0, 200);
  const ticks = useMemo(() => {
    const raw = span / BigInt(Math.max(1, Math.floor(width / 110))) || 1n;
    let power = 1n;
    while (power * 10n < raw) power *= 10n;
    const step = [1n, 2n, 5n, 10n].map((n) => n * power).find((n) => n >= raw) || raw;
    const result: bigint[] = [];
    for (let time = ((start + step - 1n) / step) * step; time <= start + span; time += step)
      result.push(time);
    return result;
  }, [start, span, width]);
  useEffect(() => {
    const element = host.current;
    if (!element) return;
    const observer = new ResizeObserver(() => setWidth(element.clientWidth));
    observer.observe(element);
    return () => observer.disconnect();
  }, []);
  useEffect(() => {
    setStart(0n);
    setSpan(end);
    setA(0n);
    setB(data.end);
  }, [data]);
  useEffect(() => {
    const element = canvas.current;
    if (!element || width <= 0) return;
    const height = Math.max(36, visible.length * 36),
      ratio = devicePixelRatio || 1;
    element.width = Math.ceil(width * ratio);
    element.height = height * ratio;
    element.style.width = `${width}px`;
    element.style.height = `${height}px`;
    const context = element.getContext('2d');
    if (!context) return;
    context.scale(ratio, ratio);
    const light = theme === 'light';
    context.fillStyle = light ? '#FAFCFB' : '#12191F';
    context.fillRect(0, 0, width, height);
    context.font = '10px "JetBrains Mono Variable", monospace';
    for (const time of ticks) {
      const x = timeToPixel(time, start, span, width);
      context.strokeStyle = light ? '#E5EBE9' : '#243039';
      context.beginPath();
      context.moveTo(x, 0);
      context.lineTo(x, height);
      context.stroke();
    }
    visible.forEach((signal, row) => {
      const y = row * 36,
        trace = signal.trace;
      const color = light
        ? ['#2A8871', '#8862AF', '#477CBA', '#997626'][row % 4]
        : colors[row % colors.length];
      if (signalMatches(signal.name, selectedSignals)) {
        context.fillStyle = light ? '#237a5d10' : '#9ce2c710';
        context.fillRect(0, y, width, 36);
      }
      context.strokeStyle = light ? '#E7EDEA' : '#202A32';
      context.beginPath();
      context.moveTo(0, y + 35.5);
      context.lineTo(width, y + 35.5);
      context.stroke();
      const events = trace.events;
      const indexAt = (time: bigint) => {
        let low = 0,
          high = events.length;
        while (low < high) {
          const mid = Math.floor((low + high) / 2);
          if (events[mid].time <= time) low = mid + 1;
          else high = mid;
        }
        return low - 1;
      };
      let index = indexAt(start),
        time = start;
      while (time < start + span) {
        const value = index >= 0 ? events[index].value : 'x';
        const next = events[index + 1]?.time;
        const until = next === undefined || next > start + span ? start + span : next;
        const x = timeToPixel(time, start, span, width),
          right = timeToPixel(until, start, span, width);
        context.strokeStyle = /x/.test(value) ? (light ? '#B77830' : '#D9B778') : color;
        context.lineWidth = 1.4;
        if (trace.width === 1 && !trace.real && /^[01z]$/.test(value)) {
          const level = value === '1' ? y + 7 : value === '0' ? y + 29 : y + 18;
          context.setLineDash(value === 'z' ? [4, 3] : []);
          context.beginPath();
          context.moveTo(x, level);
          context.lineTo(right, level);
          context.stroke();
          context.setLineDash([]);
          if (next !== undefined && next <= start + span) {
            context.beginPath();
            context.moveTo(right, y + 7);
            context.lineTo(right, y + 29);
            context.stroke();
          }
        } else {
          const bevel = Math.min(4, (right - x) / 2);
          context.fillStyle = light ? '#E8F2EE' : `${color}10`;
          context.beginPath();
          context.moveTo(x, y + 18);
          context.lineTo(x + bevel, y + 7);
          context.lineTo(right - bevel, y + 7);
          context.lineTo(right, y + 18);
          context.lineTo(right - bevel, y + 29);
          context.lineTo(x + bevel, y + 29);
          context.closePath();
          context.fill();
          context.stroke();
          if (right - x > 30) {
            context.save();
            context.beginPath();
            context.rect(x + 5, y, Math.max(0, right - x - 10), 36);
            context.clip();
            context.fillStyle = color;
            context.fillText(displayValue(trace, value, radix), x + 8, y + 22);
            context.restore();
          }
        }
        if (until >= start + span) break;
        // Subpixel transitions become an activity line, bounding canvas work.
        const advance = pixelToTime(Math.min(width, Math.floor(right) + 1), start, span, width);
        time = advance > until ? advance : until;
        index = indexAt(time);
      }
    });
    for (const [name, time, color] of [
      ['A', a, '#C9A7F2'],
      ['B', b, '#E5B76C'],
    ] as const) {
      const x = timeToPixel(time, start, span, width);
      if (x < 0 || x > width) continue;
      context.strokeStyle = color;
      context.lineWidth = name === active ? 1.6 : 1;
      context.setLineDash(name === active ? [] : [4, 3]);
      context.beginPath();
      context.moveTo(x + 0.5, 0);
      context.lineTo(x + 0.5, height);
      context.stroke();
      context.setLineDash([]);
    }
  }, [
    data,
    width,
    start,
    span,
    a,
    b,
    active,
    theme,
    filter,
    onlySelected,
    selectedSignals,
    radix,
    ticks,
  ]);
  function zoom(inward: boolean) {
    const next = clamp(inward ? span / 2n : span * 2n, 1n, end);
    const center = start + span / 2n;
    setStart(clamp(center - next / 2n, 0n, end - next));
    setSpan(next);
  }
  function moveCursor(value: bigint, which = active) {
    (which === 'A' ? setA : setB)(clamp(value, 0n, data.end));
  }
  function editCursor(value: string, which: 'A' | 'B') {
    if (/^\d{1,20}$/.test(value)) moveCursor(BigInt(value), which);
  }
  const cursor = active === 'A' ? a : b;
  return (
    <div className="timed-waveform">
      <div className="timed-toolbar">
        <label className="timed-filter">
          <Search size={13} />
          <input
            aria-label="Filter VCD signals"
            placeholder="Find signal…"
            value={filter}
            onChange={(event) => setFilter(event.target.value)}
          />
        </label>
        <label className="timed-selection">
          <input
            type="checkbox"
            checked={onlySelected}
            disabled={!selectedSignals.length}
            onChange={(event) => setOnlySelected(event.target.checked)}
          />
          Path signals
        </label>
        <span className="muted">{data.signals.length} signals</span>
        <div className="spacer" />
        <select
          aria-label="VCD value format"
          value={radix}
          onChange={(event) => setRadix(event.target.value as typeof radix)}
        >
          <option value="hex">Hex</option>
          <option value="binary">Binary</option>
          <option value="decimal">Decimal</option>
        </select>
        <div className="tool-group">
          <button aria-label="Zoom out in time" disabled={span === end} onClick={() => zoom(false)}>
            <ZoomOut size={15} />
          </button>
          <button
            aria-label="Fit recording"
            onClick={() => {
              setStart(0n);
              setSpan(end);
            }}
          >
            <Scan size={15} />
          </button>
          <button aria-label="Zoom in in time" disabled={span === 1n} onClick={() => zoom(true)}>
            <ZoomIn size={15} />
          </button>
        </div>
      </div>
      <div className="timed-axis">
        <div>
          SIGNAL <span>AT {active}</span>
        </div>
        <div>
          {ticks.map((time) => (
            <span key={String(time)} style={{ left: timeToPixel(time, start, span, width) }}>
              {formatTime(data, time)}
            </span>
          ))}
        </div>
      </div>
      <div className="timed-body">
        <div className="timed-labels">
          {visible.map((signal, index) => (
            <div
              key={`${signal.name}:${signal.range}:${index}`}
              title={signal.name + ' ' + signal.range}
              className={`timed-signal ${signalMatches(signal.name, selectedSignals) ? 'timing-selected' : ''}`}
              aria-selected={signalMatches(signal.name, selectedSignals)}
            >
              <span>
                {signal.name}
                <small>{signal.range}</small>
              </span>
              <b>{displayValue(signal.trace, valueAt(signal.trace, cursor), radix)}</b>
            </div>
          ))}
        </div>
        <div className="timed-canvas" ref={host}>
          <canvas
            ref={canvas}
            tabIndex={0}
            role="img"
            aria-label="Timestamped VCD waveforms. Click to place the selected cursor; shift-click places cursor B. Arrow keys move one tick."
            onPointerDown={(event) => {
              const which = event.shiftKey ? 'B' : active;
              setActive(which);
              moveCursor(
                pixelToTime(
                  event.clientX - event.currentTarget.getBoundingClientRect().left,
                  start,
                  span,
                  width,
                ),
                which,
              );
              event.currentTarget.focus();
            }}
            onKeyDown={(event) => {
              if (event.key === 'ArrowLeft' || event.key === 'ArrowRight') {
                event.preventDefault();
                moveCursor(cursor + (event.key === 'ArrowLeft' ? -1n : 1n));
              }
            }}
          />
        </div>
      </div>
      {matching.length > visible.length && (
        <p className="timed-note">
          Showing the first {visible.length} matching signals. Filter by name or select Path signals
          to narrow the view.
        </p>
      )}
      {matching.length === 0 && <p className="timed-note">No matching signals.</p>}
      <div className="timed-navigation">
        <button
          className="icon-button"
          aria-label="Earlier time"
          disabled={start === 0n}
          onClick={() => setStart(clamp(start - span / 2n - 1n, 0n, end - span))}
        >
          <ChevronLeft size={14} />
        </button>
        <input
          type="range"
          aria-label="Recording time position"
          min={0}
          max={1000}
          value={end > span ? Number((start * 1000n) / (end - span)) : 0}
          disabled={span === end}
          onChange={(event) => setStart((BigInt(event.target.value) * (end - span)) / 1000n)}
        />
        <button
          className="icon-button"
          aria-label="Later time"
          disabled={start + span >= end}
          onClick={() => setStart(clamp(start + span / 2n + 1n, 0n, end - span))}
        >
          <ChevronRight size={14} />
        </button>
      </div>
      <div className="timed-cursors">
        {(['A', 'B'] as const).map((which) => (
          <label key={which}>
            <button
              className={active === which ? 'active' : ''}
              aria-label={`Place cursor ${which}`}
              aria-pressed={active === which}
              onClick={() => setActive(which)}
            >
              {which}
            </button>
            <input
              aria-label={`Cursor ${which} tick`}
              inputMode="numeric"
              maxLength={20}
              style={{ width: `${Math.max(7, String(which === 'A' ? a : b).length + 1)}ch` }}
              value={String(which === 'A' ? a : b)}
              onChange={(event) => editCursor(event.target.value, which)}
            />
            <span>{formatTime(data, which === 'A' ? a : b)}</span>
          </label>
        ))}
        <strong className="timed-delta" aria-label="Cursor difference">
          Δ {formatTime(data, b - a)}
        </strong>
        <div className="spacer" />
        <span className="muted">1 tick = {formatTime(data, 1n)} · read-only recording</span>
      </div>
      {data.notes.map((note) => (
        <p className="timed-note" key={note}>
          {note}
        </p>
      ))}
    </div>
  );
}
