// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace ps5lm {

inline constexpr char kWebDashboardHtml[] = R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>PS5LM Strata</title>
<style>
  :root {
    --bg0: #05070f;
    --bg1: #0b1122;
    --panel0: #171f33;
    --panel1: #0e1424;
    --ink: #e9eefc;
    --muted: rgba(233,238,252,.62);
    --faint: rgba(233,238,252,.38);
    --line: rgba(233,238,252,.10);
    --brand: #38d9a9;
    --cyan: #4fe0ff;
    --lime: #b8f26b;
    --gold: #ffd166;
    --amber: #ffc24a;
    --indigo: #8288f0;
    --rose: #ff6f9c;
    --heat: #ff8a5c;
    --purple: #b48cff;
    --r: 20px;
  }
  * { box-sizing: border-box; }
  html, body {
    margin: 0;
    min-height: 100%;
    color: var(--ink);
    font-family: Inter, -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Helvetica, Arial, sans-serif;
    background:
      radial-gradient(rgba(56,217,169,.11) 1px, transparent 1px) 0 0 / 28px 28px,
      linear-gradient(180deg, var(--bg1), var(--bg0));
    -webkit-font-smoothing: antialiased;
  }
  .mono { font-family: ui-monospace, SFMono-Regular, "DejaVu Sans Mono", Menlo, Consolas, monospace; font-variant-numeric: tabular-nums; }
  .wrap { max-width: 1440px; margin: 0 auto; padding: 18px 20px 36px; }
  header {
    display: flex; flex-wrap: wrap; align-items: center; gap: 12px 18px;
    margin-bottom: 18px;
  }
  .brand { display: flex; align-items: center; gap: 12px; margin-right: auto; min-width: 0; }
  .brand h1 { margin: 0; font-size: 28px; font-weight: 600; letter-spacing: -.02em; white-space: nowrap; }
  .brand h1 span { color: var(--brand); }
  .brand .ver { font-size: 13px; color: var(--muted); white-space: nowrap; padding-top: 4px; }
  .brand-sep { width: 1px; height: 28px; background: rgba(233,238,252,.16); flex: 0 0 auto; }
  .port-stack {
    display: flex; flex-direction: column; align-items: flex-start; gap: 1px;
    background: transparent; border: 1px solid transparent; border-radius: 10px;
    padding: 3px 9px; margin: 0; cursor: pointer; text-align: left;
    font: inherit; font-size: 12px; line-height: 1.25; color: var(--muted);
    transition: border-color .15s, background .15s, color .15s;
  }
  .port-stack:hover { border-color: rgba(56,217,169,.42); background: rgba(56,217,169,.08); color: var(--ink); }
  .port-stack.shown { border-color: rgba(56,217,169,.55); background: rgba(56,217,169,.12); color: var(--brand); }
  .port-stack .sub2 { color: inherit; font-size: 12px; }
  .tabs { display: flex; align-items: center; gap: 4px; flex-wrap: wrap; }
  .tab {
    background: transparent; border: 0; color: var(--muted); font: inherit; font-size: 14px; font-weight: 500;
    padding: 8px 12px; border-radius: 10px; cursor: pointer; position: relative; transition: color .15s, background .15s;
  }
  .tab:hover { color: var(--ink); background: rgba(233,238,252,.06); }
  .tab.active { color: var(--ink); font-weight: 600; }
  .tab.active::after {
    content: ""; position: absolute; left: 10px; right: 10px; bottom: 2px; height: 2.5px; border-radius: 2px; background: var(--cyan);
  }
  .hdr-actions { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; }
  .pill, .btn {
    display: inline-flex; align-items: center; gap: 8px; height: 34px; padding: 0 13px; border-radius: 999px;
    border: 1px solid var(--line); background: rgba(23,31,51,.85); color: var(--ink);
    font: inherit; font-size: 12px; font-weight: 600; letter-spacing: .08em; text-transform: uppercase;
    text-decoration: none; cursor: pointer; transition: border-color .15s, background .15s, transform .08s;
  }
  .btn:hover { border-color: rgba(79,224,255,.55); background: rgba(23,31,51,1); }
  .btn:active { transform: translateY(1px); }
  .btn.normal { letter-spacing: 0; text-transform: none; font-size: 13px; font-weight: 500; }
  .btn.brand { border-color: rgba(56,217,169,.45); color: var(--brand); }
  .btn.cyan { border-color: rgba(79,224,255,.45); color: var(--cyan); }
  .btn.lime { border-color: rgba(184,242,107,.45); color: var(--lime); }
  .btn.amber { border-color: rgba(255,194,74,.45); color: var(--amber); }
  .btn.rose { border-color: rgba(255,111,156,.45); color: var(--rose); }
  .btn.sleeping { border-color: rgba(130,136,240,.6); color: #bfc3ff; background: rgba(130,136,240,.14); }
  .btn.headless { border-color: rgba(56,217,169,.6); color: var(--brand); background: rgba(56,217,169,.14); }
  .dot { width: 9px; height: 9px; border-radius: 50%; background: var(--amber); box-shadow: 0 0 10px currentColor; }
  .status-pill .dot.ready { background: var(--lime); color: var(--lime); }
  .status-pill .dot.generating { background: var(--cyan); color: var(--cyan); animation: pulse 1.1s ease-in-out infinite; }
  .status-pill .dot.loading { background: var(--amber); color: var(--amber); animation: pulse 1.1s ease-in-out infinite; }
  .status-pill .dot.failed { background: var(--rose); color: var(--rose); }
  .status-pill .dot.no_model { background: var(--amber); color: var(--amber); }
  @keyframes pulse { 0%,100% { opacity: 1; } 50% { opacity: .45; } }
  @keyframes updatePulse {
    0%,100% { box-shadow: 0 0 0 1px rgba(56,217,169,.5), 0 0 14px rgba(56,217,169,.22); }
    50% { box-shadow: 0 0 0 2px rgba(56,217,169,.95), 0 0 26px rgba(56,217,169,.45); }
  }
  .tab.has-update {
    color: var(--brand) !important;
    font-weight: 600;
    background: rgba(56,217,169,.12);
    animation: updatePulse 1.8s ease-in-out infinite;
    padding-right: 24px;
  }
  .tab.has-update::before {
    content: ""; position: absolute; right: 9px; top: 50%; width: 7px; height: 7px; margin-top: -3.5px;
    border-radius: 50%; background: var(--brand); box-shadow: 0 0 10px var(--brand);
    animation: pulse 1.2s ease-in-out infinite;
  }
  .panel.has-update {
    border-color: rgba(56,217,169,.75);
    animation: updatePulse 2s ease-in-out infinite;
  }
  .btn.update-ready {
    border-color: var(--brand); background: rgba(56,217,169,.20); color: #eafff8; font-weight: 600;
    animation: updatePulse 1.8s ease-in-out infinite;
  }
  .bench-table-wrap { overflow-x: auto; margin-top: 10px; }
  table.bench-tbl { width: 100%; border-collapse: collapse; font-size: 12px; }
  table.bench-tbl th {
    text-align: left; font-size: 10px; font-weight: 700; letter-spacing: .12em; text-transform: uppercase;
    color: var(--muted); padding: 8px 10px; border-bottom: 1px solid var(--line); white-space: nowrap;
  }
  table.bench-tbl th.num, table.bench-tbl td.num { text-align: right; }
  table.bench-tbl td { padding: 9px 10px; border-bottom: 1px solid rgba(233,238,252,.06); white-space: nowrap; }
  table.bench-tbl tr.fail td { color: var(--rose); }
  table.bench-tbl tr.hl { background: rgba(56,217,169,.07); }
  .tier-pills { display: flex; flex-wrap: wrap; gap: 6px; margin-top: 10px; }
  .tier-pill {
    font-size: 11px; padding: 3px 9px; border-radius: 999px;
    background: rgba(56,217,169,.09); border: 1px solid rgba(56,217,169,.28); color: var(--ink);
  }
  .tier-pill.strata { border-color: rgba(79,224,255,.35); background: rgba(79,224,255,.09); }

  .toast {
    position: fixed; right: 20px; bottom: 20px; z-index: 50; max-width: 380px;
    padding: 12px 16px; border-radius: 14px; font-size: 13px;
    background: rgba(14,20,36,.96); border: 1px solid rgba(56,217,169,.5); color: var(--ink);
    box-shadow: 0 14px 36px rgba(0,0,0,.55); opacity: 0; pointer-events: none; transform: translateY(10px);
    transition: opacity .2s, transform .2s;
  }
  .toast.show { opacity: 1; transform: translateY(0); }
  .toast.err { border-color: rgba(255,111,156,.65); }

  .view { display: none; }
  .view.active { display: block; }

  .grid {
    display: grid;
    grid-template-columns: repeat(12, minmax(0, 1fr));
    gap: 16px;
  }
  .panel {
    background: linear-gradient(180deg, var(--panel0), var(--panel1));
    border: 1px solid rgba(233,238,252,.08);
    border-radius: var(--r);
    padding: 18px 20px;
    box-shadow: 0 10px 30px rgba(0,0,0,.28), inset 0 1px 0 rgba(255,255,255,.04);
    min-width: 0;
  }
  .span-6 { grid-column: span 6; }
  .span-3 { grid-column: span 3; }
  .span-12 { grid-column: span 12; }
  .row-2 { grid-row: span 2; }
  .panel-hdr {
    display: flex; align-items: center; justify-content: space-between; gap: 8px;
    margin-bottom: 10px;
  }
  .lbl {
    font-size: 11px; font-weight: 700; letter-spacing: .16em; text-transform: uppercase;
  }
  .c-brand { color: var(--brand); } .c-cyan { color: var(--cyan); } .c-lime { color: var(--lime); }
  .c-gold { color: var(--gold); } .c-amber { color: var(--amber); } .c-indigo { color: var(--indigo); }
  .c-rose { color: var(--rose); } .c-heat { color: var(--heat); } .c-muted { color: var(--muted); } .c-faint { color: var(--faint); }

  .speed-top { display: flex; align-items: baseline; justify-content: space-between; gap: 12px; margin-bottom: 8px; }
  .big-val { font-size: 40px; font-weight: 600; line-height: 1; letter-spacing: -.03em; }
  .big-sm { font-size: 32px; font-weight: 600; line-height: 1; letter-spacing: -.02em; }
  .unit { font-size: 13px; color: var(--muted); margin-left: 5px; }
  .subline { font-size: 13px; color: var(--muted); }
  .faintline { font-size: 12px; color: var(--faint); margin-top: 2px; }
  .spark { width: 100%; height: 116px; display: block; margin: 10px 0 12px; }
  .spark.sm { height: 74px; margin: 8px 0 10px; }
  .spark.md { height: 84px; margin: 8px 0 10px; }
  .stats-row {
    display: flex; flex-wrap: wrap; align-items: center; justify-content: space-between; gap: 8px 16px;
    padding-top: 10px; border-top: 1px solid var(--line); font-size: 13px;
  }
  .stat-item { display: inline-flex; align-items: baseline; gap: 6px; }
  .stat-item .k { font-size: 11px; letter-spacing: .12em; color: var(--muted); text-transform: uppercase; font-weight: 600; }
  .split2 { display: grid; grid-template-columns: 1fr 1fr; gap: 10px; }

  .bar-track {
    height: 10px; border-radius: 999px; background: rgba(233,238,252,.07); overflow: hidden; margin: 8px 0;
  }
  .bar-track.lg { height: 18px; border-radius: 9px; display: flex; gap: 3px; background: rgba(233,238,252,.05); padding: 0; }
  .bar-fill { height: 100%; border-radius: 999px; transition: width .35s ease; }
  .bar-seg { height: 100%; border-radius: 6px; transition: width .35s ease; min-width: 0; }
  .legend { display: flex; flex-wrap: wrap; gap: 8px 18px; font-size: 12px; margin-top: 10px; }
  .legend span { display: inline-flex; align-items: center; gap: 6px; color: rgba(233,238,252,.86); }
  .legend b { font-weight: 500; color: var(--muted); }
  .swatch { width: 9px; height: 9px; border-radius: 50%; display: inline-block; }

  .kv-list { display: flex; flex-direction: column; gap: 8px; margin-top: 10px; }
  .kv { display: flex; justify-content: space-between; align-items: baseline; gap: 8px; font-size: 13px; }
  .kv .k { font-size: 11px; letter-spacing: .12em; color: var(--muted); text-transform: uppercase; font-weight: 600; }
  .drive-row { margin-top: 8px; }
  .drive-row .hdr { display: flex; justify-content: space-between; font-size: 12px; }
  .sensor-pills { display: flex; flex-wrap: wrap; gap: 5px; margin-top: 8px; }
  .sensor-pill {
    font-size: 11px; padding: 2px 7px; border-radius: 999px;
    background: rgba(255,138,92,.10); border: 1px solid rgba(255,138,92,.24); color: rgba(233,238,252,.82);
  }
  .args-box {
    margin-top: 10px; padding: 10px 12px; border-radius: 12px; background: rgba(5,7,15,.55);
    border: 1px solid var(--line); font-size: 12px; color: var(--muted); max-height: 150px; overflow: auto;
    white-space: pre-wrap; word-break: break-all; display: none;
  }
  .args-box.open { display: block; }

  /* Models */
  .group-hdr {
    font-size: 11px; font-weight: 700; letter-spacing: .15em; text-transform: uppercase;
    padding: 12px 2px 6px; border-bottom: 1px solid var(--line); margin-bottom: 8px;
  }
  .model-row {
    display: flex; flex-wrap: wrap; align-items: center; justify-content: space-between; gap: 10px 16px;
    padding: 12px 14px; border-radius: 14px; background: rgba(233,238,252,.03); border: 1px solid rgba(233,238,252,.06);
    margin-bottom: 8px;
  }
  .model-row.current { border-color: rgba(79,224,255,.55); background: rgba(79,224,255,.07); }
  .model-row.toobig { opacity: .55; }
  .model-info { min-width: 220px; flex: 1; }
  .model-title { font-size: 15px; font-weight: 600; word-break: break-word; }
  .model-sub { font-size: 12px; color: var(--muted); margin-top: 2px; }
  .model-right { display: flex; align-items: center; gap: 12px; }
  .badge {
    font-size: 11px; font-weight: 700; letter-spacing: .1em; text-transform: uppercase;
    padding: 4px 9px; border-radius: 999px; border: 1px solid transparent;
  }
  .badge.loaded { color: var(--cyan); border-color: rgba(79,224,255,.45); background: rgba(79,224,255,.10); }
  .badge.fit { color: var(--lime); border-color: rgba(184,242,107,.45); background: rgba(184,242,107,.08); }
  .badge.big { color: var(--rose); border-color: rgba(255,111,156,.4); background: rgba(255,111,156,.08); }

  /* Settings */
  .set-grid { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 16px; }
  .set-row {
    display: flex; align-items: center; justify-content: space-between; gap: 14px;
    padding: 12px 0; border-bottom: 1px solid rgba(233,238,252,.07);
  }
  .set-row:last-child { border-bottom: 0; padding-bottom: 2px; }
  .set-row .label { font-size: 14px; font-weight: 500; }
  .set-row .desc { font-size: 12px; color: var(--muted); margin-top: 2px; }
  select, input[type="number"] {
    background: rgba(5,7,15,.65); color: var(--ink); border: 1px solid rgba(233,238,252,.18);
    border-radius: 10px; padding: 7px 10px; font: inherit; font-size: 13px; max-width: 240px;
  }
  .switch {
    position: relative; width: 46px; height: 26px; flex: 0 0 auto; cursor: pointer;
    appearance: none; -webkit-appearance: none; outline: none;
    background: #2a3550; border: 1px solid rgba(233,238,252,.25); border-radius: 999px; transition: background .15s, border-color .15s;
  }
  .switch::after {
    content: ""; position: absolute; top: 3px; left: 3px; width: 18px; height: 18px; border-radius: 50%;
    background: var(--ink); transition: transform .15s, background .15s;
  }
  .switch:checked { background: var(--cyan); border-color: var(--cyan); }
  .switch:checked::after { transform: translateX(20px); background: var(--panel1); }
  .btn-bar { display: flex; flex-wrap: wrap; gap: 8px; margin-top: 10px; }

  /* Logs */
  .log-toolbar { display: flex; flex-wrap: wrap; align-items: center; gap: 8px 12px; margin-bottom: 10px; }
  .log-view {
    background: rgba(5,7,15,.72); border: 1px solid var(--line); border-radius: 14px;
    padding: 12px 14px; height: 66vh; overflow: auto; font-size: 12px; line-height: 1.48;
  }
  .log-line { white-space: pre-wrap; word-break: break-word; color: var(--muted); }
  .log-line.app { color: var(--ink); }
  .log-line.warn { color: var(--amber); }
  .log-line.err { color: var(--rose); }

  footer { margin-top: 16px; font-size: 12px; color: var(--faint); display: flex; justify-content: space-between; flex-wrap: wrap; gap: 8px; }

  @media (max-width: 1080px) {
    .span-6 { grid-column: span 12; }
    .span-3 { grid-column: span 6; }
    .row-2 { grid-row: span 1; }
    .set-grid { grid-template-columns: 1fr; }
  }
  @media (max-width: 640px) {
    .wrap { padding: 12px 12px 28px; }
    .span-3, .span-6 { grid-column: span 12; }
    .brand h1 { font-size: 22px; }
    .big-val { font-size: 32px; }
    .log-view { height: 60vh; }
  }
</style>
</head>
<body>
<div class="wrap">
  <header>
    <div class="brand">
      <h1>PS5LM <span>Strata</span></h1>
      <span class="ver mono" id="hdrVer">v&mdash;</span>
      <span class="brand-sep" aria-hidden="true"></span>
      <button type="button" class="port-stack mono" id="btnIpToggle" title="Click to show or hide PS5 IP address">
        <span id="hdrApi">API :8081</span>
        <span class="sub2" id="hdrWeb">Web :8082 &middot; IP</span>
      </button>
    </div>
    <nav class="tabs" aria-label="Views">
      <button class="tab active" data-tab="dash">Dashboard</button>
      <button class="tab" data-tab="models">Models</button>
      <button class="tab" data-tab="bench" id="tabBench">Benchmarks</button>
      <button class="tab" data-tab="settings" id="tabSettings">Settings</button>
      <button class="tab" data-tab="logs">Logs</button>
    </nav>
    <div class="hdr-actions">
      <button class="btn" id="btnScreen" title="Toggle TV Screen Sleep">TV: &mdash;</button>
      <a class="btn cyan" id="btnChat" href="http://localhost:8081/" target="_blank" rel="noopener">Open Chat &#8599;</a>
      <span class="pill status-pill"><span class="dot loading" id="stateDot"></span><span id="stateWord">CONNECTING</span></span>
    </div>
  </header>

  <!-- DASHBOARD -->
  <section class="view active" id="view-dash">
    <div class="grid">
      <article class="panel span-6 row-2">
        <div class="panel-hdr">
          <span class="lbl c-cyan">Generation</span>
          <span class="subline" id="genSub">Waiting&hellip;</span>
        </div>
        <div class="speed-top">
          <div><span class="big-val mono" id="genNow">&mdash;</span><span class="unit">tok/s</span></div>
          <div class="subline mono" id="genReq">0 replies</div>
        </div>
        <div id="loadBox" style="display:none;margin:18px 0;">
          <div class="subline" id="loadLabel">Loading model onto GPU&hellip;</div>
          <div class="bar-track" style="height:12px;"><div class="bar-fill" id="loadBar" style="width:0%;background:var(--cyan);"></div></div>
        </div>
        <svg class="spark" id="spkGen" viewBox="0 0 600 120" preserveAspectRatio="none"></svg>
        <div class="stats-row mono">
          <span class="stat-item"><span class="k">Min</span><span id="genMin">&mdash;</span></span>
          <span class="stat-item"><span class="k">Avg</span><span id="genAvg">&mdash;</span></span>
          <span class="stat-item"><span class="k">Max</span><span id="genMax">&mdash;</span></span>
          <span class="stat-item"><span class="k">Prompt</span><span id="promptTps">&mdash;</span><span class="c-faint" style="font-size:11px;">tok/s</span></span>
        </div>
      </article>

      <article class="panel span-3 row-2">
        <div class="panel-hdr"><span class="lbl c-cyan">Usage</span><span class="faintline mono" id="heapLine">heap &mdash;</span></div>
        <div class="split2">
          <div>
            <div class="lbl c-cyan" style="font-size:10px;margin-bottom:4px;">GPU</div>
            <div><span class="big-sm mono" id="gpuNow">&mdash;</span><span class="unit">%</span></div>
          </div>
          <div>
            <div class="lbl c-lime" style="font-size:10px;margin-bottom:4px;">CPU</div>
            <div><span class="big-sm mono" id="cpuNow">&mdash;</span><span class="unit">%</span></div>
          </div>
        </div>
        <svg class="spark md" id="spkUsage" viewBox="0 0 300 90" preserveAspectRatio="none"></svg>
        <div class="stats-row mono">
          <span class="lbl c-muted" style="font-size:10px;">Clock</span>
          <span id="cpuClock">&mdash;</span>
        </div>
      </article>

      <article class="panel span-3 row-2">
        <div class="panel-hdr"><span class="lbl c-gold">Power</span><span class="faintline mono" id="jPerTok">&mdash;</span></div>
        <div><span class="big-sm mono" id="pwrNow">&mdash;</span><span class="unit">W, SoC</span></div>
        <div class="faintline" id="pwrSub">CPU, GPU &amp; memory together</div>
        <svg class="spark sm" id="spkPwr" viewBox="0 0 300 80" preserveAspectRatio="none"></svg>
        <div class="stats-row mono">
          <span class="lbl c-muted" style="font-size:10px;">This session</span>
          <span id="energyWh">&mdash;</span>
        </div>
      </article>

      <article class="panel span-6">
        <div class="panel-hdr">
          <span class="lbl c-amber">Memory</span>
          <span class="mono" style="font-size:13px;"><span class="c-amber" id="memPct">&mdash;</span> &middot; <span id="memUsed">&mdash;</span> <span class="c-muted" id="memTotal">of &mdash; GiB</span></span>
        </div>
        <div class="bar-track lg">
          <div class="bar-seg" id="segModel" style="background:var(--amber);width:0%"></div>
          <div class="bar-seg" id="segKv" style="background:#ffe2a0;width:0%"></div>
          <div class="bar-seg" id="segOther" style="background:var(--purple);width:0%"></div>
          <div class="bar-seg" id="segFree" style="background:rgba(233,238,252,.14);width:0%"></div>
        </div>
        <div class="legend mono">
          <span><i class="swatch" style="background:var(--amber)"></i>Model <b id="legModel">0.0</b></span>
          <span><i class="swatch" style="background:#ffe2a0"></i>KV <b id="legKv">0.0</b></span>
          <span><i class="swatch" style="background:var(--purple)"></i>Other <b id="legOther">0.0</b></span>
          <span><i class="swatch" style="background:rgba(233,238,252,.45)"></i>Free <b id="legFree">0.0</b></span>
        </div>
      </article>

      <article class="panel span-3">
        <div class="panel-hdr"><span class="lbl c-indigo">Context</span><span class="mono subline" id="uptime">00:00:00</span></div>
        <div><span class="big-sm mono" id="ctxUsed">&mdash;</span><span class="unit" id="ctxCap">of &mdash;</span></div>
        <div class="bar-track"><div class="bar-fill" id="ctxBar" style="background:var(--brand);width:0%"></div></div>
        <div class="faintline mono" id="tokTotals">0 out &middot; 0 in &middot; 0 replies</div>
      </article>

      <article class="panel span-3">
        <div class="panel-hdr"><span class="lbl c-rose">Storage</span><span class="faintline mono" id="scratchTxt">scratch &mdash;</span></div>
        <div id="storageList"></div>
      </article>

      <article class="panel span-3">
        <div class="panel-hdr"><span class="lbl c-heat">Thermals</span><span class="faintline mono" id="fanTxt">fan &mdash;</span></div>
        <div><span class="big-sm mono" id="socTemp">&mdash;</span><span class="unit">&deg;C, SoC</span></div>
        <div class="faintline" id="cpuTempSub">CPU &mdash;</div>
        <svg class="spark sm" id="spkTemp" viewBox="0 0 300 80" preserveAspectRatio="none"></svg>
        <div class="stats-row mono">
          <span class="lbl c-muted" style="font-size:10px;">Hottest</span>
          <span id="hotTemp">&mdash;</span>
        </div>
        <div class="sensor-pills mono" id="sensorPills"></div>
      </article>

      <article class="panel span-3">
        <div class="panel-hdr"><span class="lbl c-lime">Model</span><span class="badge fit" id="strataBadge" style="display:none;">STRATA</span></div>
        <div style="font-size:18px;font-weight:600;line-height:1.25;" id="modelTitle">No model loaded</div>
        <div class="faintline mono" id="modelSub" style="word-break:break-word;">&mdash;</div>
        <div class="kv-list mono">
          <div class="kv"><span class="k">Size</span><span id="mSize">&mdash;</span></div>
          <div class="kv"><span class="k">Context</span><span id="mCtx">&mdash;</span></div>
          <div class="kv"><span class="k" id="mExpLbl">Arch</span><span id="mExpVal">&mdash;</span></div>
          <div class="kv" id="mHitsRow" style="display:none;"><span class="k">Hits / Miss</span><span id="mHitsVal">&mdash;</span></div>
        </div>
        <div class="btn-bar">
          <button class="btn normal lime" id="btnGoModels">Library</button>
          <button class="btn normal" id="btnToggleArgs">Args</button>
          <button class="btn normal rose" id="btnUnload" style="display:none;">Unload</button>
        </div>
        <pre class="args-box mono" id="argsBox"></pre>
      </article>
    </div>
  </section>

  <!-- MODELS -->
  <section class="view" id="view-models">
    <div class="panel">
      <div class="panel-hdr">
        <div>
          <div class="lbl c-lime">Model Library</div>
          <div class="subline" style="margin-top:4px;">Plans match the free GDDR6 memory available right now. Switching models restarts the title cleanly.</div>
        </div>
        <button class="btn normal" id="btnRescan">Rescan</button>
      </div>
      <div id="modelsList"></div>
    </div>
  </section>

  <!-- BENCHMARKS -->
  <section class="view" id="view-bench">
    <div class="grid">
      <article class="panel span-12">
        <div class="panel-hdr">
          <div>
            <div class="lbl c-brand">In-App Model Benchmark</div>
            <div class="subline" style="margin-top:4px;">Runs deterministic loopback <code>/completion</code> probes (16-tok warmup + 128-tok timed decode) across fitting context sizes. Results save to <code>benchmarks.json</code> and <code>/data/ps5-drive/benchmarks.txt</code>.</div>
          </div>
          <span class="badge fit" id="benchStateBadge">IDLE</span>
        </div>
        <div id="benchControls" style="display:flex;flex-wrap:wrap;gap:12px 16px;align-items:flex-end;margin-top:8px;">
          <label style="display:flex;flex-direction:column;gap:4px;font-size:12px;color:var(--muted);min-width:260px;flex:1;">
            <span>Model</span>
            <select id="benchModelSel" style="max-width:none;width:100%;"></select>
          </label>
          <label style="display:flex;flex-direction:column;gap:4px;font-size:12px;color:var(--muted);min-width:240px;">
            <span>Context Scope</span>
            <select id="benchScopeSel" style="max-width:none;width:100%;"></select>
          </label>
          <div style="display:flex;gap:8px;align-items:center;">
            <button class="btn normal brand" id="btnBenchStart">Start Benchmark</button>
            <button class="btn normal rose" id="btnBenchCancel" style="display:none;">Cancel</button>
          </div>
        </div>
        <div class="tier-pills mono" id="benchTierPills"></div>
        <div id="benchProgressBox" style="display:none;margin-top:14px;padding:12px 14px;border-radius:14px;background:rgba(5,7,15,.48);border:1px solid rgba(56,217,169,.32);">
          <div style="display:flex;justify-content:space-between;align-items:baseline;gap:12px;flex-wrap:wrap;">
            <strong id="benchProgTitle" style="font-size:14px;">Benchmark running</strong>
            <span class="mono subline" id="benchProgMeta">&mdash;</span>
          </div>
          <div class="subline" id="benchProgStatus" style="margin-top:4px;color:var(--cyan);">&mdash;</div>
          <div class="bar-track" style="height:10px;margin-top:8px;"><div class="bar-fill" id="benchProgBar" style="width:0%;background:var(--brand);"></div></div>
        </div>
      </article>

      <article class="panel span-12">
        <div class="panel-hdr" style="flex-wrap:wrap;gap:10px;">
          <div>
            <div class="lbl c-cyan">Saved Results</div>
            <div class="faintline" id="benchCountLine">0 runs saved</div>
          </div>
          <div style="display:flex;flex-wrap:wrap;gap:8px;align-items:center;">
            <select id="benchFilterSel" style="max-width:240px;">
              <option value="">All models</option>
            </select>
            <button class="btn normal" id="btnBenchCopyMd">Copy Markdown</button>
            <button class="btn normal" id="btnBenchDlJson">Download JSON</button>
            <button class="btn normal rose" id="btnBenchClear">Clear History</button>
          </div>
        </div>
        <div class="bench-table-wrap">
          <table class="bench-tbl mono">
            <thead>
              <tr>
                <th>Model</th>
                <th>Ctx / KV</th>
                <th class="num">Prompt</th>
                <th class="num">Prefill</th>
                <th class="num">Decode</th>
                <th class="num">TTFT</th>
                <th class="num">Power / J/tok</th>
                <th class="num">Temp</th>
                <th>Strata / MTP</th>
                <th>Time</th>
              </tr>
            </thead>
            <tbody id="benchTbody">
              <tr><td colspan="10" style="color:var(--faint);text-align:center;padding:24px;">No saved benchmark runs yet.</td></tr>
            </tbody>
          </table>
        </div>
      </article>
    </div>
  </section>

  <!-- SETTINGS -->
  <section class="view" id="view-settings">
    <div class="set-grid">
      <article class="panel" id="updCard">
        <div class="panel-hdr">
          <span class="lbl c-brand">Version &amp; Updates</span>
          <span class="badge fit" id="updBadge" style="display:none;">UPDATE AVAILABLE</span>
        </div>
        <div class="set-row">
          <div>
            <div class="label">Installed version</div>
            <div class="desc mono" id="updCur">v&mdash;</div>
          </div>
          <div class="mono" style="font-size:13px;" id="updLatest">&mdash;</div>
        </div>
        <div class="set-row">
          <div style="flex:1;min-width:0;">
            <div class="label">Status</div>
            <div class="desc" id="updStatus">Checks /data/ps5-drive and GitHub Releases automatically.</div>
            <div class="bar-track" id="updBarTrack" style="display:none;margin-top:8px;">
              <div class="bar-fill" id="updBar" style="width:0%;background:var(--brand);"></div>
            </div>
          </div>
        </div>
        <div class="btn-bar">
          <button class="btn normal cyan" id="btnCheckUpd">Check for Updates</button>
          <button class="btn normal" id="btnInstallUpd" disabled>Up to date</button>
        </div>
      </article>

      <article class="panel">
        <div class="panel-hdr"><span class="lbl c-brand">Display &amp; Headless</span></div>
        <div class="set-row">
          <div>
            <div class="label">TV Screen Sleep</div>
            <div class="desc">Stops 60 Hz OpenGL/RADV redraws immediately. DualSense Options or any button wakes it.</div>
          </div>
          <button class="btn normal" id="setSleepBtn">Sleep TV</button>
        </div>
        <div class="set-row">
          <div>
            <div class="label">Auto-sleep while generating</div>
            <div class="desc">Blanks the TV automatically during inference and wakes 3 s after it finishes.</div>
          </div>
          <input type="checkbox" class="switch" id="setAutoSleep">
        </div>
        <div class="set-row">
          <div>
            <div class="label">Headless Boot (+~420 MiB GDDR6)</div>
            <div class="desc">Skips TV OpenGL UI on launch to expand the Strata MoE cache. Restarts app. DualSense Options or <code>wake-tv</code> restores TV.</div>
          </div>
          <input type="checkbox" class="switch" id="setHeadless">
        </div>
      </article>

      <article class="panel">
        <div class="panel-hdr"><span class="lbl c-cyan">Startup &amp; Model Planner</span></div>
        <div class="set-row">
          <div>
            <div class="label">Load a model at launch</div>
            <div class="desc">Automatically loads the default model below on startup.</div>
          </div>
          <input type="checkbox" class="switch" id="setAutoLoad">
        </div>
        <div class="set-row">
          <div>
            <div class="label">Default model</div>
            <div class="desc">Used when Load at launch is enabled.</div>
          </div>
          <select id="setDefaultModel"></select>
        </div>
        <div class="set-row">
          <div>
            <div class="label">Longest context</div>
            <div class="desc">Applies on the next model load.</div>
          </div>
          <select id="setCtxCap">
            <option value="4096">4k tokens</option>
            <option value="8192">8k tokens</option>
            <option value="16384">16k tokens</option>
            <option value="32768">32k tokens</option>
            <option value="65536">64k tokens</option>
            <option value="131072">128k tokens</option>
          </select>
        </div>
        <div class="set-row">
          <div>
            <div class="label">KV cache type</div>
            <div class="desc"><code>q4_0</code> frees extra GDDR6 for Strata experts.</div>
          </div>
          <select id="setKvType">
            <option value="auto">Auto</option>
            <option value="f16">f16</option>
            <option value="q8_0">q8_0</option>
            <option value="q4_0">q4_0</option>
          </select>
        </div>
      </article>

      <article class="panel">
        <div class="panel-hdr"><span class="lbl c-amber">Chat &amp; App</span></div>
        <div class="set-row">
          <div>
            <div class="label">File tools</div>
            <div class="desc">Enables sandboxed file tools in <code>/data/PS5LM/scratch</code> at next load.</div>
          </div>
          <input type="checkbox" class="switch" id="setTools">
        </div>
        <div class="set-row">
          <div>
            <div class="label">Scratch warning (GiB)</div>
            <div class="desc">Notify when scratch folder grows past this size.</div>
          </div>
          <input type="number" id="setScratchLimit" min="1" max="100" style="width:90px;">
        </div>
        <div class="set-row">
          <div>
            <div class="label">UI Sounds</div>
            <div class="desc">Interface sound effects on the TV.</div>
          </div>
          <input type="checkbox" class="switch" id="setSounds">
        </div>
        <div class="set-row">
          <div>
            <div class="label">Download directory</div>
            <div class="desc">Where Get models saves GGUFs.</div>
          </div>
          <select id="setDownloadDir"></select>
        </div>
        <div class="set-row">
          <div>
            <div class="label">Kernel log in debug reports</div>
            <div class="desc">Collects klogsrv (port 3232) tail in memory.</div>
          </div>
          <input type="checkbox" class="switch" id="setKlog">
        </div>
      </article>

      <article class="panel">
        <div class="panel-hdr"><span class="lbl c-cyan">Network &amp; Ports</span></div>
        <div class="set-row">
          <div>
            <div class="label">API Port (OpenAI &amp; Chat)</div>
            <div class="desc">Port for <code>llama-server</code> (<code>1024&ndash;65535</code>). Default <code>8081</code>.</div>
          </div>
          <input type="number" id="setApiPort" min="1024" max="65535" style="width:110px;">
        </div>
        <div class="set-row">
          <div>
            <div class="label">Web Dashboard Port</div>
            <div class="desc">Port for this Remote Pulse mirror (<code>1024&ndash;65535</code>). Default <code>8082</code>.</div>
          </div>
          <input type="number" id="setWebPort" min="1024" max="65535" style="width:110px;">
        </div>
        <div class="btn-bar">
          <button class="btn normal cyan" id="btnSavePorts">Save &amp; Restart</button>
        </div>
      </article>

      <article class="panel">
        <div class="panel-hdr"><span class="lbl c-rose">Tools &amp; Maintenance</span></div>
        <div class="set-row">
          <div>
            <div class="label">NVMe I/O Probe</div>
            <div class="desc" id="ioNote">Saves /data/ps5-drive/ioprobe-results.txt</div>
          </div>
          <button class="btn normal cyan" id="btnIoProbe">Run Probe</button>
        </div>
        <div class="set-row">
          <div>
            <div class="label">Clear scratch folder</div>
            <div class="desc" id="scratchDesc">Removes files created by chat tools.</div>
          </div>
          <button class="btn normal amber" id="btnClearScratch">Clear</button>
        </div>
        <div class="set-row">
          <div>
            <div class="label">Save debug report</div>
            <div class="desc" id="dbgNote">Writes logs &amp; console state to debug/.</div>
          </div>
          <button class="btn normal" id="btnDebug">Save</button>
        </div>
        <div class="set-row">
          <div>
            <div class="label">Restart app</div>
            <div class="desc">Reloads the title cleanly via LoadExec (keeps loaded model).</div>
          </div>
          <button class="btn normal rose" id="btnRestart">Restart</button>
        </div>
      </article>
    </div>
  </section>

  <!-- LOGS -->
  <section class="view" id="view-logs">
    <div class="panel">
      <div class="log-toolbar">
        <button class="btn normal cyan" id="btnLogApp">app.log</button>
        <button class="btn normal" id="btnLogLlama">llama.log</button>
        <button class="btn normal" id="btnLogErr">Errors/Warnings only</button>
        <button class="btn normal brand" id="btnLogAuto">Auto-refresh: On</button>
        <button class="btn normal" id="btnLogBottom">Newest</button>
        <span class="subline mono" id="logMeta" style="margin-left:auto;">&mdash;</span>
      </div>
      <div class="log-view mono" id="logView"></div>
    </div>
  </section>

  <footer>
    <span>PS5LM Strata &middot; Remote Pulse Mirror (port <span id="footWebPort">8082</span>)</span>
    <span id="footConn">Live</span>
  </footer>
</div>
<div class="toast" id="toast"></div>

<script>
(function () {
  var state = null;
  var activeTab = 'dash';
  var logFile = 'llama';
  var logErrorsOnly = false;
  var logAuto = true;
  var rawLogLines = [];
  var settingsDirty = false;
  var benchSelDirty = false;
  var benchSelectedModel = '';
  var showIp = false;
  var toastTimer = null;

  var $ = function (id) { return document.getElementById(id); };
  var fmt = function (v, d) { return (v === null || v === undefined || isNaN(v)) ? '\u2014' : Number(v).toFixed(d); };
  var hms = function (s) {
    s = Math.max(0, Math.floor(s || 0));
    var p = function (n) { return n < 10 ? '0' + n : '' + n; };
    return p(Math.floor(s / 3600) % 100) + ':' + p(Math.floor(s / 60) % 60) + ':' + p(s % 60);
  };
  var esc = function (s) {
    return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  };

  function toast(msg, isErr) {
    var el = $('toast');
    el.textContent = msg;
    el.className = 'toast show' + (isErr ? ' err' : '');
    clearTimeout(toastTimer);
    toastTimer = setTimeout(function () { el.className = 'toast'; }, 3200);
  }

  function postAction(payload, okMsg) {
    return fetch('/api/action', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload)
    }).then(function (r) {
      return r.json().catch(function () { return { ok: r.ok }; }).then(function (j) {
        if (!r.ok || !j.ok) {
          throw new Error(j.error || ('HTTP ' + r.status));
        }
        if (okMsg) toast(okMsg);
        setTimeout(pollState, 250);
        return j;
      });
    }).catch(function (e) {
      toast('Action failed: ' + e.message, true);
    });
  }

  function renderSpark(svgId, seriesList, maxVal, w, h) {
    var svg = $(svgId);
    if (!svg) return;
    var baseLine = '<line x1="0" y1="' + (h - 1) + '" x2="' + w + '" y2="' + (h - 1) + '" stroke="rgba(233,238,252,0.18)" stroke-width="1"/>';
    var out = baseLine;
    var maxSlots = 119;
    var step = w / maxSlots;
    for (var s = 0; s < seriesList.length; s++) {
      var arr = seriesList[s].data || [];
      var col = seriesList[s].color;
      var fillAlpha = seriesList[s].fill;
      if (arr.length < 2) {
        out += '<line x1="0" y1="' + (h - 2) + '" x2="' + w + '" y2="' + (h - 2) + '" stroke="' + col + '" stroke-opacity="0.45" stroke-width="2"/>';
        continue;
      }
      var pts = [];
      for (var i = 0; i < arr.length; i++) {
        var age = arr.length - 1 - i;
        var x = w - age * step;
        if (x < 0) continue;
        var v = Math.max(0, Math.min(maxVal, arr[i]));
        var y = (h - 2) - (v / maxVal) * (h - 8);
        pts.push(x.toFixed(1) + ',' + y.toFixed(1));
      }
      if (pts.length < 2) continue;
      var firstX = pts[0].split(',')[0];
      var lastX = pts[pts.length - 1].split(',')[0];
      var gid = svgId + '_g' + s;
      if (fillAlpha > 0) {
        out += '<defs><linearGradient id="' + gid + '" x1="0" y1="0" x2="0" y2="1">' +
          '<stop offset="0%" stop-color="' + col + '" stop-opacity="' + fillAlpha + '"/>' +
          '<stop offset="100%" stop-color="' + col + '" stop-opacity="0.02"/>' +
          '</linearGradient></defs>';
        out += '<polygon points="' + firstX + ',' + (h - 1) + ' ' + pts.join(' ') + ' ' + lastX + ',' + (h - 1) + '" fill="url(#' + gid + ')"/>';
      }
      out += '<polyline points="' + pts.join(' ') + '" fill="none" stroke="' + col + '" stroke-width="2.2" stroke-linejoin="round" stroke-linecap="round"/>';
    }
    svg.innerHTML = out;
  }

  function renderHeaderAddr(d) {
    var apiPort = d.api_port || 8081;
    var webPort = d.web_port || 8082;
    var host = location.hostname || 'localhost';
    if (d.address) {
      var ci = d.address.lastIndexOf(':');
      if (ci > 0) {
        var h = d.address.slice(0, ci);
        if (h && h !== '0.0.0.0') host = h;
        var p = d.address.slice(ci + 1);
        if (p) apiPort = p;
      } else if (d.address !== '0.0.0.0') {
        host = d.address;
      }
    }
    $('hdrVer').textContent = 'v' + (d.version || '\u2014');
    var btn = $('btnIpToggle');
    btn.classList.toggle('shown', showIp);
    if (showIp) {
      $('hdrApi').textContent = host + ':' + apiPort;
      $('hdrWeb').textContent = 'Web ' + host + ':' + webPort;
    } else {
      $('hdrApi').textContent = 'API :' + apiPort;
      $('hdrWeb').textContent = 'Web :' + webPort + ' \u00b7 IP';
    }
  }

  function renderDashboard(d) {
    var m = d.model || {};
    var serving = (d.state === 'ready' || d.state === 'generating');
    var apiPort = d.api_port || 8081;
    var host = location.hostname || 'localhost';
    var chatBtn = $('btnChat');
    chatBtn.href = 'http://' + host + ':' + apiPort + '/';
    if (d.state === 'no_model' || d.state === 'failed') {
      chatBtn.style.opacity = '0.5';
      chatBtn.title = 'Load a model first to start the API & chat server (port ' + apiPort + ')';
    } else {
      chatBtn.style.opacity = '';
      chatBtn.title = 'Open llama-server Web Chat (port ' + apiPort + ')';
    }
    $('footWebPort').textContent = d.web_port || 8082;
    renderHeaderAddr(d);

    var dot = $('stateDot');
    dot.className = 'dot ' + d.state;
    var words = { loading: 'LOADING', ready: 'READY', generating: 'GENERATING', failed: 'FAILED', no_model: 'NO MODEL' };
    $('stateWord').textContent = words[d.state] || String(d.state || '').toUpperCase();

    var disp = d.display || {};
    var upd = d.update || {};
    var tabS = $('tabSettings');
    if (tabS) tabS.classList.toggle('has-update', !!upd.available);
    var bv = d.bench || {};
    var tabB = $('tabBench');
    if (tabB) tabB.classList.toggle('has-update', !!bv.running);
    var bScr = $('btnScreen');
    if (!disp.ui_available || disp.headless) {
      bScr.textContent = 'Headless';
      bScr.className = 'btn headless';
      bScr.title = 'Click to exit Headless mode and restore TV UI (restarts app)';
    } else if (disp.screen_sleeping) {
      bScr.textContent = 'TV: Sleeping';
      bScr.className = 'btn sleeping';
      bScr.title = 'Click to wake the TV screen';
    } else {
      bScr.textContent = 'TV: On';
      bScr.className = 'btn';
      bScr.title = 'Click to sleep the TV screen';
    }

    // Generation
    var gh = d.gen_history || [];
    var peak = 1, sum = 0, mn = 1e9, cnt = 0;
    for (var i = 0; i < gh.length; i++) {
      if (gh[i] > 0) { peak = Math.max(peak, gh[i]); mn = Math.min(mn, gh[i]); sum += gh[i]; cnt++; }
    }
    var shown = d.gen_tps || 0;
    for (var j = gh.length - 1; shown <= 0 && j >= 0; j--) shown = gh[j];
    $('genNow').textContent = (serving && shown > 0) ? fmt(shown, 1) : '\u2014';
    $('genReq').textContent = (d.requests || 0) + ' replies';
    if (d.state === 'loading') {
      var lp = Math.max(0, Math.min(1, d.load_progress || 0));
      $('genSub').textContent = 'Loading model onto GPU\u2026 ' + Math.round(lp * 100) + '%';
      $('loadBox').style.display = 'block';
      $('loadBar').style.width = (lp * 100).toFixed(1) + '%';
      var tot = (m.model_gib || 0) + (m.kv_gib || 0);
      $('loadLabel').textContent = fmt(lp * tot, 1) + ' of ' + fmt(tot, 1) + ' GiB on the GPU';
      $('spkGen').style.display = 'none';
    } else {
      $('loadBox').style.display = 'none';
      $('spkGen').style.display = 'block';
      if (bv.running) $('genSub').textContent = 'Benchmark ' + ((bv.tier_index || 0) + 1) + '/' + Math.max(1, bv.tier_count || 1) + ' \u00b7 ' + Math.round((bv.current_ctx || 0) / 1024) + 'k \u00b7 ' + (bv.phase || 'running');
      else if (!serving) $('genSub').textContent = 'Not serving';
      else if (d.state === 'generating') $('genSub').textContent = 'Generating now';
      else if (cnt === 0) $('genSub').textContent = 'Waiting for the first prompt';
      else $('genSub').textContent = 'Idle, ' + (d.tokens || 0) + ' tokens so far';
      renderSpark('spkGen', [{ data: gh, color: '#4fe0ff', fill: 0.28 }], Math.max(10, peak * 1.2), 600, 120);
    }
    $('genMin').textContent = cnt > 0 ? fmt(mn, 1) : '\u2014';
    $('genAvg').textContent = cnt > 0 ? fmt(sum / cnt, 1) : '\u2014';
    $('genMax').textContent = cnt > 0 ? fmt(peak, 1) : '\u2014';
    $('promptTps').textContent = (d.prompt_tps || 0) > 0 ? fmt(d.prompt_tps, 0) : '\u2014';

    // Usage
    $('gpuNow').textContent = serving ? Math.round((d.gpu_busy || 0) * 100) : '\u2014';
    $('cpuNow').textContent = Math.round((d.cpu_use || 0) * 100);
    $('cpuClock').textContent = (d.cpu_ghz || 0) > 0 ? ((d.cpus || 0) + ' CPUs, ' + fmt(d.cpu_ghz, 1) + ' GHz') : ((d.cpus || 0) + ' CPUs');
    $('heapLine').textContent = 'heap ' + fmt(d.heap_gib || 0, 2) + 'G';
    renderSpark('spkUsage', [
      { data: d.cpu_history || [], color: '#b8f26b', fill: 0.16 },
      { data: d.gpu_history || [], color: '#4fe0ff', fill: 0.24 }
    ], 1.0, 300, 90);

    // Power
    var ph = d.power_history || [];
    var pPeak = 60;
    for (var k = 0; k < ph.length; k++) pPeak = Math.max(pPeak, ph[k]);
    var pKnown = (d.soc_power_w || 0) > 0;
    $('pwrNow').textContent = pKnown ? fmt(d.soc_power_w, 0) : '\u2014';
    $('jPerTok').textContent = (pKnown && d.state === 'generating' && (d.gen_tps || 0) > 0) ? (fmt(d.soc_power_w / d.gen_tps, 1) + ' J/tok') : '\u2014';
    $('pwrSub').textContent = pKnown ? 'CPU, GPU and memory together' : 'Load ps5-exporter to read power';
    $('energyWh').textContent = (d.energy_wh || 0) > 0 ? (fmt(d.energy_wh, 2) + ' Wh') : '\u2014';
    renderSpark('spkPwr', [{ data: ph, color: '#ffd166', fill: 0.24 }], pPeak * 1.15, 300, 80);

    // Memory
    var pool = d.pool_gib || 0, free = d.free_gib || 0;
    var used = Math.max(0, pool - free);
    var mGib = Math.min(m.model_gib || 0, used);
    var kvGib = Math.min(m.kv_gib || 0, Math.max(0, used - mGib));
    var othGib = Math.max(0, used - mGib - kvGib);
    $('memPct').textContent = pool > 0 ? (Math.round(used / pool * 100) + '%') : '\u2014';
    $('memUsed').textContent = pool > 0 ? fmt(used, 1) : '\u2014';
    $('memTotal').textContent = 'of ' + fmt(pool, 1) + ' GiB';
    var pct = function (v) { return pool > 0 ? (v / pool * 100).toFixed(2) + '%' : '0%'; };
    $('segModel').style.width = pct(mGib);
    $('segKv').style.width = pct(kvGib);
    $('segOther').style.width = pct(othGib);
    $('segFree').style.width = pct(free);
    $('legModel').textContent = fmt(mGib, 1);
    $('legKv').textContent = fmt(kvGib, 1);
    $('legOther').textContent = fmt(othGib, 1);
    $('legFree').textContent = fmt(free, 1);

    // Context
    $('uptime').textContent = hms(d.uptime_s);
    if (m.ctx > 0) {
      $('ctxUsed').textContent = d.ctx_used || 0;
      $('ctxCap').textContent = 'of ' + Math.round(m.ctx / 1024) + 'k tokens';
      $('ctxBar').style.width = Math.min(100, ((d.ctx_used || 0) / m.ctx) * 100).toFixed(1) + '%';
    } else {
      $('ctxUsed').textContent = '\u2014';
      $('ctxCap').textContent = 'no model';
      $('ctxBar').style.width = '0%';
    }
    $('tokTotals').textContent = (d.tokens || 0) + ' out \u00b7 ' + (d.prompt_tokens || 0) + ' in \u00b7 ' + (d.requests || 0) + ' replies';

    // Storage
    $('scratchTxt').textContent = 'scratch ' + fmt(d.scratch_gib || 0, 2) + 'G';
    var sl = '';
    var drives = (d.drives || []).slice(0, 3);
    for (var di = 0; di < drives.length; di++) {
      var dr = drives[di];
      var dp = dr.total > 0 ? ((dr.total - dr.free) / dr.total * 100).toFixed(1) : 0;
      sl += '<div class="drive-row"><div class="hdr"><span class="lbl c-muted" style="font-size:10px;">' + esc(dr.name) + '</span>' +
        '<span class="mono">' + (dr.total > 0 ? (Math.round(dr.free) + ' GiB free') : '\u2014') + '</span></div>' +
        '<div class="bar-track" style="height:7px;margin:4px 0;"><div class="bar-fill" style="background:var(--rose);width:' + dp + '%"></div></div></div>';
    }
    $('storageList').innerHTML = sl || '<div class="faintline">No drives reported</div>';

    // Thermals
    var tKnown = (d.soc_temp !== undefined && d.soc_temp > -100);
    $('socTemp').textContent = tKnown ? Math.round(d.soc_temp) : '\u2014';
    var cSub = [];
    if (d.cpu_temp !== undefined && d.cpu_temp > -100) cSub.push('CPU ' + Math.round(d.cpu_temp) + ' \u00b0C');
    $('cpuTempSub').textContent = cSub.length ? cSub.join(' \u00b7 ') : (d.sensors_from_exporter ? 'No sensor answered' : 'Load ps5-exporter');
    $('fanTxt').textContent = (d.fan !== undefined && d.fan >= 0) ? ('fan ' + Math.round(d.fan * 100) + '%') : 'fan \u2014';
    renderSpark('spkTemp', [{ data: d.temp_history || [], color: '#ff8a5c', fill: 0.24 }], 100, 300, 80);
    var temps = d.temps || [];
    var hot = null;
    var pills = '';
    for (var ti = 0; ti < temps.length; ti++) {
      var nm = temps[ti].name === 'cpu' ? 'CPU' : ('SoC ' + String(temps[ti].name).replace(/^soc/, ''));
      if (!hot || temps[ti].c > hot.c) hot = { name: nm, c: temps[ti].c };
      pills += '<span class="sensor-pill">' + esc(nm) + ' ' + Math.round(temps[ti].c) + '\u00b0</span>';
    }
    $('hotTemp').textContent = hot ? (hot.name + ', ' + Math.round(hot.c) + ' \u00b0C') : '\u2014';
    $('sensorPills').innerHTML = pills;

    // Model
    if (!m.label) {
      $('modelTitle').textContent = 'No model loaded';
      $('modelSub').textContent = (d.models || []).length + ' found in library';
      $('mSize').textContent = '\u2014';
      $('mCtx').textContent = '\u2014';
      $('mExpLbl').textContent = 'Arch';
      $('mExpVal').textContent = '\u2014';
      $('mHitsRow').style.display = 'none';
      $('strataBadge').style.display = 'none';
      $('btnUnload').style.display = 'none';
      $('argsBox').textContent = '';
    } else {
      $('modelTitle').textContent = m.preset || m.label;
      $('modelSub').textContent = m.label + (m.plan ? (' \u00b7 ' + m.plan) : '');
      $('mSize').textContent = fmt(m.model_gib, 2) + ' GiB';
      $('mCtx').textContent = m.ctx ? (Math.round(m.ctx / 1024) + 'k, ' + (m.kv_type || '')) : '\u2014';
      if ((m.moe_cache_gib || 0) > 0) {
        $('strataBadge').style.display = 'inline-flex';
        $('mExpLbl').textContent = 'Strata';
        var ev = fmt(m.moe_cache_gib, 1) + 'G (' + Math.round(m.moe_cache_pct || 0) + '%)';
        if (m.moe_hit_rate !== undefined && m.moe_hit_rate >= 0) ev += ' \u00b7 ' + fmt(m.moe_hit_rate, 1) + '% hit';
        $('mExpVal').textContent = ev;
        $('mHitsRow').style.display = 'flex';
        $('mHitsVal').textContent = (m.moe_hits || 0) + ' / ' + (m.moe_misses || 0);
      } else {
        $('strataBadge').style.display = 'none';
        $('mExpLbl').textContent = 'Arch';
        $('mExpVal').textContent = m.arch || '\u2014';
        $('mHitsRow').style.display = 'none';
      }
      $('btnUnload').style.display = 'inline-flex';
      $('argsBox').textContent = (m.args || []).join(' ');
    }
  }

  function renderModels(d) {
    var models = d.models || [];
    if (!models.length) {
      $('modelsList').innerHTML = '<div class="subline" style="padding:18px 0;">No models found yet. Copy a GGUF to /data/PS5LM/models, /data/ps5-drive/models, or USB.</div>';
      return;
    }
    var html = '', lastDrive = null;
    for (var i = 0; i < models.length; i++) {
      var m = models[i];
      if (m.drive !== lastDrive) {
        lastDrive = m.drive;
        html += '<div class="group-hdr ' + (/^Internal/i.test(m.drive) ? 'c-cyan' : 'c-amber') + '">' + esc(m.drive || 'Other') + '</div>';
      }
      var cls = 'model-row' + (m.current ? ' current' : '') + (!m.fits ? ' toobig' : '');
      html += '<div class="' + cls + '">' +
        '<div class="model-info">' +
          '<div class="model-title">' + esc(m.label) + '</div>' +
          '<div class="model-sub">' + esc((m.preset ? (m.preset + ' preset \u00b7 ') : '') + (m.plan || '')) + '</div>' +
        '</div>' +
        '<div class="model-right">' +
          '<span class="mono" style="font-size:13px;">' + fmt(m.size_gib, 1) + ' GiB</span>' +
          (m.fits ? '<button class="btn normal brand" data-bench="' + esc(m.file) + '">Benchmark</button>' : '') +
          (m.current
            ? '<span class="badge loaded">Loaded</span><button class="btn normal rose" data-unload="' + esc(m.file) + '">Unload</button>'
            : m.fits
              ? '<button class="btn normal lime" data-load="' + esc(m.file) + '">Load</button>'
              : '<span class="badge big">Too big</span>') +
        '</div></div>';
    }
    var box = $('modelsList');
    box.innerHTML = html;
    box.querySelectorAll('[data-bench]').forEach(function (btn) {
      btn.onclick = function () {
        benchSelectedModel = btn.getAttribute('data-bench') || '';
        document.querySelector('.tab[data-tab="bench"]').click();
      };
    });
    box.querySelectorAll('[data-load]').forEach(function (btn) {
      btn.onclick = function () {
        var f = btn.getAttribute('data-load');
        if (confirm('Restart PS5LM Strata and load:\n' + f + '?')) {
          postAction({ action: 'load', file: f }, 'Restarting to load model\u2026');
        }
      };
    });
    box.querySelectorAll('[data-unload]').forEach(function (btn) {
      btn.onclick = function () {
        if (confirm('Unload the active model and restart cleanly?')) {
          postAction({ action: 'unload' }, 'Unloading model\u2026');
        }
      };
    });
  }

  function renderSettings(d) {
    var s = d.settings || {};
    var disp = d.display || {};
    var upd = d.update || {};
    var hasUpd = !!upd.available;
    $('updCard').classList.toggle('has-update', hasUpd);
    $('updBadge').style.display = hasUpd ? 'inline-flex' : 'none';
    $('updCur').textContent = 'v' + (upd.current_version || d.version || '');
    $('updLatest').textContent = hasUpd
      ? ('Latest: v' + upd.latest_version + ' (' + upd.source + ')')
      : (upd.checked ? 'Up to date' : 'Not checked');
    $('updLatest').style.color = hasUpd ? 'var(--brand)' : 'var(--muted)';
    var stTxt = upd.error || upd.status || 'Checks /data/ps5-drive and GitHub Releases automatically.';
    $('updStatus').textContent = stTxt;
    $('updStatus').style.color = upd.error ? 'var(--rose)' : 'var(--muted)';
    var busyUpd = (upd.state === 'downloading' || upd.state === 'verifying' || upd.state === 'applying');
    $('updBarTrack').style.display = busyUpd ? 'block' : 'none';
    $('updBar').style.width = Math.round((upd.progress || 0) * 100) + '%';
    var bi = $('btnInstallUpd');
    if (busyUpd) {
      bi.textContent = 'Updating\u2026 ' + Math.round((upd.progress || 0) * 100) + '%';
      bi.disabled = true;
      bi.className = 'btn normal brand';
    } else if (hasUpd) {
      bi.textContent = 'Install v' + upd.latest_version + ' & Restart';
      bi.disabled = false;
      bi.className = 'btn normal update-ready';
    } else {
      bi.textContent = 'Up to date';
      bi.disabled = true;
      bi.className = 'btn normal';
    }
    $('btnCheckUpd').disabled = (upd.state === 'checking' || busyUpd);
    $('btnCheckUpd').textContent = (upd.state === 'checking') ? 'Checking\u2026' : 'Check for Updates';
    $('ioNote').textContent = d.io_probe_note || 'Saves /data/ps5-drive/ioprobe-results.txt';
    $('dbgNote').textContent = d.debug_note || 'Writes logs & console state to debug/.';
    $('scratchDesc').textContent = fmt(d.scratch_gib || 0, 2) + ' GiB currently in /data/PS5LM/scratch';
    var sleepBtn = $('setSleepBtn');
    if (!disp.ui_available || disp.headless) {
      sleepBtn.textContent = 'Headless active';
      sleepBtn.disabled = true;
    } else {
      sleepBtn.disabled = false;
      sleepBtn.textContent = disp.screen_sleeping ? 'Wake TV' : 'Sleep TV';
    }
    if (settingsDirty) return;

    $('setAutoSleep').checked = !!s.auto_sleep_screen;
    $('setHeadless').checked = !!s.headless;
    $('setAutoLoad').checked = !!s.auto_load;
    $('setCtxCap').value = String(s.ctx_cap || 65536);
    $('setKvType').value = s.kv_type || 'auto';
    $('setTools').checked = !!s.tools;
    $('setScratchLimit').value = String(s.scratch_limit_gib || 2);
    $('setSounds').checked = !!s.sounds;
    $('setKlog').checked = !!s.kernel_log;
    $('setApiPort').value = String(s.api_port || d.api_port || 8081);
    $('setWebPort').value = String(s.web_port || d.web_port || 8082);

    var dm = $('setDefaultModel');
    var mOpts = '<option value="">None</option>';
    var models = d.models || [];
    for (var i = 0; i < models.length; i++) {
      if (models[i].fits) {
        mOpts += '<option value="' + esc(models[i].file) + '">' + esc(models[i].label) + '</option>';
      }
    }
    dm.innerHTML = mOpts;
    dm.value = s.default_model || '';

    var dd = $('setDownloadDir');
    var drives = d.drives || [];
    var dOpts = '';
    for (var j = 0; j < drives.length; j++) {
      dOpts += '<option value="' + esc(drives[j].models) + '">' + esc(drives[j].name) + '</option>';
    }
    if (!dOpts && s.download_dir) dOpts = '<option value="' + esc(s.download_dir) + '">' + esc(s.download_dir) + '</option>';
    dd.innerHTML = dOpts;
    dd.value = s.download_dir || '';
  }

  function renderLogs() {
    var box = $('logView');
    var atBottom = (box.scrollHeight - box.scrollTop - box.clientHeight) < 40;
    var lines = [];
    for (var i = 0; i < rawLogLines.length; i++) {
      var ln = rawLogLines[i];
      var low = ln.toLowerCase();
      var lvl = (ln.indexOf(' E ') >= 0 || /error|failed|exception|fatal|abort/.test(low)) ? 'err'
        : (ln.indexOf(' W ') >= 0 || /warn/.test(low)) ? 'warn'
        : ln.indexOf('ps5lm-app:') === 0 ? 'app' : '';
      if (logErrorsOnly && lvl !== 'err' && lvl !== 'warn') continue;
      lines.push('<div class="log-line ' + lvl + '">' + esc(ln) + '</div>');
    }
    box.innerHTML = lines.join('') || '<div class="log-line">No matching log lines.</div>';
    $('logMeta').textContent = logFile + '.log \u00b7 ' + lines.length + ' lines';
    if (atBottom) box.scrollTop = box.scrollHeight;
  }

  function pollLogs() {
    if (document.visibilityState !== 'visible' || activeTab !== 'logs' || !logAuto) return;
    fetch('/api/logs?file=' + encodeURIComponent(logFile))
      .then(function (r) { return r.json(); })
      .then(function (j) {
        rawLogLines = j.lines || [];
        renderLogs();
      }).catch(function () {});
  }

  function rebuildBenchScope(models, modelFile) {
    var scopeSel = $('benchScopeSel');
    var prev = scopeSel.value || 'all';
    var chosen = null;
    for (var i = 0; i < models.length; i++) {
      if (models[i].file === modelFile) { chosen = models[i]; break; }
    }
    var plans = (chosen && chosen.ctx_plans) ? chosen.ctx_plans : [];
    var opts = '<option value="all">All fitting contexts' + (plans.length ? (' (' + Math.round(plans[0].ctx / 1024) + 'k\u2192' + Math.round(plans[plans.length - 1].ctx / 1024) + 'k \u00b7 ' + plans.length + ' runs)') : '') + '</option>';
    opts += '<option value="quick">Quick (current ctx, 512 tok prompt)</option>';
    for (var j = 0; j < plans.length; j++) {
      var cp = plans[j];
      opts += '<option value="' + cp.ctx + '">' + Math.round(cp.ctx / 1024) + 'k (' + esc(cp.kv_type) + (cp.strata_moe ? ', Strata' : '') + ')</option>';
    }
    scopeSel.innerHTML = opts;
    if (scopeSel.querySelector('option[value="' + prev.replace(/"/g, '') + '"]')) {
      scopeSel.value = prev;
    }
    var pills = '';
    for (var k = 0; k < plans.length; k++) {
      var p = plans[k];
      pills += '<span class="tier-pill' + (p.strata_moe ? ' strata' : '') + '">' +
        Math.round(p.ctx / 1024) + 'k ' + esc(p.kv_type) +
        (p.strata_moe ? (' \u00b7 Strata ' + fmt(p.moe_cache_gib, 1) + 'G') : (p.use_mtp ? ' \u00b7 MTP' : '')) +
        '</span>';
    }
    $('benchTierPills').innerHTML = pills;
  }

  function renderBench(d) {
    var bv = d.bench || {};
    var models = (d.models || []).filter(function (m) { return !!m.fits; });
    var running = !!bv.running;

    var badge = $('benchStateBadge');
    badge.textContent = running ? (bv.phase || 'running').toUpperCase() : ((bv.phase === 'failed') ? 'FAILED' : (bv.phase === 'done' ? 'DONE' : 'IDLE'));
    badge.className = 'badge ' + (running ? 'loaded' : (bv.phase === 'failed' ? 'big' : 'fit'));
    $('btnBenchStart').style.display = running ? 'none' : 'inline-flex';
    $('btnBenchStart').disabled = !models.length;
    $('btnBenchCancel').style.display = running ? 'inline-flex' : 'none';
    $('benchModelSel').disabled = running || !models.length;
    $('benchScopeSel').disabled = running || !models.length;

    if (!benchSelDirty) {
      var ms = $('benchModelSel');
      var curVal = benchSelectedModel || ms.value || '';
      var mOpts = '';
      var found = false;
      for (var i = 0; i < models.length; i++) {
        if (models[i].file === curVal) found = true;
        mOpts += '<option value="' + esc(models[i].file) + '">' + esc(models[i].label) + ' (' + esc(models[i].drive) + ', ' + fmt(models[i].size_gib, 1) + ' GiB)</option>';
      }
      if (!found && models.length) {
        var loaded = models.filter(function (m) { return m.current; })[0];
        curVal = loaded ? loaded.file : models[0].file;
      }
      ms.innerHTML = mOpts || '<option value="">No fitting models</option>';
      if (curVal) ms.value = curVal;
      benchSelectedModel = ms.value || '';
      rebuildBenchScope(models, benchSelectedModel);
    }

    var pbox = $('benchProgressBox');
    if (running) {
      pbox.style.display = 'block';
      $('benchProgTitle').textContent = (bv.model_label || 'Model') + ' \u2014 Step ' + ((bv.tier_index || 0) + 1) + ' / ' + Math.max(1, bv.tier_count || 1);
      $('benchProgMeta').textContent = Math.round((bv.current_ctx || 0) / 1024) + 'k ' + (bv.kv_type || '') + ' \u00b7 ' + fmt(bv.elapsed_s || 0, 0) + ' s';
      var stLine = bv.status || bv.phase || 'Running\u2026';
      if (bv.phase === 'generating' && (bv.tokens_target || 0) > 0) {
        stLine = 'Generating ' + (bv.tokens_done || 0) + ' / ' + bv.tokens_target + ' tok \u00b7 ' + fmt(bv.live_tps || 0, 1) + ' tok/s';
      }
      $('benchProgStatus').textContent = stLine;
      var tSpan = (bv.tier_count || 1) > 0 ? (100 / Math.max(1, bv.tier_count || 1)) : 100;
      var within = bv.phase === 'warming' ? 0.25 : bv.phase === 'prefilling' ? 0.45 : bv.phase === 'generating' ? (0.5 + 0.48 * Math.min(1, (bv.tokens_done || 0) / Math.max(1, bv.tokens_target || 128))) : 0.1;
      $('benchProgBar').style.width = Math.min(100, (bv.tier_index || 0) * tSpan + within * tSpan).toFixed(1) + '%';
    } else {
      pbox.style.display = 'none';
    }

    var results = bv.results || [];
    var fSel = $('benchFilterSel');
    var fPrev = fSel.value || '';
    var seen = {};
    var fOpts = '<option value="">All models</option>';
    for (var ri = 0; ri < results.length; ri++) {
      var mf = results[ri].model_file || '';
      if (mf && !seen[mf]) {
        seen[mf] = true;
        fOpts += '<option value="' + esc(mf) + '">' + esc(results[ri].model_label || mf) + '</option>';
      }
    }
    fSel.innerHTML = fOpts;
    if (fSel.querySelector('option[value="' + fPrev.replace(/"/g, '') + '"]')) fSel.value = fPrev;
    var activeFilter = fSel.value || '';

    var filtered = results.filter(function (r) { return !activeFilter || r.model_file === activeFilter; });
    $('benchCountLine').textContent = filtered.length + ' of ' + results.length + ' saved run' + (results.length === 1 ? '' : 's');
    var tbody = $('benchTbody');
    if (!filtered.length) {
      tbody.innerHTML = '<tr><td colspan="10" style="color:var(--faint);text-align:center;padding:24px;">No saved benchmark runs yet. Pick a model and click Start Benchmark.</td></tr>';
      return;
    }
    var rows = '';
    for (var k = 0; k < filtered.length; k++) {
      var r = filtered[k];
      var ok = r.status === 'ok';
      var cls = (ok ? '' : 'fail ') + (benchSelectedModel && r.model_file === benchSelectedModel ? 'hl' : '');
      var extra = r.strata_moe
        ? ('Strata ' + fmt(r.moe_cache_gib, 1) + 'G' + (r.moe_hit_rate >= 0 ? (' \u00b7 ' + fmt(r.moe_hit_rate, 0) + '%h') : ''))
        : (r.use_mtp ? ('MTP' + (r.mtp_accept_pct >= 0 ? (' ' + fmt(r.mtp_accept_pct, 0) + '%') : '')) : 'GPU resident');
      var pwr = r.avg_watts > 0 ? (fmt(r.avg_watts, 0) + 'W' + (r.joules_per_tok > 0 ? (' / ' + fmt(r.joules_per_tok, 2)) : '')) : '\u2014';
      var tmp = r.peak_soc_c > -100 ? (fmt(r.peak_soc_c, 0) + '\u00b0C' + (r.peak_cpu_c > -100 ? (' / ' + fmt(r.peak_cpu_c, 0) + '\u00b0') : '')) : '\u2014';
      rows += '<tr class="' + cls + '">' +
        '<td title="' + esc(r.model_file || '') + '">' + esc(r.model_label || '') + '</td>' +
        '<td>' + Math.round((r.ctx || 0) / 1024) + 'k ' + esc(r.kv_type || '-') + (r.quick_prompt ? ' (Q)' : '') + '</td>' +
        '<td class="num">' + (ok ? (r.prompt_n || 0) : '\u2014') + '</td>' +
        '<td class="num" style="color:' + (ok ? 'var(--cyan)' : '') + '">' + (ok ? (fmt(r.prompt_tps, 1) + ' t/s') : esc(r.status || 'failed')) + '</td>' +
        '<td class="num" style="color:' + (ok ? 'var(--lime)' : '') + '">' + (ok ? (fmt(r.gen_tps, 2) + ' t/s') : esc(r.error || '')) + '</td>' +
        '<td class="num">' + (ok ? (fmt(r.ttft_s, 2) + 's') : '\u2014') + '</td>' +
        '<td class="num">' + pwr + '</td>' +
        '<td class="num">' + tmp + '</td>' +
        '<td>' + esc(extra) + '</td>' +
        '<td style="color:var(--muted);">' + esc(String(r.timestamp || '').slice(5, 16)) + '</td>' +
        '</tr>';
    }
    tbody.innerHTML = rows;
  }

  function pollState() {
    if (document.visibilityState !== 'visible') return;
    fetch('/api/state')
      .then(function (r) { return r.json(); })
      .then(function (d) {
        state = d;
        $('footConn').textContent = 'Live \u00b7 ' + new Date().toLocaleTimeString();
        renderDashboard(d);
        if (activeTab === 'models') renderModels(d);
        if (activeTab === 'bench') renderBench(d);
        if (activeTab === 'settings') renderSettings(d);
      }).catch(function () {
        $('footConn').textContent = 'Reconnecting\u2026';
        $('stateWord').textContent = 'OFFLINE';
        $('stateDot').className = 'dot failed';
      });
  }

  // Tabs
  document.querySelectorAll('.tab').forEach(function (t) {
    t.onclick = function () {
      activeTab = t.getAttribute('data-tab');
      document.querySelectorAll('.tab').forEach(function (x) { x.classList.toggle('active', x === t); });
      document.querySelectorAll('.view').forEach(function (v) { v.classList.toggle('active', v.id === 'view-' + activeTab); });
      if (state) {
        if (activeTab === 'models') renderModels(state);
        if (activeTab === 'bench') renderBench(state);
        if (activeTab === 'settings') renderSettings(state);
      }
      if (activeTab === 'logs') pollLogs();
    };
  });

  // Header & Dashboard buttons
  $('btnIpToggle').onclick = function () {
    showIp = !showIp;
    if (state) renderHeaderAddr(state);
  };
  $('btnScreen').onclick = function () {
    if (!state) return;
    var disp = state.display || {};
    if (!disp.ui_available || disp.headless) {
      if (confirm('Exit Headless Boot and restart with the TV OpenGL UI?')) {
        postAction({ action: 'set_settings', settings: { headless: false } }, 'Restarting with TV UI\u2026');
      }
    } else {
      postAction({ action: 'screen_sleep', value: !disp.screen_sleeping }, disp.screen_sleeping ? 'Waking TV screen' : 'Sleeping TV screen');
    }
  };
  $('btnGoModels').onclick = function () { document.querySelector('.tab[data-tab="models"]').click(); };
  $('btnToggleArgs').onclick = function () { $('argsBox').classList.toggle('open'); };
  $('btnUnload').onclick = function () {
    if (confirm('Unload the active model and restart cleanly?')) postAction({ action: 'unload' }, 'Unloading model\u2026');
  };
  $('btnRescan').onclick = function () { postAction({ action: 'rescan' }, 'Rescanning model library\u2026'); };

  // Benchmarks handlers
  $('benchModelSel').onfocus = function () { benchSelDirty = true; };
  $('benchModelSel').onblur = function () { benchSelDirty = false; };
  $('benchModelSel').onchange = function () {
    benchSelDirty = false;
    benchSelectedModel = $('benchModelSel').value || '';
    if (state) rebuildBenchScope((state.models || []).filter(function (m) { return !!m.fits; }), benchSelectedModel);
  };
  $('benchScopeSel').onfocus = function () { benchSelDirty = true; };
  $('benchScopeSel').onblur = function () { benchSelDirty = false; };
  $('benchScopeSel').onchange = function () { benchSelDirty = false; };
  $('benchFilterSel').onchange = function () { if (state) renderBench(state); };
  $('btnBenchStart').onclick = function () {
    var file = $('benchModelSel').value || '';
    var scope = $('benchScopeSel').value || 'all';
    if (!file) return;
    benchSelectedModel = file;
    postAction({ action: 'bench_start', file: file, scope: scope }, 'Starting benchmark\u2026');
  };
  $('btnBenchCancel').onclick = function () {
    postAction({ action: 'bench_cancel' }, 'Cancelling benchmark\u2026');
  };
  $('btnBenchClear').onclick = function () {
    if (confirm('Clear all saved benchmark results?')) postAction({ action: 'bench_clear' }, 'Benchmark history cleared');
  };
  $('btnBenchCopyMd').onclick = function () {
    var results = (state && state.bench && state.bench.results) || [];
    if (!results.length) { toast('No benchmark results to copy', true); return; }
    var md = '| Model | Ctx / KV | Prompt | Prefill | Decode | TTFT | Power / J/tok | SoC | Extra | Status |\n';
    md += '|---|---|---:|---:|---:|---:|---:|---:|---|---|\n';
    for (var i = 0; i < results.length; i++) {
      var r = results[i];
      var extra = r.strata_moe ? ('Strata ' + fmt(r.moe_cache_gib, 1) + 'G') : (r.use_mtp ? 'MTP' : 'GPU');
      var pwr = r.avg_watts > 0 ? (fmt(r.avg_watts, 0) + 'W / ' + fmt(r.joules_per_tok, 2)) : '-';
      var tmp = r.peak_soc_c > -100 ? (fmt(r.peak_soc_c, 0) + 'C') : '-';
      md += '| ' + r.model_label + ' | ' + Math.round((r.ctx || 0) / 1024) + 'k ' + (r.kv_type || '-') + ' | ' +
        (r.status === 'ok' ? r.prompt_n : '-') + ' | ' +
        (r.status === 'ok' ? (fmt(r.prompt_tps, 1) + ' t/s') : '-') + ' | ' +
        (r.status === 'ok' ? (fmt(r.gen_tps, 2) + ' t/s') : '-') + ' | ' +
        (r.status === 'ok' ? (fmt(r.ttft_s, 2) + 's') : '-') + ' | ' + pwr + ' | ' + tmp + ' | ' + extra + ' | ' +
        (r.status || 'ok') + ' |\n';
    }
    if (navigator.clipboard && navigator.clipboard.writeText) {
      navigator.clipboard.writeText(md).then(function () { toast('Copied Markdown table'); }, function () { toast('Clipboard failed', true); });
    } else {
      toast('Clipboard API unavailable', true);
    }
  };
  $('btnBenchDlJson').onclick = function () {
    var results = (state && state.bench && state.bench.results) || [];
    var blob = new Blob([JSON.stringify(results, null, 2)], { type: 'application/json' });
    var a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = 'ps5lm-benchmarks.json';
    document.body.appendChild(a);
    a.click();
    setTimeout(function () { URL.revokeObjectURL(a.href); a.remove(); }, 100);
  };

  // Settings handlers
  function bindSetting(id, fn) {
    var el = $(id);
    el.onchange = function () {
      settingsDirty = false;
      fn(el);
    };
    el.onfocus = function () { settingsDirty = true; };
    el.onblur = function () { settingsDirty = false; };
  }
  $('setSleepBtn').onclick = function () {
    var sleeping = state && state.display && state.display.screen_sleeping;
    postAction({ action: 'screen_sleep', value: !sleeping }, sleeping ? 'Waking TV screen' : 'Sleeping TV screen');
  };
  bindSetting('setAutoSleep', function (el) { postAction({ action: 'set_settings', settings: { auto_sleep_screen: el.checked } }, 'Auto-sleep saved'); });
  bindSetting('setHeadless', function (el) {
    var on = el.checked;
    var msg = on
      ? 'Enable Headless Boot? The app will restart without the TV OpenGL UI to reclaim ~420 MiB GDDR6 for Strata. Press Options on DualSense or use this page to restore TV UI.'
      : 'Disable Headless Boot and restart with the TV OpenGL UI?';
    if (!confirm(msg)) { el.checked = !on; return; }
    postAction({ action: 'set_settings', settings: { headless: on } }, on ? 'Restarting headless\u2026' : 'Restarting with TV UI\u2026');
  });
  bindSetting('setAutoLoad', function (el) { postAction({ action: 'set_settings', settings: { auto_load: el.checked } }, 'Saved'); });
  bindSetting('setDefaultModel', function (el) { postAction({ action: 'set_settings', settings: { default_model: el.value } }, 'Default model saved'); });
  bindSetting('setCtxCap', function (el) { postAction({ action: 'set_settings', settings: { ctx_cap: parseInt(el.value, 10) } }, 'Context cap saved (replanning)'); });
  bindSetting('setKvType', function (el) { postAction({ action: 'set_settings', settings: { kv_type: el.value } }, 'KV cache saved (replanning)'); });
  bindSetting('setTools', function (el) { postAction({ action: 'set_settings', settings: { tools: el.checked } }, 'File tools saved (applies next load)'); });
  bindSetting('setScratchLimit', function (el) { postAction({ action: 'set_settings', settings: { scratch_limit_gib: Math.max(1, parseInt(el.value, 10) || 2) } }, 'Scratch limit saved'); });
  bindSetting('setSounds', function (el) { postAction({ action: 'set_settings', settings: { sounds: el.checked } }, 'Sounds saved'); });
  bindSetting('setDownloadDir', function (el) { postAction({ action: 'set_settings', settings: { download_dir: el.value } }, 'Download dir saved'); });
  bindSetting('setKlog', function (el) { postAction({ action: 'set_settings', settings: { kernel_log: el.checked } }, 'Kernel log setting saved'); });

  $('setApiPort').onfocus = function () { settingsDirty = true; };
  $('setApiPort').onblur = function () { settingsDirty = false; };
  $('setWebPort').onfocus = function () { settingsDirty = true; };
  $('setWebPort').onblur = function () { settingsDirty = false; };
  $('btnSavePorts').onclick = function () {
    var apiPort = parseInt($('setApiPort').value, 10);
    var webPort = parseInt($('setWebPort').value, 10);
    if (isNaN(apiPort) || apiPort < 1024 || apiPort > 65535 || isNaN(webPort) || webPort < 1024 || webPort > 65535) {
      toast('Ports must be between 1024 and 65535', true);
      return;
    }
    if (apiPort === webPort) {
      toast('API port and Web dashboard port must be different', true);
      return;
    }
    var oldWeb = (state && state.web_port) || 8082;
    if (!confirm('Save ports (API :' + apiPort + ', Web :' + webPort + ') and restart PS5LM Strata?')) return;
    settingsDirty = false;
    postAction({ action: 'set_settings', settings: { api_port: apiPort, web_port: webPort } },
      webPort !== oldWeb ? ('Restarting on port ' + webPort + '\u2026') : 'Restarting with new ports\u2026')
      .then(function (j) {
        if (j && webPort !== oldWeb) {
          setTimeout(function () {
            location.href = location.protocol + '//' + location.hostname + ':' + webPort + '/';
          }, 3500);
        }
      });
  };

  $('btnCheckUpd').onclick = function () { postAction({ action: 'check_update' }, 'Checking for updates\u2026'); };
  $('btnInstallUpd').onclick = function () {
    var upd = (state && state.update) || {};
    if (!upd.available) return;
    if (confirm('Update PS5LM Strata to v' + upd.latest_version + ' (' + upd.source + ')?\nVerifies fSELF & SHA-256, updates in-place (no uninstall or PS5 reboot), and restarts cleanly.')) {
      postAction({ action: 'install_update' }, 'Installing v' + upd.latest_version + '\u2026');
    }
  };
  $('btnIoProbe').onclick = function () { postAction({ action: 'io_probe' }, 'NVMe I/O probe started'); };
  $('btnClearScratch').onclick = function () {
    if (confirm('Delete all files in /data/PS5LM/scratch?')) postAction({ action: 'clear_scratch' }, 'Scratch cleared');
  };
  $('btnDebug').onclick = function () { postAction({ action: 'debug_report' }, 'Saving debug report\u2026'); };
  $('btnRestart').onclick = function () {
    if (confirm('Restart PS5LM Strata now?')) postAction({ action: 'restart' }, 'Restarting app\u2026');
  };

  // Logs handlers
  $('btnLogApp').onclick = function () { logFile = 'app'; $('btnLogApp').className = 'btn normal cyan'; $('btnLogLlama').className = 'btn normal'; pollLogs(); };
  $('btnLogLlama').onclick = function () { logFile = 'llama'; $('btnLogLlama').className = 'btn normal cyan'; $('btnLogApp').className = 'btn normal'; pollLogs(); };
  $('btnLogErr').onclick = function () { logErrorsOnly = !logErrorsOnly; $('btnLogErr').className = 'btn normal' + (logErrorsOnly ? ' rose' : ''); renderLogs(); };
  $('btnLogAuto').onclick = function () { logAuto = !logAuto; $('btnLogAuto').textContent = 'Auto-refresh: ' + (logAuto ? 'On' : 'Off'); $('btnLogAuto').className = 'btn normal' + (logAuto ? ' brand' : ''); };
  $('btnLogBottom').onclick = function () { $('logView').scrollTop = $('logView').scrollHeight; };

  document.addEventListener('visibilitychange', function () {
    if (document.visibilityState === 'visible') { pollState(); pollLogs(); }
  });

  pollState();
  setInterval(pollState, 1000);
  setInterval(pollLogs, 2000);
})();
</script>
</body>
</html>
)HTML";

}  // namespace ps5lm
