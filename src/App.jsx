import { useCallback, useEffect, useMemo, useState } from 'react';
import { DEVICE_ID, getBuzzerStatus, setMute, supabase } from './lib/supabase';
import TrendChart from './components/TrendChart';

function formatTime(iso) {
  if (!iso) return '--';
  return new Date(iso).toLocaleTimeString('id-ID', {
    hour: '2-digit',
    minute: '2-digit',
    second: '2-digit',
  });
}

function getTempStatus(temp) {
  if (temp === null || temp === undefined) return { label: 'N/A', tone: 'neutral' };
  if (temp < 24) return { label: 'Dingin', tone: 'warn' };
  if (temp > 30) return { label: 'Panas', tone: 'danger' };
  return { label: 'Normal', tone: 'ok' };
}

function getPhStatus(ph) {
  if (ph === null || ph === undefined) return { label: 'Belum Terkalibrasi', tone: 'neutral' };
  if (ph < 6.5) return { label: 'Asam', tone: 'warn' };
  if (ph > 8.5) return { label: 'Basa', tone: 'warn' };
  return { label: 'Normal', tone: 'ok' };
}

function getWaterStatus(pct) {
  if (pct === null || pct === undefined) return { label: 'N/A', tone: 'neutral' };
  if (pct < 25) return { label: 'Rendah', tone: 'danger' };
  if (pct < 50) return { label: 'Sedang', tone: 'warn' };
  return { label: 'Cukup', tone: 'ok' };
}

export default function App() {
  const [sensorRows, setSensorRows] = useState([]);
  const [pump, setPump] = useState(null);
  const [buzzer, setBuzzer] = useState(null);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState(null);
  const [pumpBusy, setPumpBusy] = useState(false);
  const [buzzerBusy, setBuzzerBusy] = useState(false);
  const [chartMetric, setChartMetric] = useState('temperature');
  const [nowMs, setNowMs] = useState(Date.now());

  const fetchAll = useCallback(async (silent = false) => {
    if (!silent) setLoading(true);
    try {
      const [sensorRes, pumpRes, buzzerData] = await Promise.all([
        supabase
          .from('sensor_data')
          .select('*')
          .eq('device_id', DEVICE_ID)
          .order('created_at', { ascending: false })
          .limit(20),
        supabase
          .from('pump_control')
          .select('*')
          .eq('device_id', DEVICE_ID)
          .maybeSingle(),
        getBuzzerStatus().catch(() => null),
      ]);

      if (sensorRes.error) throw sensorRes.error;
      if (pumpRes.error) throw pumpRes.error;

      setSensorRows(sensorRes.data || []);
      setPump(pumpRes.data || null);
      if (buzzerData) {
        setBuzzer(buzzerData);
      }
      setError(null);
    } catch (err) {
      setError(err.message || 'Gagal mengambil data dari Supabase.');
    } finally {
      setLoading(false);
    }
  }, []);

  useEffect(() => {
    fetchAll(false);

    const channel = supabase
      .channel('fishcare-realtime')
      .on(
        'postgres_changes',
        {
          event: 'INSERT',
          schema: 'public',
          table: 'sensor_data',
          filter: `device_id=eq.${DEVICE_ID}`,
        },
        (payload) => {
          setSensorRows((prev) => [payload.new, ...prev].slice(0, 20));
        }
      )
      .on(
        'postgres_changes',
        {
          event: '*',
          schema: 'public',
          table: 'pump_control',
          filter: `device_id=eq.${DEVICE_ID}`,
        },
        (payload) => {
          if (payload.new) setPump(payload.new);
        }
      )
      .on(
        'postgres_changes',
        {
          event: '*',
          schema: 'public',
          table: 'buzzer_control',
          filter: `device_id=eq.${DEVICE_ID}`,
        },
        (payload) => {
          if (payload.new) setBuzzer(payload.new);
        }
      )
      .subscribe();

    const pollId = setInterval(() => fetchAll(true), 5000);
    const tickId = setInterval(() => setNowMs(Date.now()), 1000);

    return () => {
      supabase.removeChannel(channel);
      clearInterval(pollId);
      clearInterval(tickId);
    };
  }, [fetchAll]);

  const latest = sensorRows[0] || null;

  const deviceStatus = useMemo(() => {
    if (error) return { state: 'error', text: 'Koneksi Gagal' };
    if (loading && !latest) return { state: 'loading', text: 'Memuat...' };
    if (!latest?.created_at) return { state: 'stale', text: 'Belum Ada Data' };
    const ageSec = Math.max(0, Math.floor((nowMs - new Date(latest.created_at).getTime()) / 1000));
    if (ageSec <= 15) return { state: 'online', text: `ESP32 Online (${ageSec}d lalu)` };
    if (ageSec < 60) return { state: 'stale', text: `Data ${ageSec}d lalu` };
    const mins = Math.floor(ageSec / 60);
    return { state: 'stale', text: `Data ${mins}m lalu` };
  }, [error, loading, latest, nowMs]);

  const sendPumpCommand = async (relay1Cmd, relay2Cmd) => {
    if (relay1Cmd && relay2Cmd) return; // interlock safety
    setPumpBusy(true);
    try {
      const { error: updateErr } = await supabase
        .from('pump_control')
        .update({
          relay1_command: relay1Cmd,
          relay2_command: relay2Cmd,
          updated_at: new Date().toISOString(),
        })
        .eq('device_id', DEVICE_ID);

      if (updateErr) throw updateErr;

      setPump((prev) =>
        prev
          ? { ...prev, relay1_command: relay1Cmd, relay2_command: relay2Cmd }
          : prev
      );
      setError(null);
    } catch (err) {
      setError(err.message || 'Gagal mengirim perintah pompa.');
    } finally {
      setPumpBusy(false);
    }
  };

  const sendBuzzerMute = async (mute) => {
    setBuzzerBusy(true);
    try {
      await setMute(mute);
      setBuzzer((prev) =>
        prev ? { ...prev, mute_command: mute } : { mute_command: mute }
      );
      setError(null);
    } catch (err) {
      setError(err.message || 'Gagal mengirim perintah buzzer.');
    } finally {
      setBuzzerBusy(false);
    }
  };

  const tempStatus = getTempStatus(latest?.temperature);
  const phStatus = getPhStatus(latest?.ph);
  const waterStatus = getWaterStatus(latest?.water_level_percent);

  const r1Cmd = Boolean(pump?.relay1_command);
  const r2Cmd = Boolean(pump?.relay2_command);
  const r1Actual = Boolean(pump?.relay1_status);
  const r2Actual = Boolean(pump?.relay2_status);

  const r1SyncPending = pump && r1Cmd !== r1Actual;
  const r2SyncPending = pump && r2Cmd !== r2Actual;

  return (
    <div className="app-shell">
      <header className="topbar">
        <div className="topbar-inner">
          <div className="brand">
            <span className="brand-name">Fishcare</span>
            <span className="device-tag">{DEVICE_ID}</span>
          </div>
          <div className="topbar-right">
            <span className="status-pill" data-state={deviceStatus.state}>
              <span className="status-dot" aria-hidden="true" />
              <span>{deviceStatus.text}</span>
            </span>
            <button
              type="button"
              className="btn btn-ghost"
              onClick={() => fetchAll(false)}
              disabled={loading}
            >
              Segarkan
            </button>
          </div>
        </div>
      </header>

      <main className="container">
        {error && (
          <div className="alert-banner" role="alert">
            <span>{error}</span>
            <button type="button" className="btn btn-ghost btn-sm" onClick={() => fetchAll(false)}>
              Coba lagi
            </button>
          </div>
        )}

        <section aria-labelledby="sensors-heading">
          <div className="section-header">
            <h1 id="sensors-heading">Kondisi Air Saat Ini</h1>
            <span className="meta-note">
              {latest ? `Pembacaan terakhir: ${formatTime(latest.created_at)}` : 'Menunggu data sensor'}
            </span>
          </div>

          <div className="sensor-grid">
            <article className="card sensor-card">
              <div className="card-top">
                <span className="metric-label">Suhu Air</span>
                <span className="badge" data-tone={tempStatus.tone}>{tempStatus.label}</span>
              </div>
              <div className="metric-value-row">
                <span className="metric-value">
                  {latest?.temperature != null ? Number(latest.temperature).toFixed(1) : '--'}
                </span>
                <span className="metric-unit">°C</span>
              </div>
              <p className="metric-meta">DS18B20 · Rentang ideal 24–30 °C</p>
            </article>

            <article className="card sensor-card">
              <div className="card-top">
                <span className="metric-label">pH Air</span>
                <span className="badge" data-tone={phStatus.tone}>{phStatus.label}</span>
              </div>
              <div className="metric-value-row">
                <span className="metric-value">
                  {latest?.ph != null ? Number(latest.ph).toFixed(2) : '--'}
                </span>
                <span className="metric-unit">pH</span>
              </div>
              <p className="metric-meta">
                Tegangan: {latest?.ph_voltage != null ? `${Number(latest.ph_voltage).toFixed(3)} V` : '-- V'} · Ideal 6.5–8.5
              </p>
            </article>

            <article className="card sensor-card">
              <div className="card-top">
                <span className="metric-label">Ketinggian Air</span>
                <span className="badge" data-tone={waterStatus.tone}>{waterStatus.label}</span>
              </div>
              <div className="metric-value-row">
                <span className="metric-value">
                  {latest?.water_level_percent != null ? Math.round(latest.water_level_percent) : '--'}
                </span>
                <span className="metric-unit">%</span>
              </div>
              <div className="level-track" aria-hidden="true">
                <div
                  className="level-fill"
                  style={{ width: `${Math.min(100, Math.max(0, latest?.water_level_percent ?? 0))}%` }}
                />
              </div>
              <p className="metric-meta">
                Jarak sensor: {latest?.distance_cm != null ? `${Number(latest.distance_cm).toFixed(1)} cm` : '-- cm'}
              </p>
            </article>
          </div>
        </section>

        <section aria-labelledby="pump-heading">
          <div className="section-header">
            <div>
              <h2 id="pump-heading">Kontrol Pompa</h2>
              <p className="section-sub">
                Interlock aktif: Penguras dan Pengisi tidak bisa menyala bersamaan. Auto-off 2 menit.
              </p>
            </div>
            <button
              type="button"
              className={`btn ${buzzer?.mute_command ? 'btn-ghost' : 'btn-danger'}`}
              disabled={buzzerBusy}
              onClick={() => sendBuzzerMute(!buzzer?.mute_command)}
            >
              {buzzer?.mute_command ? 'Aktifkan Buzzer' : 'Matikan Buzzer'}
            </button>
          </div>

          <div className="pump-grid">
            <article className="card pump-card">
              <div className="pump-header">
                <div>
                  <h3>Pompa Penguras</h3>
                  <span className="pump-channel">Relay 1 · GPIO 25</span>
                </div>
                <span className="pump-state" data-on={r1Actual}>
                  {r1Actual ? 'ON' : 'OFF'}
                </span>
              </div>
              <div className="pump-sync">
                Perintah: <strong>{pump ? (r1Cmd ? 'ON' : 'OFF') : '--'}</strong> · Aktual ESP32:{' '}
                <strong>{pump ? (r1Actual ? 'ON' : 'OFF') : '--'}</strong>
                {r1SyncPending && <span className="sync-wait"> (Menunggu sinkronisasi ESP32...)</span>}
              </div>
              <div className="pump-actions">
                <button
                  type="button"
                  className="btn btn-primary"
                  disabled={!pump || pumpBusy || r1Cmd || r2Cmd || r2Actual}
                  onClick={() => sendPumpCommand(true, false)}
                >
                  Nyalakan Relay 1
                </button>
                <button
                  type="button"
                  className="btn btn-stop"
                  disabled={!pump || pumpBusy}
                  onClick={() => sendPumpCommand(false, r2Cmd)}
                >
                  Matikan Relay 1
                </button>
                {!r1Cmd && (r2Cmd || r2Actual) && (
                  <span className="interlock-note">Matikan Relay 2 dahulu</span>
                )}
              </div>
            </article>

            <article className="card pump-card">
              <div className="pump-header">
                <div>
                  <h3>Pompa Pengisi</h3>
                  <span className="pump-channel">Relay 2 · GPIO 26</span>
                </div>
                <span className="pump-state" data-on={r2Actual}>
                  {r2Actual ? 'ON' : 'OFF'}
                </span>
              </div>
              <div className="pump-sync">
                Perintah: <strong>{pump ? (r2Cmd ? 'ON' : 'OFF') : '--'}</strong> · Aktual ESP32:{' '}
                <strong>{pump ? (r2Actual ? 'ON' : 'OFF') : '--'}</strong>
                {r2SyncPending && <span className="sync-wait"> (Menunggu sinkronisasi ESP32...)</span>}
              </div>
              <div className="pump-actions">
                <button
                  type="button"
                  className="btn btn-primary"
                  disabled={!pump || pumpBusy || r2Cmd || r1Cmd || r1Actual}
                  onClick={() => sendPumpCommand(false, true)}
                >
                  Nyalakan Relay 2
                </button>
                <button
                  type="button"
                  className="btn btn-stop"
                  disabled={!pump || pumpBusy}
                  onClick={() => sendPumpCommand(r1Cmd, false)}
                >
                  Matikan Relay 2
                </button>
                {!r2Cmd && (r1Cmd || r1Actual) && (
                  <span className="interlock-note">Matikan Relay 1 dahulu</span>
                )}
              </div>
            </article>
          </div>
        </section>

        <section aria-labelledby="history-heading">
          <div className="section-header">
            <h2 id="history-heading">Tren 20 Pembacaan Terakhir</h2>
            <div className="chart-tabs" role="tablist" aria-label="Pilih metrik grafik">
              {[
                { key: 'temperature', label: 'Suhu (°C)' },
                { key: 'water_level_percent', label: 'Air (%)' },
                { key: 'ph', label: 'pH' },
              ].map((tab) => (
                <button
                  key={tab.key}
                  type="button"
                  role="tab"
                  aria-selected={chartMetric === tab.key}
                  className={`tab-btn ${chartMetric === tab.key ? 'active' : ''}`}
                  onClick={() => setChartMetric(tab.key)}
                >
                  {tab.label}
                </button>
              ))}
            </div>
          </div>

          <div className="card chart-card">
            <TrendChart rows={sensorRows} metric={chartMetric} />
          </div>

          <div className="card table-card">
            <div className="table-scroll">
              <table>
                <thead>
                  <tr>
                    <th>Waktu</th>
                    <th>Suhu</th>
                    <th>pH</th>
                    <th>Air</th>
                    <th>Jarak</th>
                    <th>Penguras (R1)</th>
                    <th>Pengisi (R2)</th>
                  </tr>
                </thead>
                <tbody>
                  {sensorRows.length === 0 ? (
                    <tr>
                      <td colSpan={7} className="empty-cell">
                        {loading
                          ? 'Memuat riwayat sensor...'
                          : 'Belum ada data sensor untuk device01. Pastikan ESP32 menyala dan terhubung WiFi.'}
                      </td>
                    </tr>
                  ) : (
                    sensorRows.map((row) => (
                      <tr key={row.id ?? row.created_at}>
                        <td>{formatTime(row.created_at)}</td>
                        <td>{row.temperature != null ? `${Number(row.temperature).toFixed(1)} °C` : '--'}</td>
                        <td>{row.ph != null ? Number(row.ph).toFixed(2) : '--'}</td>
                        <td>{row.water_level_percent != null ? `${Math.round(row.water_level_percent)}%` : '--'}</td>
                        <td>{row.distance_cm != null ? `${Number(row.distance_cm).toFixed(1)} cm` : '--'}</td>
                        <td>
                          <span className="table-pill" data-on={Boolean(row.relay1)}>
                            {row.relay1 ? 'ON' : 'OFF'}
                          </span>
                        </td>
                        <td>
                          <span className="table-pill" data-on={Boolean(row.relay2)}>
                            {row.relay2 ? 'ON' : 'OFF'}
                          </span>
                        </td>
                      </tr>
                    ))
                  )}
                </tbody>
              </table>
            </div>
          </div>
        </section>
      </main>
    </div>
  );
}
