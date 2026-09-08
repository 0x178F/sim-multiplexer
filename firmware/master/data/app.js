/* Dashboard for the ESP32 master. Served from LittleFS; talks to the REST API
 * in web_server.cpp. */

let slaves = {};
let cardDetect = {};
let panelAddr = null;
let currentView = 'cards';
/* The firmware's PROTO_MAX_ADDR and PROTO_MAX_SLOT. Spelled out here because
   the dashboard is served as static files and cannot read the header. */
const MAX_SLAVES = 16;
const MAX_SLOTS  = 32;

/* Only the log timer is ever cleared, so only it needs a handle. The polling
   timers run for the life of the page. */
let logAutoInterval = null;

/* Everything below comes from the modem: sms bodies and senders, operator
 * names, ICCID/IMSI/IMEI. None of it is text we produced, and none of it was
 * escaped before reaching innerHTML. One sms to a known MSISDN ran script in
 * the panel's origin as soon as the operator opened that slave's sms tab --
 * and the REST API has no authentication, so that script could PUT
 * /api/v1/network to change the box's IP and reboot it. The network name arrives
 * the same way, where hovering a port cell was enough. */
const esc = v => String(v ?? '').replace(/[&<>"']/g, c =>
  ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));

async function api(method, path, body) {
  const opts = { method, headers: { 'Content-Type': 'application/json' } };
  if (body) opts.body = JSON.stringify(body);
  const resp = await fetch(path, opts);
  /* 204 carries no body, and an error body is application/problem+json. */
  const data = resp.status === 204 ? {} : await resp.json().catch(() => ({}));
  /* Do not swallow the status. A silent slave gives 504 with a valid JSON body,
     so .json() resolves and a caller reading a field it does not have sees
     undefined. An unreachable board once showed GREEN as "modem returned
     empty", an unreadable sim as "no sms found". */
  if (!resp.ok) {
    throw Object.assign(new Error(data.detail || data.title || ('HTTP ' + resp.status)),
                        { status: resp.status, code: data.code, data });
  }
  return data;
}

function $(id) { return document.getElementById(id); }

/* The colour classes are swapped, nothing else. Stripping every text-* token
   took text-xs with the colour and the badge never got its size back. */
const badgeBase = 'text-xs px-2 py-0.5 rounded-full';

function setConn(ok) {
  const badge = $('connBadge'), dot = $('connDot'), text = $('connText');
  if (ok) {
    badge.className = badgeBase + ' bg-green-900/50 text-green-400';
    dot.className = 'w-1.5 h-1.5 rounded-full bg-green-400 pulse-dot';
    text.textContent = 'Connected';
  } else {
    badge.className = badgeBase + ' bg-red-900/50 text-red-400';
    dot.className = 'w-1.5 h-1.5 rounded-full bg-red-400';
    text.textContent = 'Disconnected';
  }
}

function row(label, value) {
  return `<tr><td class="py-1.5 pr-4 text-gray-500">${label}</td><td class="py-1.5 font-mono text-gray-200">${esc(value ?? '--')}</td></tr>`;
}

async function pollSlaves() {
  try {
    const resp = await fetch('/api/v1/slaves');
    if (!resp.ok) { setConn(false); return; }
    setConn(true);
    const data = await resp.json();
    if (data.slaves) {
      /* The server's slot is the authoritative one: slaveSetSlot updates it on
         every PUT. Carrying the previous client-side value forward left the
         grid highlighting the slot the board had switched away from. */
      slaves = {};
      data.slaves.forEach(s => { slaves[s.address] = s; });
      renderAll();
    }
  } catch (e) { setConn(false); }
}

async function fetchAllSlots() {
  const addrs = Object.keys(slaves).map(Number);
  await Promise.all(addrs.map(async (addr) => {
    try {
      const r = await api('GET', `/api/v1/slaves/${addr}/slot`);
      if (r.slot !== undefined && slaves[addr]) slaves[addr].slot = r.slot;
    } catch (e) {}
  }));
  if (currentView === 'portgrid') renderPortGrid();
}

async function fetchCardDetect() {
  try {
    const r = await api('GET', '/api/v1/cards');
    (r.slaves || []).forEach(e => {
      if (e.reachable) cardDetect[e.address] = new Set(e.occupied_slots || []);
    });
    if (currentView === 'portgrid') renderPortGrid();
  } catch (e) {}
}

/* Fresh scan: drives the mux address lines and cuts the active sim for ~1 ms.
 * Operator-triggered only, never on a timer. */
async function rescanCards(addr) {
  if (!addr) return;
  try {
    const r = await api('POST', `/api/v1/slaves/${addr}/cards`);
    if (r && r.occupied_slots) cardDetect[Number(addr)] = new Set(r.occupied_slots);
    if (currentView === 'portgrid') renderPortGrid();
  } catch (e) {}
}
async function refreshAll() {
  const addrs = Object.keys(slaves).map(Number);
  await Promise.all(addrs.map(async (addr) => {
    try {
      const r = await api('GET', `/api/v1/slaves/${addr}/ping`);
      slaves[addr] = r;
      renderCard(addr);
    } catch (e) {}
  }));
}

async function fetchSystemInfo() {
  try {
    const d = await api('GET', '/api/v1/system');
    $('sysCpu').textContent = d.cpu_freq_mhz || '--';

    const total = d.heap_total_bytes || 0, free = d.heap_free_bytes || 0, used = total - free;
    const pct = total > 0 ? Math.round((used / total) * 100) : 0;
    $('sysRamUsed').textContent = Math.round(used / 1024);
    $('sysRamTotal').textContent = Math.round(total / 1024);
    $('sysRamBar').style.width = pct + '%';
    $('sysRamPct').textContent = pct + '%';

    $('sysFlashUsed').textContent = Math.round((d.sketch_size_bytes || 0) / 1024);
    $('sysFlashTotal').textContent = Math.round((d.flash_size_bytes || 0) / 1024);

    const up = d.uptime_seconds || 0, h = Math.floor(up / 3600), m = Math.floor((up % 3600) / 60), s = up % 60;
    $('sysUptime').textContent = h > 0 ? `${h}h ${m}m ${s}s` : m > 0 ? `${m}m ${s}s` : `${s}s`;

    $('sysChip').textContent = d.chip_model || '--';
    $('sysIp').textContent = d.ip_address || '--';
  } catch (e) {}
}

function renderGrid() {
  const grid = $('grid'), empty = $('emptyMsg');
  const addrs = Object.keys(slaves).map(Number).sort((a, b) => a - b);

  if (addrs.length === 0) { grid.innerHTML = ''; empty.classList.remove('hidden'); return; }
  empty.classList.add('hidden');

  grid.innerHTML = '';
  addrs.forEach(addr => {
    const div = document.createElement('div');
    div.id = `card-${addr}`;
    grid.appendChild(div);
    renderCard(addr);
  });
}

function renderCard(addr) {
  const s = slaves[addr];
  if (!s) return;
  let el = $(`card-${addr}`);
  if (!el) { renderGrid(); return; }

  const mcuOk = !!s.online, modemOk = !!s.modem_online;
  const simOk = !!s.sim_present;
  const netOk = !!s.network_registered;
  const sig = s.signal || 0;

  let border, bg;
  if (!mcuOk) { border = 'border-red-500/40'; bg = 'bg-red-500/5'; }
  else if (modemOk && simOk && netOk) { border = 'border-green-500/40'; bg = 'bg-green-500/5'; }
  else { border = 'border-yellow-500/40'; bg = 'bg-yellow-500/5'; }

  const pill = (ok, label) => ok
    ? `<span class="inline-flex items-center gap-1 text-xs px-1.5 py-0.5 rounded bg-green-900/40 text-green-400"><span class="w-1 h-1 rounded-full bg-green-400"></span>${label}</span>`
    : `<span class="inline-flex items-center gap-1 text-xs px-1.5 py-0.5 rounded bg-red-900/40 text-red-400"><span class="w-1 h-1 rounded-full bg-red-400"></span>${label}</span>`;

  const sigBar = Math.min(Math.round((sig / 31) * 5), 5);
  const sigBars = Array.from({ length: 5 }, (_, i) =>
    `<span class="w-1 ${i < sigBar ? 'bg-green-400' : 'bg-gray-700'}" style="height:${4 + i * 3}px; border-radius:1px;"></span>`
  ).join('');

  el.innerHTML = `
    <div class="border ${border} ${bg} rounded-lg p-4 cursor-pointer hover:border-blue-500/60 transition group" onclick="openPanel(${addr})">
      <div class="flex items-center justify-between mb-3">
        <span class="font-mono text-sm font-semibold text-gray-200">Slave #${String(addr).padStart(2, '0')}</span>
        <div class="flex items-end gap-0.5">${sigBars}</div>
      </div>
      <div class="flex flex-wrap gap-1.5">
        ${pill(mcuOk, 'MCU')} ${pill(modemOk, 'Modem')} ${pill(simOk, 'SIM')} ${pill(netOk, 'Net')}
      </div>
      ${s.operator_name ? `<div class="mt-2 text-xs text-gray-500">${esc(s.operator_name)}</div>` : ''}
    </div>`;
}

function renderPortGrid() {
  const container = $('portGrid');
  let html = '';

  for (let port = 1; port <= MAX_SLAVES; port++) {
    html += `<div class="port-label" style="grid-column:1; grid-row:${port + 1};">P${port}</div>`;
    const s = slaves[port];
    const activeSlot = s ? (s.slot || 1) : 0;
    const cards = cardDetect[port];

    for (let slot = 1; slot <= MAX_SLOTS; slot++) {
      let cls = 'port-cell empty', dataAttrs = '', label = '';
      const hasCard = cards ? cards.has(slot) : false;
      const isActive = s && slot === activeSlot;

      if (isActive && hasCard) {
        const mcuOk = !!s.online, modemOk = !!s.modem_online;
        const simOk = !!s.sim_present;
        const netOk = !!s.network_registered;

        cls = !mcuOk ? 'port-cell offline' : (modemOk && simOk && netOk) ? 'port-cell online' : 'port-cell partial';
        cls += ' active-slot';
        label = `P${port}`;
        dataAttrs = `data-addr="${port}" data-port="${port}" data-slot="${slot}" data-sig="${s.signal||0}" data-op="${esc(s.operator_name||'')}" data-mcu="${mcuOk?'ok':'fail'}" data-modem="${modemOk?'ok':'fail'}" data-sim="${simOk?1:0}" data-net="${netOk?1:0}" data-card="1"`;
      } else if (isActive && !hasCard) {
        cls = 'port-cell empty';
        label = `P${port}`;
      } else if (hasCard) {
        cls = 'port-cell inserted';
      }

      const click = isActive ? ` onclick="openPanel(${port})"` : '';
      html += `<div class="${cls}" style="grid-column:${slot+1}; grid-row:${port+1};" ${dataAttrs}${click}>${label}</div>`;
    }
  }

  html += `<div class="port-label" style="grid-column:1; grid-row:1;"></div>`;
  for (let slot = 1; slot <= MAX_SLOTS; slot++) {
    html += `<div class="port-col-label" style="grid-column:${slot+1}; grid-row:1;">S${slot}</div>`;
  }

  container.innerHTML = html;
}

function initPortGridTooltip() {
  const grid = $('portGrid'), tip = $('portGridTooltip');
  grid.addEventListener('mouseover', (e) => {
    /* Only cells that carry the data. An .inserted cell holds a card but is not
       the active slot, so it has no attributes and would render "undefined". */
    const cell = e.target.closest('.port-cell[data-port]');
    if (!cell) { tip.classList.remove('visible'); return; }
    const d = cell.dataset;
    tip.innerHTML = `<strong>Port ${d.port} / Slot ${d.slot}</strong><br>Signal: ${d.sig}/31 | MCU: ${d.mcu} | Modem: ${d.modem}<br>SIM: ${d.sim==='1'?'yes':'no'} | Net: ${d.net==='1'?'yes':'no'} | Card: ${d.card==='1'?'present':'absent'}${d.op ? ' | Op: ' + esc(d.op) : ''}`;
    tip.classList.add('visible');
  });
  grid.addEventListener('mousemove', (e) => { tip.style.left = (e.clientX+14)+'px'; tip.style.top = (e.clientY-10)+'px'; });
  grid.addEventListener('mouseleave', () => tip.classList.remove('visible'));
}

function setView(view) {
  currentView = view;
  const btns = { cards: 'viewCards', portgrid: 'viewPortGrid' };
  const containers = { cards: 'viewCardsContainer', portgrid: 'viewPortGridContainer' };
  const active = 'px-2.5 py-1 text-xs rounded bg-gray-700 text-white';
  const inactive = 'px-2.5 py-1 text-xs rounded text-gray-400';

  for (const [k, id] of Object.entries(btns)) $(id).className = k === view ? active : inactive;
  for (const [k, id] of Object.entries(containers)) $(id).classList.toggle('hidden', k !== view);
  if (view === 'portgrid') renderPortGrid();
}

function renderAll() {
  renderGrid();
  if (currentView === 'portgrid') renderPortGrid();
}

/* Every pane is emptied first. switchTab only toggles visibility, so without
   this the SMS list, AT output, log and status of the slave viewed before stay
   on screen under the new slave's title. */
function clearPanes() {
  ['smsList', 'atOutput', 'logOutput', 'portStatus'].forEach(id => {
    const el = $(id); if (el) el.innerHTML = '';
  });
}

function openPanel(addr) {
  panelAddr = addr;
  clearPanes();
  $('panelTitle').textContent = `Slave #${String(addr).padStart(2, '0')}`;
  $('overlay').classList.remove('hidden');
  $('panel').classList.add('open');
  switchTab('status');
  loadPortStatus();
}

function closePanel() {
  $('overlay').classList.add('hidden');
  $('panel').classList.remove('open');
  panelAddr = null;
  if (logAutoInterval) { clearInterval(logAutoInterval); logAutoInterval = null; }
  const cb = $('logAutoRefresh');
  if (cb) cb.checked = false;
}

function switchTab(tab) {
  document.querySelectorAll('.tab-btn').forEach(b => {
    const on = b.dataset.tab === tab;
    b.classList.toggle('border-blue-500', on);
    b.classList.toggle('text-blue-400', on);
    b.classList.toggle('border-transparent', !on);
    b.classList.toggle('text-gray-400', !on);
  });
  document.querySelectorAll('.tab-content').forEach(c => c.classList.add('hidden'));
  $(`tab-${tab}`).classList.remove('hidden');
  if (tab === 'log') loadLog();
}

async function loadPortStatus() {
  if (!panelAddr) return;
  const el = $('portStatusContent');
  el.textContent = 'Loading...';
  try {
    const r = await api('GET', `/api/v1/slaves/${panelAddr}/modem`);
    el.innerHTML = `<table class="w-full text-sm"><tbody class="divide-y divide-gray-800">
      ${row('Address', r.address)} ${row('Slot', r.slot)} ${row('Status', r.status)} ${row('Signal', r.signal)}
      ${row('SIM', r.sim_present ? 'Yes' : 'No')} ${row('Locked', r.sim_locked ? 'Yes' : 'No')}
      ${row('IMEI', r.imei)} ${row('ICCID', r.iccid)} ${row('IMSI', r.imsi)}
      ${row('Phone', r.phone_number)} ${row('Operator', r.operator_name)}
    </tbody></table>`;
    renderSlotGrid(r.slot || 1);
  } catch (e) { el.textContent = `Error: ${esc(e.message)}`; }
}

function renderSlotGrid(activeSlot) {
  const grid = $('slotGrid');
  grid.innerHTML = '';
  for (let i = 1; i <= MAX_SLOTS; i++) {
    const isActive = i === activeSlot;
    const btn = document.createElement('button');
    btn.textContent = i;
    btn.className = isActive
      ? 'h-8 rounded text-xs font-mono font-bold bg-blue-600 text-white ring-1 ring-blue-400'
      : 'h-8 rounded text-xs font-mono bg-gray-800 text-gray-400 hover:bg-gray-700 hover:text-white transition';
    btn.onclick = () => switchSlot(i);
    grid.appendChild(btn);
  }
}

async function switchSlot(slot) {
  if (!panelAddr) return;
  const result = $('slotSwitchResult');
  result.textContent = `Slot ${slot}...`; result.className = 'text-xs text-yellow-400';
  try {
    const r = await api('PUT', `/api/v1/slaves/${panelAddr}/slot`, { slot });
    result.textContent = `Slot ${r.slot} active`; result.className = 'text-xs text-green-400';
    renderSlotGrid(r.slot);
    setTimeout(loadPortStatus, 3000);
  } catch (e) { result.textContent = `Error: ${e.message}`; result.className = 'text-xs text-red-400'; }
}

async function loadSms() {
  if (!panelAddr) return;
  const el = $('smsList');
  el.innerHTML = '<p class="text-gray-500 text-xs">Loading...</p>';
  try {
    const r = await api('GET', `/api/v1/slaves/${panelAddr}/sms`);
    const warn = r.truncated ? `
      <div class="bg-yellow-900/40 border border-yellow-700 rounded p-3 text-xs space-y-2">
        <div class="text-yellow-300">List incomplete: the SIM is full and the modem's reply does not fit the slave's buffer.</div>
        <button onclick="deleteSms()" class="px-2 py-1 bg-yellow-700 hover:bg-yellow-600 rounded">
          Delete every message on the SIM
        </button>
      </div>` : '';
    if (!r.messages || r.messages.length === 0) {
      el.innerHTML = warn + '<p class="text-gray-500 text-xs">No messages.</p>';
      return;
    }
    el.innerHTML = warn + r.messages.map(s => `
      <div class="bg-gray-800/60 rounded p-3 text-xs space-y-1">
        <div class="flex justify-between"><span class="text-gray-400">From:</span><span class="font-mono">${esc(s.from)}</span></div>
        <div class="flex justify-between"><span class="text-gray-400">Received:</span><span class="font-mono">${esc(s.timestamp)}</span></div>
        <div class="text-gray-200 mt-1">${esc(s.text)}</div>
      </div>`).join('');
  } catch (e) { el.innerHTML = `<p class="text-red-400 text-xs">Error: ${esc(e.message)}</p>`; }
}

async function deleteSms() {
  if (!panelAddr) return;
  if (!confirm('Every message on the SIM will be deleted. Continue?')) return;
  const el = $('smsList');
  el.innerHTML = '<p class="text-yellow-400 text-xs">Deleting (may take 10 s)...</p>';
  try {
    await api('DELETE', `/api/v1/slaves/${panelAddr}/sms`);
  } catch (e) { el.innerHTML = `<p class="text-red-400 text-xs">${esc(e.message)}</p>`; return; }
  loadSms();
}
window.deleteSms = deleteSms;

async function sendSms() {
  if (!panelAddr) return;
  const number = $('smsNumber').value.trim();
  const message = $('smsMessage').value.trim();
  const result = $('smsSendResult');
  if (!number || !message) { result.textContent = 'Number and message are required'; result.className = 'text-xs ml-2 text-red-400'; return; }
  result.textContent = 'Sending...'; result.className = 'text-xs ml-2 text-yellow-400';
  try {
    await api('POST', `/api/v1/slaves/${panelAddr}/sms`, { number, text: message });
    result.textContent = 'Sent'; result.className = 'text-xs ml-2 text-green-400';
  } catch (e) { result.textContent = `Error: ${e.message}`; result.className = 'text-xs ml-2 text-red-400'; }
}

async function sendAt() {
  if (!panelAddr) return;
  const cmd = $('atInput').value.trim();
  if (!cmd) return;
  const el = $('atResult');
  el.textContent = `> ${cmd} ...`; el.className = 'text-xs mb-3 block font-mono text-yellow-400';
  try {
    /* /at takes AT commands only; anything else is a slave command and goes to
       the unrestricted /command endpoint. */
    const isAt = /^at/i.test(cmd);
    const path = `/api/v1/slaves/${panelAddr}/${isAt ? 'at' : 'command'}`;
    const r = await api('POST', path, { command: cmd });
    el.textContent = `> ${cmd} -> ${(r.response || '(no reply)').replace(/[\r\n]+/g, ' ').trim()}`;
    el.className = 'text-xs mb-3 block font-mono text-green-400';
    loadLog();
  } catch (e) { el.textContent = `> ${cmd} -> ERROR: ${e.message}`; el.className = 'text-xs mb-3 block font-mono text-red-400'; }
  $('atInput').value = '';
}

async function loadLog() {
  if (!panelAddr) return;
  try {
    const r = await api('GET', `/api/v1/slaves/${panelAddr}/log`);
    const el = $('logOutput');
    el.textContent = r.log || '(empty)';
    el.scrollTop = el.scrollHeight;
  } catch (e) { $('logOutput').textContent = 'Error: ' + e.message; }
}

function toggleLogAuto() {
  if (logAutoInterval) { clearInterval(logAutoInterval); logAutoInterval = null; }
  if ($('logAutoRefresh').checked) { loadLog(); logAutoInterval = setInterval(loadLog, 2000); }
}

async function doReset() {
  if (!panelAddr) return;
  const result = $('resetResult');
  result.textContent = 'Resetting...'; result.className = 'text-xs ml-2 text-yellow-400';
  try {
    await api('POST', `/api/v1/slaves/${panelAddr}/reset`);
    result.textContent = 'Reset started'; result.className = 'text-xs ml-2 text-green-400';
  } catch (e) { result.textContent = `Error: ${e.message}`; result.className = 'text-xs ml-2 text-red-400'; }
}

async function openNetworkSettings() {
  $('netModal').classList.remove('hidden');
  try {
    const cfg = await api('GET', '/api/v1/network');
    $('netIp').value = cfg.ip_address || '';
    $('netGw').value = cfg.gateway || '';
    $('netSubnet').value = cfg.subnet_mask || '';
    $('netDns1').value = cfg.dns1 || '';
    $('netDns2').value = cfg.dns2 || '';
  } catch (e) {}
}

function closeNetworkSettings() { $('netModal').classList.add('hidden'); }

async function saveNetworkConfig() {
  const btn = $('netSaveBtn'), status = $('netStatus');
  btn.disabled = true; btn.textContent = 'Saving...'; status.textContent = '';

  const body = {
    ip_address: $('netIp').value.trim(),
    gateway: $('netGw').value.trim(),
    subnet_mask: $('netSubnet').value.trim(),
    dns1: $('netDns1').value.trim(),
    dns2: $('netDns2').value.trim()
  };

  const ipRe = /^\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}$/;
  if (!ipRe.test(body.ip_address) || !ipRe.test(body.gateway) || !ipRe.test(body.subnet_mask)) {
    status.textContent = 'Error: invalid IP format'; status.className = 'text-red-400 text-xs mt-2';
    btn.disabled = false; btn.textContent = 'Save and restart';
    return;
  }

  try {
    /* 202: the device stored the config and is rebooting, so this connection is
       about to drop. Follow it to the new address rather than waiting. */
    await api('PUT', '/api/v1/network', body);
    status.textContent = 'Saved. Restarting...'; status.className = 'text-green-400 text-xs mt-2';
    setTimeout(() => { window.location.href = 'http://' + body.ip_address; }, 5000);
  } catch (e) {
    /* 500 config_write_failed is an answer, not a lost connection: the device
       returned it before rebooting and is still on its old address. Only a
       request that never came back means it may be restarting. */
    if (e.status) {
      status.textContent = `Error: ${e.message}`; status.className = 'text-red-400 text-xs mt-2';
      btn.disabled = false; btn.textContent = 'Save and restart';
      return;
    }
    status.textContent = 'Connection lost. It may already be restarting...'; status.className = 'text-yellow-400 text-xs mt-2';
    setTimeout(() => { window.location.href = 'http://' + body.ip_address; }, 5000);
  }
}

document.addEventListener('DOMContentLoaded', () => {
  $('tabBar').addEventListener('click', e => {
    const btn = e.target.closest('.tab-btn');
    if (btn) switchTab(btn.dataset.tab);
  });

  initPortGridTooltip();

  setConn(true);
  pollSlaves().then(() => { fetchAllSlots(); fetchCardDetect(); });
  setInterval(pollSlaves, 10000);
  /* 15 s, not 1 s: this path only reads the slave's cached mask now. When a
     card is inserted or removed the operator refreshes with rescanCards(). */
  setInterval(fetchCardDetect, 15000);

  fetchSystemInfo();
  setInterval(fetchSystemInfo, 5000);
});
