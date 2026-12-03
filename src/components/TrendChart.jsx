const METRIC_CONFIG = {
  temperature: { label: 'Suhu Air', unit: '°C', decimals: 1, color: '#0f766e' },
  water_level_percent: { label: 'Ketinggian Air', unit: '%', decimals: 0, color: '#0369a1' },
  ph: { label: 'pH Air', unit: 'pH', decimals: 2, color: '#b45309' },
};

function formatShortTime(iso) {
  if (!iso) return '--';
  const d = new Date(iso);
  return d.toLocaleTimeString('id-ID', { hour: '2-digit', minute: '2-digit', second: '2-digit' });
}

export default function TrendChart({ rows, metric }) {
  const cfg = METRIC_CONFIG[metric] || METRIC_CONFIG.temperature;
  // rows are newest-first; reverse for chronological left-to-right
  const ordered = [...rows].reverse();
  const points = ordered
    .map((r, idx) => ({
      idx,
      val: r[metric],
      time: r.created_at,
    }))
    .filter((p) => typeof p.val === 'number' && !Number.isNaN(p.val));

  if (points.length < 2) {
    return (
      <div className="chart-empty">
        {points.length === 0
          ? `Belum ada data ${cfg.label} yang valid pada 20 pembacaan terakhir.`
          : `Butuh minimal 2 titik data ${cfg.label} untuk menampilkan tren (saat ini: ${points[0].val.toFixed(cfg.decimals)} ${cfg.unit}).`}
      </div>
    );
  }

  const width = 720;
  const height = 160;
  const padX = 12;
  const padY = 16;

  const vals = points.map((p) => p.val);
  const minVal = Math.min(...vals);
  const maxVal = Math.max(...vals);
  const range = maxVal - minVal || 1;

  const coords = points.map((p, i) => {
    const x = padX + (i / (points.length - 1)) * (width - padX * 2);
    const y = height - padY - ((p.val - minVal) / range) * (height - padY * 2);
    return { x, y, val: p.val, time: p.time };
  });

  const pathD = coords
    .map((c, i) => `${i === 0 ? 'M' : 'L'} ${c.x.toFixed(1)} ${c.y.toFixed(1)}`)
    .join(' ');

  const latest = points[points.length - 1];

  return (
    <>
      <div className="chart-wrap">
        <svg
          viewBox={`0 0 ${width} ${height}`}
          className="trend-svg"
          role="img"
          aria-label={`Grafik tren ${cfg.label}`}
        >
          <line x1={padX} y1={padY} x2={width - padX} y2={padY} stroke="#e2e8f0" strokeDasharray="3 3" />
          <line x1={padX} y1={height / 2} x2={width - padX} y2={height / 2} stroke="#e2e8f0" strokeDasharray="3 3" />
          <line x1={padX} y1={height - padY} x2={width - padX} y2={height - padY} stroke="#e2e8f0" />
          <path d={pathD} fill="none" stroke={cfg.color} strokeWidth="2.25" strokeLinejoin="round" strokeLinecap="round" />
          {coords.map((c, i) => (
            <circle key={i} cx={c.x} cy={c.y} r={i === coords.length - 1 ? 4 : 2.5} fill={cfg.color}>
              <title>{`${formatShortTime(c.time)}: ${c.val.toFixed(cfg.decimals)} ${cfg.unit}`}</title>
            </circle>
          ))}
        </svg>
      </div>
      <div className="chart-footer">
        <span>Min: <strong>{minVal.toFixed(cfg.decimals)} {cfg.unit}</strong></span>
        <span>Maks: <strong>{maxVal.toFixed(cfg.decimals)} {cfg.unit}</strong></span>
        <span>Terbaru: <strong>{latest.val.toFixed(cfg.decimals)} {cfg.unit}</strong> ({formatShortTime(latest.time)})</span>
      </div>
    </>
  );
}
