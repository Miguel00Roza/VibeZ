#pragma once

#include <string_view>

namespace vibez::server {

// Single-page viewer. It is embedded in the server binary so the web UI can be
// served from any folder without extra files, and it uses only browser APIs so
// it works on desktop and mobile without installing anything.
inline constexpr std::string_view kWebPageHtml = R"HTML(<!doctype html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
<meta name="theme-color" content="#0b0d10">
<meta name="color-scheme" content="dark">
<title>VibeZ · Tela ao vivo</title>
<style>
  :root {
    color-scheme: dark;
    --bg: #0b0d10;
    --bg-soft: #12151a;
    --panel: rgba(22, 26, 32, .94);
    --line: #262c36;
    --line-soft: #1d232c;
    --text: #eef1f5;
    --muted: #97a1b1;
    --accent: #4ade80;
    --accent-strong: #22c55e;
    --blue: #93c5fd;
    --danger: #f87171;
    --radius: 12px;
    --shadow: 0 10px 30px rgba(0, 0, 0, .35);
  }
  * { box-sizing: border-box; }
  [hidden] { display: none !important; }
  html, body { height: 100%; }
  body {
    margin: 0;
    background: radial-gradient(1200px 600px at 50% -10%, #1a2028 0%, var(--bg) 60%);
    color: var(--text);
    font-family: "Segoe UI", system-ui, -apple-system, "Helvetica Neue", sans-serif;
    font-size: 15px;
    display: flex;
    flex-direction: column;
    height: 100vh;
    height: 100dvh;
    overflow: hidden;
    -webkit-tap-highlight-color: transparent;
  }
  header {
    display: flex;
    align-items: center;
    gap: 14px;
    padding: 12px 20px;
    background: var(--panel);
    border-bottom: 1px solid var(--line);
    flex-wrap: wrap;
    z-index: 2;
  }
  .brand { display: flex; align-items: baseline; gap: 10px; white-space: nowrap; }
  .brand .logo { font-weight: 800; letter-spacing: .4px; font-size: 19px; }
  .brand .logo strong { color: var(--accent); }
  .brand .tagline { color: var(--muted); font-size: 13px; font-weight: 500; }
  #status {
    display: inline-flex;
    align-items: center;
    gap: 8px;
    padding: 6px 12px;
    border-radius: 999px;
    border: 1px solid var(--line);
    background: var(--bg-soft);
    color: var(--muted);
    font-size: 12px;
    font-weight: 600;
    white-space: nowrap;
  }
  #status[data-tone="live"] {
    color: var(--accent);
    border-color: rgba(74, 222, 128, .35);
    background: rgba(74, 222, 128, .08);
  }
  #status[data-tone="off"] {
    color: var(--danger);
    border-color: rgba(248, 113, 113, .35);
    background: rgba(248, 113, 113, .08);
  }
  .dot { width: 8px; height: 8px; border-radius: 50%; background: #6b7280; flex: 0 0 auto; }
  #status[data-tone="live"] .dot {
    background: var(--accent);
    box-shadow: 0 0 10px var(--accent);
    animation: pulse 2s infinite;
  }
  #status[data-tone="off"] .dot { background: var(--danger); }
  @keyframes pulse { 50% { opacity: .35; } }
  .picker { display: flex; align-items: center; gap: 8px; margin-left: auto; min-width: 0; }
  .picker-label {
    color: var(--muted);
    font-size: 11px;
    font-weight: 700;
    letter-spacing: .7px;
    text-transform: uppercase;
    white-space: nowrap;
  }
  select, button, a.button {
    font: inherit;
    color: var(--text);
    background: #242a33;
    border: 1px solid #333b47;
    border-radius: 10px;
    padding: 8px 12px;
    min-height: 38px;
    cursor: pointer;
  }
  select { max-width: 42vw; }
  button, a.button {
    font-size: 13px;
    font-weight: 600;
    display: inline-flex;
    align-items: center;
    justify-content: center;
    gap: 7px;
    transition: background .15s ease, border-color .15s ease, transform .1s ease;
    user-select: none;
  }
  button:hover, a.button:hover { background: #2b323d; border-color: #3d4756; }
  button:active, a.button:active { transform: scale(.97); }
  button:disabled { opacity: .45; cursor: default; transform: none; }
  button svg, a.button svg { width: 16px; height: 16px; flex: 0 0 auto; }
  a.button { text-decoration: none; }
  select:focus-visible, button:focus-visible, a.button:focus-visible, input:focus-visible {
    outline: 2px solid var(--accent);
    outline-offset: 2px;
  }
  main#stage {
    position: relative;
    flex: 1;
    min-height: 0;
    background: #000;
    overflow: hidden;
  }
  #screen, #h264screen {
    display: none;
    width: 100%;
    height: 100%;
    object-fit: contain;
    object-position: center;
    user-select: none;
    -webkit-user-select: none;
    -webkit-user-drag: none;
  }
  #screen.visible, #h264screen.visible { display: block; animation: fade .25s ease; }
  @keyframes fade { from { opacity: 0; } to { opacity: 1; } }
  #placeholder {
    position: absolute;
    inset: 0;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    text-align: center;
    padding: 32px;
    color: var(--muted);
    background: radial-gradient(600px 320px at 50% 42%, #171b21 0%, #0a0c0f 75%);
  }
  #placeholder h1 {
    color: var(--text);
    font-size: clamp(18px, 4vw, 23px);
    font-weight: 600;
    margin: 1.1em 0 .4em;
    max-width: 460px;
  }
  #placeholder p { margin: 0; line-height: 1.55; font-size: 15px; max-width: 460px; }
  .wave {
    width: 64px;
    height: 64px;
    border-radius: 50%;
    border: 2px solid #343b47;
    position: relative;
  }
  .wave::after {
    content: "";
    position: absolute;
    inset: -2px;
    border-radius: 50%;
    border: 2px solid var(--accent);
    animation: ring 2.2s ease-out infinite;
  }
  @keyframes ring {
    0% { transform: scale(.7); opacity: .9; }
    100% { transform: scale(1.6); opacity: 0; }
  }
  #overlay {
    position: absolute;
    right: 16px;
    bottom: 16px;
    z-index: 3;
    display: flex;
    gap: 8px;
    padding: 8px;
    background: rgba(12, 15, 19, .8);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    box-shadow: var(--shadow);
  }
  #overlay button { min-height: 32px; padding: 6px 10px; font-size: 12px; }
  footer {
    display: flex;
    align-items: center;
    gap: 14px;
    flex-wrap: wrap;
    padding: 10px 20px;
    padding-bottom: calc(10px + env(safe-area-inset-bottom));
    background: var(--panel);
    border-top: 1px solid var(--line);
    z-index: 2;
  }
  .meta-wrap { display: flex; flex-direction: column; gap: 5px; min-width: 0; flex: 1 1 260px; }
  #meta {
    font-size: 13px;
    font-weight: 600;
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .badges { display: flex; gap: 6px; flex-wrap: wrap; }
  .chip {
    font-size: 11px;
    font-weight: 600;
    padding: 2px 8px;
    border-radius: 999px;
    background: #242a33;
    color: var(--muted);
    border: 1px solid var(--line-soft);
  }
  .chip.on { color: var(--accent); border-color: rgba(74, 222, 128, .3); background: rgba(74, 222, 128, .08); }
  .chip.off { color: var(--muted); }
  .actions { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; margin-left: auto; }
  #volume { width: 108px; accent-color: var(--accent); cursor: pointer; }
  #sound.live {
    border-color: rgba(74, 222, 128, .5);
    color: var(--accent);
    background: rgba(74, 222, 128, .1);
  }
  #sound.pending { animation: pulse 2s infinite; }
  #pip.active {
    border-color: rgba(96, 165, 250, .5);
    color: var(--blue);
    background: rgba(96, 165, 250, .12);
  }
  @media (max-width: 720px) {
    header { padding: 10px 12px; gap: 10px; }
    #status { margin-left: auto; }
    .picker { flex: 1 1 100%; margin-left: 0; }
    .picker select { flex: 1; max-width: none; }
    footer { padding: 10px 12px calc(10px + env(safe-area-inset-bottom)); gap: 10px; }
    .meta-wrap { flex-basis: 100%; }
    .actions { width: 100%; margin-left: 0; }
    .actions button, .actions a.button { flex: 1 1 auto; }
    #volume { flex: 1 1 100%; width: auto; }
  }
  @media (max-width: 480px) {
    .brand .tagline { display: none; }
    .picker-label { display: none; }
    .actions button .label, .actions a.button .label { display: none; }
    .actions button, .actions a.button { padding: 8px; min-width: 42px; }
  }
  @media (prefers-reduced-motion: reduce) {
    * { animation-duration: .001ms !important; animation-iteration-count: 1 !important; transition: none !important; }
  }
</style>
</head>
<body>
<header>
  <div class="brand">
    <span class="logo">Vibe<strong>Z</strong></span>
    <span class="tagline">Tela ao vivo</span>
  </div>
  <div id="status" role="status" aria-live="polite" data-tone="idle">
    <span id="dot" class="dot"></span>
    <span id="statusText">conectando…</span>
  </div>
  <label class="picker">
    <span class="picker-label">Transmissão</span>
    <select id="picker" aria-label="Escolha quem compartilha a tela">
      <option value="0">Automático (mais recente)</option>
    </select>
  </label>
</header>
<main id="stage">
  <img id="screen" alt="Tela compartilhada">
  <canvas id="h264screen" aria-label="Tela compartilhada"></canvas>
  <div id="placeholder">
    <div class="wave"></div>
    <h1 id="placeholderTitle">Aguardando alguém compartilhar a tela</h1>
    <p id="placeholderText">Abra o <strong>VibeZ</strong>, entre em um canal e clique em <strong>Compartilhar tela</strong>.</p>
  </div>
  <div id="overlay" hidden>
    <button id="overlayPip" type="button" title="Ver em picture-in-picture">PiP</button>
    <button id="overlayExit" type="button" title="Sair da tela cheia (Esc)">
      <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M8 3H5a2 2 0 0 0-2 2v3"/><path d="M16 3h3a2 2 0 0 1 2 2v3"/><path d="M8 21H5a2 2 0 0 1-2-2v-3"/><path d="M16 21h3a2 2 0 0 0 2-2v-3"/></svg>
      <span>Sair</span>
    </button>
  </div>
</main>
<footer>
  <div class="meta-wrap">
    <div class="meta" id="meta">—</div>
    <div class="badges" id="badges"></div>
  </div>
  <div class="actions">
    <button id="sound" type="button" title="Ativar som (M)">
      <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M11 5 6 9H3v6h3l5 4V5Z"/><path d="M15.5 8.5a5 5 0 0 1 0 7"/><path d="M18.5 5.5a9 9 0 0 1 0 13"/></svg>
      <span class="label" id="soundLabel">Ativar som</span>
    </button>
    <input id="volume" type="range" min="0" max="100" step="1" value="80" aria-label="Volume do som compartilhado" hidden>
    <button id="pip" type="button" title="Ver em picture-in-picture (P)" aria-pressed="false" disabled>
      <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><rect x="3" y="4" width="18" height="14" rx="2"/><rect x="12" y="10" width="7" height="6" rx="1"/></svg>
      <span class="label" id="pipLabel">Picture-in-picture</span>
    </button>
    <button id="fullscreen" type="button" title="Tela cheia (F)">
      <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M8 3H5a2 2 0 0 0-2 2v3"/><path d="M16 3h3a2 2 0 0 1 2 2v3"/><path d="M8 21H5a2 2 0 0 1-2-2v-3"/><path d="M16 21h3a2 2 0 0 0 2-2v-3"/></svg>
      <span class="label" id="fullscreenLabel">Tela cheia</span>
    </button>
    <a class="button" id="download" href="#" download="vibez-tela.jpg" title="Baixar o quadro atual" hidden>
      <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M12 3v12"/><path d="m7 10 5 5 5-5"/><path d="M5 21h14"/></svg>
      <span class="label">Baixar imagem</span>
    </a>
    <button id="reload" type="button" title="Recarregar a transmissão (R)">
      <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M21 12a9 9 0 1 1-2.64-6.36"/><path d="M21 3v6h-6"/></svg>
      <span class="label">Recarregar</span>
    </button>
  </div>
</footer>
<script>
(() => {
  'use strict';

  const stage = document.getElementById('stage');
  const screenEl = document.getElementById('screen');
  const h264Canvas = document.getElementById('h264screen');
  const placeholder = document.getElementById('placeholder');
  const placeholderTitle = document.getElementById('placeholderTitle');
  const placeholderText = document.getElementById('placeholderText');
  const picker = document.getElementById('picker');
  const statusEl = document.getElementById('status');
  const dot = document.getElementById('dot');
  const statusText = document.getElementById('statusText');
  const meta = document.getElementById('meta');
  const badges = document.getElementById('badges');
  const download = document.getElementById('download');
  const fullscreenButton = document.getElementById('fullscreen');
  const fullscreenLabel = document.getElementById('fullscreenLabel');
  const reloadButton = document.getElementById('reload');
  const soundButton = document.getElementById('sound');
  const soundLabel = document.getElementById('soundLabel');
  const volume = document.getElementById('volume');
  const pipButton = document.getElementById('pip');
  const pipLabel = document.getElementById('pipLabel');
  const overlay = document.getElementById('overlay');
  const overlayExit = document.getElementById('overlayExit');
  const overlayPip = document.getElementById('overlayPip');

  const state = {
    streams: [],
    selection: 0,      // 0 follows the newest sharer automatically.
    requested: -1,     // Session id currently requested from the server.
    mode: 'mjpeg',
    pollTimer: null,
    objectUrl: null,
    pickerSignature: '',
    // Set when WebCodecs is missing or the decoder errored; the page then
    // stays on MJPEG for the rest of the visit.
    h264Blocked: false,
  };

  // Picture-in-picture keeps the live <img> alive. Chromium supports the
  // Document PiP API, which lets us move the element itself into a floating
  // window; other browsers get a canvas -> <video> fallback.
  const pipState = {
    mode: null,        // 'document' or 'canvas'
    window: null,
    home: null,
    element: null,
    canvas: null,
    video: null,
    stream: null,
    timer: 0,
  };

  const videoProbe = document.createElement('video');
  const canvasProbe = document.createElement('canvas');
  const hasDocumentPip = Boolean(window.documentPictureInPicture &&
    typeof window.documentPictureInPicture.requestWindow === 'function');
  const hasCanvasCapture = typeof canvasProbe.captureStream === 'function';
  const hasVideoPip = typeof videoProbe.requestPictureInPicture === 'function' &&
    document.pictureInPictureEnabled !== false;
  const hasWebkitPip = typeof videoProbe.webkitSetPresentationMode === 'function';
  const pipSupported = hasDocumentPip || (hasCanvasCapture && (hasVideoPip || hasWebkitPip));
  if (!pipSupported) {
    pipButton.hidden = true;
    overlayPip.hidden = true;
  }

  // Shared-computer sound. Browsers only allow audio after a user gesture, so
  // the stream starts on the "Ativar som" button (or the first tap when the
  // preference was saved from a previous visit).
  const audio = {
    ctx: null,
    gain: null,
    on: false,
    running: false,
    runId: 0,
    controller: null,
    nextTime: 0,
    carry: null,
    sources: [],
    selection: null,
    lastBytesAt: 0,
  };

  try {
    audio.on = window.localStorage.getItem('vibez-sound') === '1';
    const savedVolume = Number(window.localStorage.getItem('vibez-volume'));
    if (Number.isFinite(savedVolume) && savedVolume >= 0 && savedVolume <= 100) volume.value = String(savedVolume);
  } catch (error) {
    // Storage can be disabled; sound still works for this visit.
  }

  // WebCodecs receiver. It plays the H.264 route into a canvas; when anything
  // is unavailable the page keeps using the MJPEG <img>, so older browsers and
  // senders without H.264 still work.
  const hasWebCodecs = typeof window.VideoDecoder === 'function' &&
    typeof window.EncodedVideoChunk === 'function';
  const h264 = {
    supported: hasWebCodecs,
    decoder: null,
    controller: null,
    runId: 0,
    ctx: null,
    frames: 0,
    waitingKeyframe: true,
    sessionId: 0,
  };

  function updateSoundButton() {
    soundLabel.textContent = audio.running ? 'Som ligado' : 'Ativar som';
    soundButton.classList.toggle('live', audio.running);
    soundButton.classList.toggle('pending', audio.on && !audio.running);
    soundButton.setAttribute('aria-label', audio.running ? 'Desligar som compartilhado' : 'Ativar som compartilhado');
    soundButton.title = audio.running ? 'Desligar som (M)' : 'Ativar som (M)';
    volume.hidden = !audio.on;
  }

  async function ensureAudioContext() {
    const Ctx = window.AudioContext || window.webkitAudioContext;
    if (!Ctx) return false;
    if (!audio.ctx) {
      audio.ctx = new Ctx({ latencyHint: 'interactive' });
      audio.gain = audio.ctx.createGain();
      audio.gain.gain.value = Number(volume.value) / 100;
      audio.gain.connect(audio.ctx.destination);
    }
    try {
      if (audio.ctx.state === 'suspended') await audio.ctx.resume();
    } catch (error) {
      return false;
    }
    return audio.ctx.state === 'running';
  }

  function stopAudio() {
    audio.running = false;
    ++audio.runId;
    if (audio.controller) {
      audio.controller.abort();
      audio.controller = null;
    }
    audio.carry = null;
    audio.nextTime = 0;
    for (const source of audio.sources) {
      try { source.stop(); } catch (error) { /* Already ended. */ }
    }
    audio.sources = [];
    updateSoundButton();
  }

  function schedulePcm(samples) {
    const ctx = audio.ctx;
    if (!ctx || !samples.length) return;
    if (!audio.nextTime || audio.nextTime < ctx.currentTime - 0.05) {
      // A small prebuffer absorbs network jitter without adding audible delay.
      audio.nextTime = ctx.currentTime + 0.18;
    }
    // If we ever run far ahead (clock drift), drop fresh data instead of
    // stacking minutes of latency.
    if (audio.nextTime - ctx.currentTime > 0.8) return;

    const buffer = ctx.createBuffer(1, samples.length, 48000);
    buffer.getChannelData(0).set(samples);
    const source = ctx.createBufferSource();
    source.buffer = buffer;
    source.connect(audio.gain);
    source.start(audio.nextTime);
    audio.nextTime += buffer.duration;
    audio.sources.push(source);
    source.onended = () => {
      const index = audio.sources.indexOf(source);
      if (index >= 0) audio.sources.splice(index, 1);
    };
  }

  function feedPcm(chunk) {
    let data = chunk;
    if (audio.carry && audio.carry.length) {
      const merged = new Uint8Array(audio.carry.length + data.length);
      merged.set(audio.carry);
      merged.set(data, audio.carry.length);
      data = merged;
    }
    const count = Math.floor(data.length / 2);
    if (count === 0) {
      audio.carry = data;
      return;
    }
    const view = new DataView(data.buffer, data.byteOffset, count * 2);
    const samples = new Float32Array(count);
    for (let index = 0; index < count; ++index) {
      samples[index] = view.getInt16(index * 2, true) / 32768;
    }
    audio.carry = data.slice(count * 2);
    schedulePcm(samples);
  }

  async function startAudio() {
    if (!audio.on) return;
    audio.selection = state.selection;
    if (!(await ensureAudioContext())) {
      audio.on = false;
      audio.selection = null;
      updateSoundButton();
      return;
    }
    stopAudio();

    const runId = ++audio.runId;
    audio.running = true;
    audio.carry = null;
    audio.nextTime = 0;
    const controller = new AbortController();
    audio.controller = controller;
    updateSoundButton();

    const requestId = state.selection;
    try {
      const response = await fetch('/audio.pcm?session=' + requestId + '&t=' + Date.now(),
                                   { cache: 'no-store', signal: controller.signal });
      if (!response.ok || !response.body) throw new Error('HTTP ' + response.status);
      const reader = response.body.getReader();
      while (audio.running && audio.runId === runId) {
        const { value, done } = await reader.read();
        if (done) break;
        if (value && value.length) {
          audio.lastBytesAt = performance.now();
          feedPcm(value);
        }
      }
    } catch (error) {
      // The retry below runs while the user still wants sound.
    }

    if (audio.running && audio.runId === runId) {
      // The server closes the stream when the share ends or the listener is
      // slow. Reconnect shortly, and stop cleanly if nobody is sharing.
      window.setTimeout(() => {
        if (audio.running && audio.runId === runId) {
          if (state.streams.length) startAudio();
          else { stopAudio(); audio.selection = null; }
        }
      }, 1200);
    }
  }

  soundButton.addEventListener('click', async () => {
    if (!audio.on) {
      audio.on = true;
      try { window.localStorage.setItem('vibez-sound', '1'); } catch (error) { /* ignore */ }
      updateSoundButton();
      await startAudio();
    } else if (!audio.running) {
      await startAudio();
    } else {
      audio.on = false;
      try { window.localStorage.setItem('vibez-sound', '0'); } catch (error) { /* ignore */ }
      stopAudio();
    }
  });

  volume.addEventListener('input', () => {
    if (audio.gain) audio.gain.gain.value = Number(volume.value) / 100;
    try { window.localStorage.setItem('vibez-volume', volume.value); } catch (error) { /* ignore */ }
  });

  updateSoundButton();

  function setStatus(label, tone) {
    statusText.textContent = label;
    statusEl.dataset.tone = tone || 'idle';
    dot.classList.toggle('live', tone === 'live');
  }

  function setBadges(items) {
    badges.replaceChildren(...items.map((item) => {
      const chip = document.createElement('span');
      chip.className = 'chip' + (item.tone ? ' ' + item.tone : '');
      chip.textContent = item.label;
      return chip;
    }));
  }

  function updatePipButton() {
    const active = Boolean(pipState.mode);
    pipButton.classList.toggle('active', active);
    pipButton.setAttribute('aria-pressed', active ? 'true' : 'false');
    pipLabel.textContent = active ? 'Sair do PiP' : 'Picture-in-picture';
    pipButton.title = active ? 'Sair do picture-in-picture (P)' : 'Ver em picture-in-picture (P)';
    overlayPip.textContent = active ? 'Sair do PiP' : 'PiP';
  }

  function restoreScreenElement() {
    const home = pipState.home;
    const element = pipState.element || screenEl;
    pipState.home = null;
    pipState.element = null;
    if (home && home.parent && home.parent.isConnected) {
      if (home.next && home.next.parentNode === home.parent) home.parent.insertBefore(element, home.next);
      else home.parent.appendChild(element);
    } else if (element.parentNode !== stage) {
      stage.insertBefore(element, placeholder);
    }
    // showWaiting() removes the class again when nobody is sharing.
    if (activeScreenWidth() > 0) element.classList.add('visible');
  }

  function cleanupCanvasPip() {
    if (pipState.timer) {
      window.clearInterval(pipState.timer);
      pipState.timer = 0;
    }
    const video = pipState.video;
    const stream = pipState.stream;
    pipState.video = null;
    pipState.stream = null;
    pipState.canvas = null;
    if (video) {
      if (document.pictureInPictureElement === video && document.exitPictureInPicture) {
        document.exitPictureInPicture().catch(() => {});
      } else if (typeof video.webkitSetPresentationMode === 'function') {
        try { video.webkitSetPresentationMode('inline'); } catch (error) { /* ignore */ }
      }
      try { video.pause(); } catch (error) { /* ignore */ }
      video.srcObject = null;
      video.remove();
    }
    if (stream) stream.getTracks().forEach((track) => track.stop());
  }

  function restoreFromPip() {
    const mode = pipState.mode;
    if (!mode) return;
    pipState.mode = null;
    if (mode === 'document') {
      const pipWindow = pipState.window;
      pipState.window = null;
      restoreScreenElement();
      if (pipWindow && !pipWindow.closed) {
        try { pipWindow.close(); } catch (error) { /* ignore */ }
      }
    } else {
      cleanupCanvasPip();
    }
    updatePipButton();
  }

  async function startDocumentPip() {
    const dpip = window.documentPictureInPicture;
    if (!dpip || typeof dpip.requestWindow !== 'function') return false;
    const pipWindow = await dpip.requestWindow({ width: 480, height: 270 });
    const style = pipWindow.document.createElement('style');
    style.textContent =
      'html,body{margin:0;height:100%;background:#000;overflow:hidden}' +
      'img,canvas{display:block;width:100%;height:100%;object-fit:contain}' +
      'body::after{content:"VibeZ";position:fixed;left:12px;top:10px;color:#4ade80;' +
      'font:700 12px/1 "Segoe UI",system-ui,sans-serif;letter-spacing:.6px;opacity:.75;pointer-events:none}';
    pipWindow.document.head.appendChild(style);
    pipWindow.document.title = 'VibeZ · Tela ao vivo';

    const element = activeScreen();
    element.classList.add('visible');
    pipState.home = { parent: element.parentNode, next: element.nextSibling };
    pipState.element = element;
    pipWindow.document.body.appendChild(element);
    pipState.mode = 'document';
    pipState.window = pipWindow;
    pipWindow.addEventListener('pagehide', () => {
      if (pipState.mode === 'document' && pipState.window === pipWindow) restoreFromPip();
    }, { once: true });
    return true;
  }

  async function startCanvasPip() {
    const canvas = document.createElement('canvas');
    const source = activeScreen();
    canvas.width = activeScreenWidth() || source.width || 1280;
    canvas.height = activeScreenHeight() || source.height || 720;
    const context = canvas.getContext('2d');
    if (!context) throw new Error('canvas 2d indisponível');

    const video = document.createElement('video');
    video.muted = true;
    video.autoplay = true;
    video.playsInline = true;
    video.setAttribute('playsinline', '');
    video.style.cssText = 'position:fixed;left:0;top:0;width:2px;height:2px;opacity:.01;pointer-events:none;';
    document.body.appendChild(video);

    const stream = canvas.captureStream ? canvas.captureStream(15) : canvas.mozCaptureStream(15);
    video.srcObject = stream;
    try { await video.play(); } catch (error) { /* PiP may still start. */ }
    await new Promise((resolve) => {
      if (video.readyState >= 1) { resolve(); return; }
      const timer = window.setTimeout(resolve, 800);
      video.addEventListener('loadedmetadata', () => { window.clearTimeout(timer); resolve(); }, { once: true });
    });

    pipState.mode = 'canvas';
    pipState.canvas = canvas;
    pipState.video = video;
    pipState.stream = stream;

    const draw = () => {
      if (pipState.mode !== 'canvas' || pipState.video !== video) return;
      const width = activeScreenWidth();
      const height = activeScreenHeight();
      if (width && height) {
        if (canvas.width !== width || canvas.height !== height) {
          canvas.width = width;
          canvas.height = height;
        }
        try { context.drawImage(activeScreen(), 0, 0, canvas.width, canvas.height); } catch (error) { /* frame not ready */ }
      }
    };
    draw();
    // An interval (instead of rAF) keeps repainting when the main tab is in the
    // background, which is exactly when PiP is being watched.
    pipState.timer = window.setInterval(draw, 60);

    const handleExit = () => {
      if (pipState.mode === 'canvas' && pipState.video === video) restoreFromPip();
    };
    video.addEventListener('leavepictureinpicture', handleExit, { once: true });
    video.addEventListener('webkitpresentationmodechanged', () => {
      if (video.webkitPresentationMode === 'inline') handleExit();
    });

    try {
      if (typeof video.requestPictureInPicture === 'function') {
        await video.requestPictureInPicture();
      } else if (typeof video.webkitSetPresentationMode === 'function') {
        video.webkitSetPresentationMode('picture-in-picture');
      } else {
        throw new Error('picture-in-picture indisponível');
      }
    } catch (error) {
      restoreFromPip();
      throw error;
    }
    updatePipButton();
  }

  async function togglePip() {
    if (!pipSupported) return;
    if (pipState.mode) { restoreFromPip(); return; }
    if (!effectiveStream()) return;
    if (document.fullscreenElement || document.webkitFullscreenElement) {
      try { await toggleFullscreen(); } catch (error) { /* ignore */ }
    }
    let started = false;
    try { started = await startDocumentPip(); } catch (error) { started = false; }
    if (!started) {
      try {
        await startCanvasPip();
      } catch (error) {
        console.warn('VibeZ: picture-in-picture indisponível', error);
      }
    }
    updatePipButton();
  }

  pipButton.addEventListener('click', togglePip);
  overlayPip.addEventListener('click', togglePip);

  let overlayTimer = 0;

  function showOverlay() {
    if (!document.fullscreenElement && !document.webkitFullscreenElement) return;
    overlay.hidden = false;
    window.clearTimeout(overlayTimer);
    overlayTimer = window.setTimeout(() => { overlay.hidden = true; }, 3000);
  }

  function syncFullscreenUi() {
    const active = Boolean(document.fullscreenElement || document.webkitFullscreenElement);
    fullscreenLabel.textContent = active ? 'Sair da tela cheia' : 'Tela cheia';
    fullscreenButton.title = active ? 'Sair da tela cheia (F)' : 'Tela cheia (F)';
    overlay.hidden = !active;
    if (active) showOverlay();
  }

  async function toggleFullscreen() {
    const active = document.fullscreenElement || document.webkitFullscreenElement;
    try {
      if (active) {
        if (document.exitFullscreen) await document.exitFullscreen();
        else if (document.webkitExitFullscreen) document.webkitExitFullscreen();
      } else {
        if (pipState.mode) restoreFromPip();
        if (stage.requestFullscreen) await stage.requestFullscreen();
        else if (stage.webkitRequestFullscreen) stage.webkitRequestFullscreen();
      }
    } catch (error) {
      // Fullscreen is a convenience; ignore browsers that refuse it.
    }
  }

  function showWaiting() {
    if (pipState.mode) restoreFromPip();
    // A new share gets a fresh chance to use WebCodecs even if the previous
    // one had to fall back to MJPEG.
    state.h264Blocked = false;
    placeholderTitle.textContent = 'Aguardando alguém compartilhar a tela';
    placeholderText.innerHTML = 'Abra o <strong>VibeZ</strong>, entre em um canal e clique em <strong>Compartilhar tela</strong>.';
    placeholder.hidden = false;
    screenEl.classList.remove('visible');
    h264Canvas.classList.remove('visible');
    pipButton.disabled = true;
    download.hidden = true;
  }

  function effectiveStream() {
    if (state.selection === 0) return state.streams.length ? state.streams[0] : null;
    return state.streams.find((stream) => stream.id === state.selection) || null;
  }

  // The MJPEG path paints into <img>, the H.264 path into <canvas>. PiP and
  // fullscreen operate on whichever one is live.
  function activeScreen() {
    return state.mode === 'h264' ? h264Canvas : screenEl;
  }

  function activeScreenWidth() {
    return state.mode === 'h264' ? (h264.frames > 0 ? h264Canvas.width : 0) : screenEl.naturalWidth;
  }

  function activeScreenHeight() {
    return state.mode === 'h264' ? (h264.frames > 0 ? h264Canvas.height : 0) : screenEl.naturalHeight;
  }

  function base64ToBytes(text) {
    const binary = window.atob(text);
    const bytes = new Uint8Array(binary.length);
    for (let index = 0; index < binary.length; ++index) bytes[index] = binary.charCodeAt(index);
    return bytes;
  }

  function appendChunk(previous, chunk) {
    if (!previous || !previous.length) return chunk;
    if (!chunk || !chunk.length) return previous;
    const merged = new Uint8Array(previous.length + chunk.length);
    merged.set(previous);
    merged.set(chunk, previous.length);
    return merged;
  }

  function drawH264Frame(frame) {
    const context = h264.ctx;
    if (!context) return;
    if (frame.displayWidth && frame.displayHeight &&
        (h264Canvas.width !== frame.displayWidth || h264Canvas.height !== frame.displayHeight)) {
      h264Canvas.width = frame.displayWidth;
      h264Canvas.height = frame.displayHeight;
    }
    try {
      context.drawImage(frame, 0, 0, h264Canvas.width, h264Canvas.height);
      ++h264.frames;
      h264Canvas.classList.add('visible');
      screenEl.classList.remove('visible');
      placeholder.hidden = true;
    } catch (error) {
      // A single failed paint must not kill the decoder.
    }
  }

  function stopMjpeg() {
    if (state.pollTimer) {
      clearTimeout(state.pollTimer);
      state.pollTimer = null;
    }
    screenEl.onerror = null;
    screenEl.removeAttribute('src');
    if (state.objectUrl) {
      URL.revokeObjectURL(state.objectUrl);
      state.objectUrl = null;
    }
    screenEl.classList.remove('visible');
  }

  function stopH264() {
    ++h264.runId;
    if (h264.controller) {
      h264.controller.abort();
      h264.controller = null;
    }
    const decoder = h264.decoder;
    h264.decoder = null;
    if (decoder) {
      try { if (decoder.state !== 'closed') decoder.close(); } catch (error) { /* already closed */ }
    }
    h264.ctx = null;
    h264.frames = 0;
    h264.waitingKeyframe = true;
    h264.sessionId = 0;
    h264Canvas.classList.remove('visible');
  }

  function stopStream() {
    stopMjpeg();
    stopH264();
    state.requested = -1;
    state.mode = 'mjpeg';
  }

  function startMjpeg(requestId) {
    stopMjpeg();
    state.requested = requestId;
    state.mode = 'mjpeg';
    placeholder.hidden = false;
    screenEl.classList.remove('visible');
    h264Canvas.classList.remove('visible');
    screenEl.onerror = () => {
      // Some browsers refuse multipart/x-mixed-replace; fall back to snapshots.
      if (state.requested === requestId && state.mode === 'mjpeg') startPolling(requestId);
    };
    screenEl.src = '/stream.mjpeg?session=' + requestId + '&t=' + Date.now();
  }

  function startStream(requestId) {
    stopStream();
    state.requested = requestId;
    const current = effectiveStream();
    if (current && current.h264 && h264.supported && !state.h264Blocked) {
      startH264(requestId);
      return;
    }
    startMjpeg(requestId);
  }

  function failH264(runId, requestId) {
    if (h264.runId !== runId || state.requested !== requestId) return;
    state.h264Blocked = true;
    stopH264();
    startMjpeg(requestId);
  }

  function startH264(requestId) {
    const current = effectiveStream();
    const target = current ? current.id : requestId;
    state.mode = 'h264';
    const runId = ++h264.runId;
    const controller = new AbortController();
    h264.controller = controller;
    h264.waitingKeyframe = true;
    h264.frames = 0;
    h264.sessionId = 0;
    h264.ctx = null;
    h264Canvas.classList.remove('visible');
    screenEl.classList.remove('visible');
    placeholder.hidden = false;

    (async () => {
      let config = null;
      // The route is available only after the sender produced a keyframe. A
      // static screen still refreshes every 2 s and the server asks for an IDR,
      // so retry long enough to cover one refresh before falling back to MJPEG.
      for (let attempt = 0; attempt < 16; ++attempt) {
        if (h264.runId !== runId || state.requested !== requestId) return;
        const response = await fetch('/api/h264?session=' + target + '&t=' + Date.now(),
                                     { cache: 'no-store', signal: controller.signal });
        if (response.ok) {
          config = await response.json();
          break;
        }
        await new Promise((resolve) => window.setTimeout(resolve, 250));
      }
      if (!config || config.available !== true || !config.codec || !config.description) {
        throw new Error('H.264 indisponível');
      }
      if (h264.runId !== runId || state.requested !== requestId) return;

      h264Canvas.width = config.width || 1280;
      h264Canvas.height = config.height || 720;
      h264.ctx = h264Canvas.getContext('2d', { alpha: false });
      if (!h264.ctx) throw new Error('canvas 2d indisponível');

      const decoder = new VideoDecoder({
        output: (frame) => {
          try { drawH264Frame(frame); } finally { frame.close(); }
        },
        error: () => { failH264(runId, requestId); },
      });
      decoder.configure({
        codec: config.codec,
        description: base64ToBytes(config.description),
        codedWidth: config.width || h264Canvas.width,
        codedHeight: config.height || h264Canvas.height,
        optimizeForLatency: true,
      });
      if (h264.runId !== runId || state.requested !== requestId) {
        try { decoder.close(); } catch (error) { /* ignore */ }
        return;
      }
      h264.decoder = decoder;
      h264.sessionId = config.sessionId;

      const response = await fetch('/stream.h264?session=' + config.sessionId + '&t=' + Date.now(),
                                   { cache: 'no-store', signal: controller.signal });
      if (!response.ok || !response.body) throw new Error('HTTP ' + response.status);
      const reader = response.body.getReader();
      let buffer = new Uint8Array(0);
      while (h264.runId === runId && state.requested === requestId) {
        const { value, done } = await reader.read();
        if (done) break;
        if (value && value.length) buffer = appendChunk(buffer, value);
        if (buffer.length > 32 * 1024 * 1024) throw new Error('fluxo H.264 inválido');
        while (buffer.length >= 13) {
          const view = new DataView(buffer.buffer, buffer.byteOffset, 13);
          const keyframe = (buffer[0] & 1) !== 0;
          const length = view.getUint32(1);
          if (buffer.length < 13 + length) break;
          const timestamp = view.getUint32(5) * 4294967296 + view.getUint32(9);
          const payload = buffer.slice(13, 13 + length);
          buffer = buffer.slice(13 + length);
          if (h264.waitingKeyframe && !keyframe) continue;
          if (keyframe) h264.waitingKeyframe = false;
          decoder.decode(new EncodedVideoChunk({
            type: keyframe ? 'key' : 'delta',
            timestamp,
            data: payload,
          }));
        }
      }

      if (h264.runId === runId && state.requested === requestId && !state.h264Blocked) {
        // The server closes the route when the share ends or a viewer stalls.
        // Reconnect shortly while the page still wants this stream.
        window.setTimeout(() => {
          if (h264.runId === runId && state.requested === requestId && !state.h264Blocked) {
            startStream(requestId);
          }
        }, 1200);
      }
    })().catch((error) => {
      if (h264.runId !== runId || state.requested !== requestId) return;
      console.warn('VibeZ: usando MJPEG porque o H.264 não está disponível', error);
      failH264(runId, requestId);
    });
  }

  function startPolling(requestId) {
    stopMjpeg();
    state.requested = requestId;
    state.mode = 'poll';
    const tick = async () => {
      if (state.mode !== 'poll' || state.requested !== requestId) return;
      try {
        const response = await fetch('/snapshot.jpg?session=' + requestId + '&t=' + Date.now(), { cache: 'no-store' });
        if (response.ok) {
          const blob = await response.blob();
          const url = URL.createObjectURL(blob);
          const previous = state.objectUrl;
          state.objectUrl = url;
          screenEl.src = url;
          if (previous) setTimeout(() => URL.revokeObjectURL(previous), 2000);
        }
      } catch (error) {
        // The timer below keeps retrying while the server is unreachable.
      }
      if (state.mode === 'poll' && state.requested === requestId) {
        state.pollTimer = setTimeout(tick, 200);
      }
    };
    state.pollTimer = setTimeout(tick, 0);
  }

  function updatePicker() {
    const signature = state.streams.map((stream) => stream.id + ':' + stream.name + ':' + stream.channel).join('|');
    if (signature !== state.pickerSignature) {
      state.pickerSignature = signature;
      const options = [new Option('Automático (mais recente)', '0')];
      for (const stream of state.streams) {
        options.push(new Option(stream.name + ' · ' + stream.channel, String(stream.id)));
      }
      picker.replaceChildren(...options);
    }
    picker.value = String(state.selection);
  }

  async function refreshStreams() {
    try {
      const response = await fetch('/api/streams', { cache: 'no-store' });
      if (!response.ok) throw new Error('HTTP ' + response.status);
      const data = await response.json();
      state.streams = Array.isArray(data.streams) ? data.streams : [];
      if (state.selection !== 0 && !state.streams.some((stream) => stream.id === state.selection)) {
        state.selection = 0; // The selected participant stopped sharing.
      }
      updatePicker();
      const current = effectiveStream();
      if (!current) {
        stopAudio();
        audio.selection = null;
        setStatus('aguardando transmissão', 'idle');
        meta.textContent = 'Nenhum compartilhamento ativo';
        const chips = [];
        if (data.viewers) chips.push({ label: data.viewers + ' espectador(es)' });
        if (data.listeners) chips.push({ label: data.listeners + ' ouvindo' });
        setBadges(chips);
        pipButton.disabled = true;
        download.hidden = true;
        if (state.requested !== -1) stopStream();
        showWaiting();
        return;
      }
      if (state.requested !== state.selection) startStream(state.selection);
      else if (state.mode === 'h264' && state.selection === 0 && h264.sessionId && current.id !== h264.sessionId) {
        // Auto-follow switched sharers; the H.264 stream is bound to a session.
        startStream(0);
      }
      if (audio.on && audio.selection !== state.selection) startAudio();
      const live = current.fps > 0.3;
      setStatus(live ? 'ao vivo' : 'conectando…', live ? 'live' : 'idle');
      const chips = [{ label: current.audio ? 'som' : 'sem som', tone: current.audio ? 'on' : 'off' }];
      if (data.viewers) chips.push({ label: data.viewers + ' espectador(es)' });
      if (data.listeners) chips.push({ label: data.listeners + ' ouvindo' });
      setBadges(chips);
      meta.textContent = (current.name || 'Convidado') + ' · ' + current.channel + ' · ' +
        current.width + '×' + current.height;
      download.href = '/snapshot.jpg?session=' + (current.id || state.selection) + '&t=' + Date.now();
      download.hidden = false;
      pipButton.disabled = false;
    } catch (error) {
      // Never swallow this silently: a malformed payload (invalid JSON) looks
      // exactly like an offline server on screen, and an empty console makes it
      // impossible to tell them apart.
      console.error('VibeZ: falha ao atualizar as transmissões', error);
      setStatus('servidor fora do ar', 'off');
      meta.textContent = 'Sem conexão com o servidor';
      setBadges([]);
    }
  }

  picker.addEventListener('change', () => {
    state.selection = Number(picker.value) || 0;
    startStream(state.selection);
    if (audio.on) startAudio();
    refreshStreams();
  });

  fullscreenButton.addEventListener('click', toggleFullscreen);
  overlayExit.addEventListener('click', toggleFullscreen);

  for (const eventName of ['fullscreenchange', 'webkitfullscreenchange']) {
    document.addEventListener(eventName, syncFullscreenUi);
  }
  stage.addEventListener('mousemove', showOverlay);
  stage.addEventListener('touchstart', showOverlay, { passive: true });
  overlay.addEventListener('mouseenter', () => window.clearTimeout(overlayTimer));
  overlay.addEventListener('mouseleave', showOverlay);
  stage.addEventListener('dblclick', (event) => {
    if (event.target && event.target.closest && event.target.closest('button, a, input, select')) return;
    toggleFullscreen();
  });

  if (!document.fullscreenEnabled && !stage.webkitRequestFullscreen) fullscreenButton.hidden = true;

  reloadButton.addEventListener('click', () => {
    state.requested = -1;
    refreshStreams();
    startStream(state.selection);
    if (audio.on) startAudio();
  });

  document.addEventListener('keydown', (event) => {
    if (event.defaultPrevented || event.ctrlKey || event.metaKey || event.altKey) return;
    const target = event.target;
    const control = target && target.closest ? target.closest('input, select, textarea, button, a') : null;
    if (control || (target && target.isContentEditable)) return;
    switch (event.key.toLowerCase()) {
      case 'f': event.preventDefault(); toggleFullscreen(); break;
      case 'm': event.preventDefault(); soundButton.click(); break;
      case 'p': event.preventDefault(); togglePip(); break;
      case 'r': event.preventDefault(); reloadButton.click(); break;
      default: break;
    }
  });

  document.addEventListener('visibilitychange', () => {
    if (document.hidden) return;
    // Mobile browsers pause long-lived image streams in the background.
    state.requested = -1;
    refreshStreams();
    startStream(state.selection);
    if (audio.on) startAudio();
  });

  // A decoded frame is enough to hide the waiting overlay, both for MJPEG, the
  // snapshot fallback and the WebCodecs canvas.
  setInterval(() => {
    if (activeScreenWidth() > 0) {
      activeScreen().classList.add('visible');
      placeholder.hidden = true;
    }
  }, 300);

  refreshStreams();
  setInterval(refreshStreams, 2000);
})();
</script>
</body>
</html>
)HTML";

} // namespace vibez::server
