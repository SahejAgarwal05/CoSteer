'use strict';
const $ = id => document.getElementById(id);
let session = null;
let starting = false;
let sending = false;
let dirty = false;
const held = new Set();

function message(text) { $('message').textContent = text; }
async function api(path, body, token) {
  const response = await fetch(path, {
    method: body === undefined ? 'GET' : 'POST',
    headers: { ...(body === undefined ? {} : { 'Content-Type': 'application/json' }),
      ...(token ? { 'X-Session-Token': token } : {}) },
    body: body === undefined ? undefined : JSON.stringify(body),
    signal: AbortSignal.timeout(1000), cache: 'no-store',
  });
  const result = await response.json();
  if (!response.ok) throw new Error(result.error || `HTTP ${response.status}`);
  return result;
}
function direction() {
  return Number(held.has('w')) - Number(held.has('s'));
}
function paintControls() {
  $('forward').classList.toggle('active', direction() === 1);
  $('reverse').classList.toggle('active', direction() === -1);
}
function clearLocal() {
  session = null; held.clear(); dirty = false; paintControls(); $('game').hidden = true;
}
async function endGame(reason = 'Game ended. Choose a car to play again.') {
  const old = session;
  clearLocal(); message(reason);
  if (old) {
    try { await api(`/api/cars/${old.id}/stop`, {}, old.token); }
    catch (_) { /* The server and car also expire stale controls independently. */ }
  }
}
async function sendControl() {
  if (!session || document.hidden) return;
  if (sending) { dirty = true; return; }
  sending = true; dirty = false;
  const current = session;
  try {
    await api(`/api/cars/${current.id}/control`, { left: direction(), seq: current.seq++ }, current.token);
  } catch (error) {
    if (session === current) await endGame(`Controls stopped: ${error.message}`);
  } finally {
    sending = false;
    if (dirty && session) void sendControl();
  }
}
function changeKey(key, down) {
  if (!session) return;
  if (down) held.add(key); else held.delete(key);
  paintControls(); void sendControl();
}
for (const [id, key] of [['forward', 'w'], ['reverse', 's']]) {
  $(id).addEventListener('pointerdown', event => {
    if (event.button !== 0 || !session) return;
    event.preventDefault(); $(id).setPointerCapture(event.pointerId); changeKey(key, true);
  });
  for (const type of ['pointerup', 'pointercancel', 'lostpointercapture']) {
    $(id).addEventListener(type, () => changeKey(key, false));
  }
}
window.addEventListener('keydown', event => {
  const key = event.key.toLowerCase();
  if (session && (key === 'w' || key === 's')) {
    event.preventDefault(); if (!event.repeat) changeKey(key, true);
  }
});
window.addEventListener('keyup', event => {
  const key = event.key.toLowerCase();
  if (session && (key === 'w' || key === 's')) { event.preventDefault(); changeKey(key, false); }
});
window.addEventListener('blur', () => { held.clear(); paintControls(); void sendControl(); });
document.addEventListener('visibilitychange', () => {
  if (document.hidden && session) void endGame('Game ended because you left this tab.');
});
window.addEventListener('pagehide', () => {
  if (session) {
    void fetch(`/api/cars/${session.id}/stop`, { method: 'POST', keepalive: true,
      headers: { 'X-Session-Token': session.token } }).catch(() => {});
  }
});
$('stop').addEventListener('click', () => void endGame());
async function startGame(car) {
  if (session || starting) return;
  starting = true;
  try {
    const result = await api(`/api/cars/${car.id}/start`, {});
    session = { id: car.id, token: result.session_token, seq: 0 };
    held.clear(); paintControls();
    if (document.hidden) { await endGame(); return; }
    $('car-name').textContent = `${car.name} (${car.id})`; $('game').hidden = false;
    $('timer').textContent = '05:00 · waiting for W + GPIO 18 HIGH';
    message('Connected. Hold W with GPIO 18 HIGH to start the five-minute timer.');
    await sendControl();
  } catch (error) { message(error.message); }
  finally { starting = false; }
}
function render(cars) {
  const nodes = cars.map(car => {
    const article = document.createElement('article'); article.className = 'card';
    const title = document.createElement('h2'); title.textContent = car.name;
    const identity = document.createElement('div'); identity.className = 'device-id';
    identity.textContent = `ESP32 ID: ${car.id}`;
    const status = document.createElement('p');
    status.textContent = !car.online ? 'Offline' : session?.id === car.id ? 'Connected to you'
      : car.game_ended ? 'Game ended · reset robot to play again' : car.available ? 'Available' : 'In use by another player';
    const button = document.createElement('button');
    button.textContent = session?.id === car.id ? 'Connected' : !car.online ? 'Offline'
      : car.game_ended ? 'Reset required' : !car.available ? 'In use' : 'Connect & start';
    button.disabled = !car.available || !!session || starting;
    button.addEventListener('click', () => void startGame(car));
    article.append(title, identity, status, button); return article;
  });
  $('cars').replaceChildren(...nodes);
  if (!session) return;
  const car = cars.find(c => c.id === session.id);
  if (!car || !car.online || !car.in_game) { void endGame('Car disconnected or game ended.'); return; }
  $('digital-pin').textContent = car.digital_pin ?? '—';
  $('digital-value').textContent = car.digital_value ?? '—';
  $('digital-level').textContent = car.digital_value == null ? 'Unavailable' : car.digital_value === 1 ? 'HIGH' : 'LOW';
  const measurement = value => Number.isFinite(value) ? value.toFixed(1) : '—';
  $('distance').textContent = measurement(car.distance_cm);
  $('displacement').textContent = measurement(car.displacement_cm);
  $('bearing').textContent = measurement(car.bearing_deg);
  $('displacement-bearing').textContent = measurement(car.displacement_bearing_deg);
  $('collided').textContent = car.collided == null ? '—' : car.collided ? 'COLLIDED' : 'Clear';
  $('collision-count').textContent = Number.isInteger(car.collision_count)
    ? `${car.collision_count} so far` : 'Count unavailable';
  $('game-status').textContent = car.game_ended ? 'Ended' : 'Not ended';
  $('user-command').textContent = car.left_command === 1 ? 'W' : car.left_command === -1 ? 'S' : 'STOP';
  $('freshness').textContent = `Last telemetry update: ${car.telemetry_age_ms} ms ago`;
  const seconds = Math.ceil(car.remaining_ms / 1000);
  const clock = `${String(Math.floor(seconds / 60)).padStart(2, '0')}:${String(seconds % 60).padStart(2, '0')}`;
  $('timer').textContent = car.timer_started ? `${clock} remaining` : '05:00 · waiting for W + GPIO 18 HIGH';
}
async function poll() {
  try {
    const result = await api('/api/cars'); render(result.cars);
    if (!session) message(result.cars.some(c => c.available)
      ? 'Choose an available car to start.' : 'Waiting for an available car…');
  } catch (_) {
    if (session) await endGame('Server disconnected. Controls stopped.');
    else message('Cannot reach the server. Reconnecting…');
    $('cars').replaceChildren();
  } finally { setTimeout(poll, 250); }
}
setInterval(() => void sendControl(), 100);
void poll();
