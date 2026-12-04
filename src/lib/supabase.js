import { createClient } from '@supabase/supabase-js';

export const SUPABASE_URL = import.meta.env.VITE_SUPABASE_URL;
export const SUPABASE_KEY = import.meta.env.VITE_SUPABASE_PUBLISHABLE_KEY;

if (!SUPABASE_URL || !SUPABASE_KEY) {
  throw new Error('VITE_SUPABASE_URL dan VITE_SUPABASE_PUBLISHABLE_KEY wajib diisi di .env');
}

export const supabase = createClient(SUPABASE_URL, SUPABASE_KEY);
export const DEVICE_ID = 'device01';

export async function setMute(mute) {
  const res = await fetch(`${SUPABASE_URL}/rest/v1/buzzer_control?device_id=eq.${DEVICE_ID}`, {
    method: 'PATCH',
    headers: {
      apikey: SUPABASE_KEY,
      'Content-Type': 'application/json',
      Prefer: 'return=minimal',
    },
    body: JSON.stringify({ mute_command: mute }),
  });
  if (!res.ok) {
    const text = await res.text();
    throw new Error(text || `Gagal update buzzer_control (${res.status})`);
  }
}

export async function getBuzzerStatus() {
  const res = await fetch(
    `${SUPABASE_URL}/rest/v1/buzzer_control?device_id=eq.${DEVICE_ID}&select=alarm_active,temp_status,ph_status,buzzer_muted,mute_command`,
    { headers: { apikey: SUPABASE_KEY } }
  );
  if (!res.ok) {
    const text = await res.text();
    throw new Error(text || `Gagal membaca buzzer_control (${res.status})`);
  }
  const rows = await res.json();
  return rows[0] || null;
}
