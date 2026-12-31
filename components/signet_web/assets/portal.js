'use strict';
(function () {
  const $ = (id) => document.getElementById(id);
  const banner = $('banner');
  let saved = null;
  let pollTimer = null;
  let pollInFlight = false;
  let loginVisible = false;
  let normalMode = false;
  let statusTimer = null;
  const CONSOLE_MAX_CHARS = 56 * 1024;
  const CONSOLE_POLL_MS = 750;
  const CONSOLE_FETCH_TIMEOUT_MS = 5000;
  const consoleEl = $('console-output');
  const consoleStatus = $('console-status');
  const consolePause = $('console-pause');
  let consoleCursor = null;
  let consolePaused = false;
  let consoleTimer = null;
  let consoleInFlight = false;
  let consoleController = null;
  let resetInProgress = false;
  let busyState = false;
  let wifiNetworks = [];
  const WIFI_SECURITY = [
    { value: 'open', label: 'Open (no security)' },
    { value: 'owe', label: 'OWE (enhanced open)' },
    { value: 'wpa2-psk', label: 'WPA2-Personal', needsPassword: true },
    { value: 'wpa3-psk', label: 'WPA3-Personal', needsPassword: true },
    { value: 'wpa2-enterprise', label: 'WPA2-Enterprise (802.1X)', needsPassword: true, needsIdentity: true },
    { value: 'wpa3-enterprise', label: 'WPA3-Enterprise (802.1X)', needsPassword: true, needsIdentity: true }
  ];
  const SETUP_AP_SECURITY = ['wpa2-psk', 'wpa2-wpa3-psk', 'wpa3-psk'];

  function isPrintableAscii(value) {
    return /^[\x20-\x7e]*$/.test(value);
  }
  function validateSetupApFields() {
    const ssid = $('setup_ap_ssid').value;
    if (ssid.length > 32 || !isPrintableAscii(ssid)) {
      return 'Setup AP SSID must be 0–32 printable ASCII characters (blank uses the automatic name).';
    }
    if (!SETUP_AP_SECURITY.includes($('setup_ap_security').value)) {
      return 'Choose a supported setup AP security mode (WPA2, WPA2/WPA3 transitional, or WPA3).';
    }
    const password = $('setup_ap_password').value;
    if (password !== '' && (password.length < 8 || password.length > 63 || !isPrintableAscii(password))) {
      return 'Setup AP password must be 8–63 printable ASCII characters, or leave it blank to keep the saved password.';
    }
    return '';
  }

  function securityDef(value) {
    return WIFI_SECURITY.find((s) => s.value === value) || WIFI_SECURITY[2];
  }
  function clampInteger(value, fallback, min, max) {
    return (typeof value === 'number' && Number.isInteger(value) &&
      value >= min && value <= max) ? value : fallback;
  }
  function parseIntegerInput(id, min, max) {
    const raw = $(id).value.trim();
    if (!/^[0-9]{1,6}$/.test(raw)) return null;
    const value = Number(raw);
    if (!Number.isSafeInteger(value) || value < min || value > max) return null;
    return value;
  }
  function newNetwork(ssid, security) {
    return {
      ssid: ssid || '',
      security: securityDef(security).value,
      identity: '',
      password: '',
      hasPassword: false,
      savedSsid: ''
    };
  }
  function loadNetworks(cfg) {
    if (Array.isArray(cfg.wifi_networks) && cfg.wifi_networks.length) {
      wifiNetworks = cfg.wifi_networks.map((net) => {
        const saved = net || {};
        return {
          ssid: saved.ssid || '',
          security: securityDef(saved.security).value,
          identity: saved.identity || '',
          password: '',
          hasPassword: !!saved.has_password,
          savedSsid: saved.ssid || ''
        };
      });
      return;
    }
    if (cfg.wifi_ssid) {
      wifiNetworks = [{
        ssid: cfg.wifi_ssid,
        security: cfg.has_wifi_password ? 'wpa2-psk' : 'open',
        identity: '',
        password: '',
        hasPassword: !!cfg.has_wifi_password,
        savedSsid: cfg.wifi_ssid
      }];
      return;
    }
    wifiNetworks = [newNetwork('', 'wpa2-psk')];
  }
  function networkPasswordPlaceholder(net, def) {
    if (!def.needsPassword) return 'Not used by this security mode';
    if (net.hasPassword && net.savedSsid === net.ssid) return 'Saved — leave blank to keep';
    if (def.needsIdentity) return '802.1X password (required)';
    return '8–63 characters (required)';
  }
  function syncNetworkCards() {
    const cards = document.querySelectorAll('#wifi-networks .network-card');
    cards.forEach((card, index) => {
      const net = wifiNetworks[index];
      if (!net) return;
      const def = securityDef(net.security);
      const ssid = card.querySelector('.net-ssid');
      const security = card.querySelector('.net-security');
      const identityRow = card.querySelector('.net-identity-row');
      const identity = card.querySelector('.net-identity');
      const password = card.querySelector('.net-password');
      const up = card.querySelector('.net-up');
      const down = card.querySelector('.net-down');
      const remove = card.querySelector('.net-remove');
      if (ssid) ssid.disabled = busyState;
      if (security) security.disabled = busyState;
      if (identityRow) identityRow.hidden = !def.needsIdentity;
      if (identity) {
        identity.disabled = busyState || !def.needsIdentity;
        identity.required = !!def.needsIdentity;
      }
      if (password) {
        password.disabled = busyState || !def.needsPassword;
        password.maxLength = def.needsIdentity ? 64 : 63;
        password.placeholder = networkPasswordPlaceholder(net, def);
      }
      if (up) up.disabled = busyState || index === 0;
      if (down) down.disabled = busyState || index >= wifiNetworks.length - 1;
      if (remove) remove.disabled = busyState || wifiNetworks.length <= 1;
    });
  }
  function renderWifiNetworks() {
    const container = $('wifi-networks');
    container.textContent = '';
    wifiNetworks.forEach((net, index) => {
      const card = document.createElement('div');
      card.className = 'network-card';

      const head = document.createElement('div');
      head.className = 'network-head';
      const title = document.createElement('span');
      title.className = 'network-title';
      title.textContent = 'Priority ' + (index + 1);
      const buttons = document.createElement('div');
      buttons.className = 'network-buttons';
      const makeButton = (cls, label) => {
        const b = document.createElement('button');
        b.type = 'button';
        b.className = 'secondary ' + cls;
        b.textContent = label;
        return b;
      };
      const up = makeButton('net-up', 'Up');
      const down = makeButton('net-down', 'Down');
      const remove = makeButton('net-remove', 'Remove');
      up.addEventListener('click', () => {
        if (index <= 0) return;
        [wifiNetworks[index - 1], wifiNetworks[index]] = [wifiNetworks[index], wifiNetworks[index - 1]];
        renderWifiNetworks();
      });
      down.addEventListener('click', () => {
        if (index >= wifiNetworks.length - 1) return;
        [wifiNetworks[index + 1], wifiNetworks[index]] = [wifiNetworks[index], wifiNetworks[index + 1]];
        renderWifiNetworks();
      });
      remove.addEventListener('click', () => {
        if (wifiNetworks.length <= 1) return;
        wifiNetworks.splice(index, 1);
        renderWifiNetworks();
      });
      buttons.append(up, down, remove);
      head.append(title, buttons);
      card.appendChild(head);

      const ssidLabel = document.createElement('label');
      ssidLabel.textContent = 'Network name (SSID)';
      const ssid = document.createElement('input');
      ssid.className = 'net-ssid';
      ssid.maxLength = 32;
      ssid.required = true;
      ssid.autocomplete = 'off';
      ssid.value = net.ssid;
      ssid.addEventListener('input', () => {
        net.ssid = ssid.value;
        syncNetworkCards();
      });
      card.append(ssidLabel, ssid);

      const secLabel = document.createElement('label');
      secLabel.textContent = 'Security';
      const sec = document.createElement('select');
      sec.className = 'net-security';
      WIFI_SECURITY.forEach((opt) => {
        const o = document.createElement('option');
        o.value = opt.value;
        o.textContent = opt.label;
        sec.appendChild(o);
      });
      sec.value = securityDef(net.security).value;
      sec.addEventListener('change', () => {
        net.security = sec.value;
        syncNetworkCards();
      });
      card.append(secLabel, sec);

      const identityRow = document.createElement('div');
      identityRow.className = 'net-identity-row';
      const identityLabel = document.createElement('label');
      identityLabel.textContent = '802.1X identity';
      const identity = document.createElement('input');
      identity.className = 'net-identity';
      identity.maxLength = 64;
      identity.autocomplete = 'off';
      identity.value = net.identity;
      identity.addEventListener('input', () => { net.identity = identity.value; });
      identityRow.append(identityLabel, identity);
      card.appendChild(identityRow);

      const passLabel = document.createElement('label');
      passLabel.textContent = 'Password';
      const pass = document.createElement('input');
      pass.className = 'net-password';
      pass.type = 'password';
      pass.autocomplete = 'new-password';
      pass.value = net.password;
      pass.addEventListener('input', () => { net.password = pass.value; });
      card.append(passLabel, pass);

      container.appendChild(card);
    });
    syncNetworkCards();
  }

  function say(text, kind) {
    banner.textContent = text;
    banner.className = 'banner' + (kind ? ' ' + kind : '');
  }
  function syncVpn() {
    const headscale = $('vpn_type').value === 'headscale';
    $('vpn_control_url').disabled = !headscale;
    $('vpn_control_url').required = headscale && $('vpn_enabled').checked;
    if (!headscale) $('vpn_control_url').value = '';
    const login = $('vpn_auth_mode').value === 'login';
    $('auth-key-row').hidden = login;
    $('vpn_auth_key').disabled = login;
    $('vpn_auth_key').placeholder = saved && saved.has_vpn_auth_key
      ? 'Saved — leave blank to keep' : 'Paste pre-authentication key';
    if (login) {
      $('vpn_auth_hint').textContent = (saved && saved.has_vpn_auth_key)
        ? 'Saving clears the saved auth key and uses browser login: Signet One shows a server login link to approve this device.'
        : 'No auth key is stored. Signet One fetches a server login link and shows it on this page for you to approve the device.';
    } else {
      $('vpn_auth_hint').textContent = 'Joins automatically with a pre-authentication key. Leave blank to keep the saved key; use a dedicated revocable key.';
    }
  }
  function syncDisplaySettings() {
    const brightness = $('led_brightness');
    const brightnessValue = $('led_brightness_value');
    const quietEnabled = $('quiet_enabled');
    const grace = $('quiet_grace_seconds');
    const graceField = $('quiet-grace-field');
    if (brightness && brightnessValue) {
      const raw = Number(brightness.value);
      const percent = Number.isFinite(raw)
        ? Math.min(100, Math.max(0, Math.round(raw))) : 15;
      brightnessValue.textContent = String(percent);
    }
    if (grace) {
      const quietOff = !!(quietEnabled && !quietEnabled.checked);
      grace.disabled = busyState || quietOff;
      grace.setAttribute('aria-disabled', (busyState || quietOff) ? 'true' : 'false');
      if (graceField) graceField.classList.toggle('is-disabled', quietOff);
    }
  }
  function busy(on) {
    busyState = on;
    document.querySelectorAll('#form button, #form input, #form select, #factory-reset').forEach((el) => {
      el.disabled = on;
    });
    if (!on) {
      syncVpn();
      syncDisplaySettings();
    }
    syncNetworkCards();
  }
  async function jsonRequest(path, options) {
    const opts = Object.assign({ cache: 'no-store' }, options || {});
    if ((opts.method || 'GET').toUpperCase() === 'POST') {
      const headers = Object.assign({}, opts.headers || {});
      const hasType = Object.keys(headers).some((k) => k.toLowerCase() === 'content-type');
      if (!hasType) headers['Content-Type'] = 'application/json';
      headers['X-Signet-Request'] = '1';
      opts.headers = headers;
    }
    const res = await fetch(path, opts);
    let data = {};
    try { data = await res.json(); } catch (e) { data = {}; }
    if (!res.ok) throw new Error(data.error || ('Request failed (' + res.status + ')'));
    return data;
  }
  function showConfig(cfg) {
    saved = cfg;
    $('version').textContent = cfg.firmware_version || $('version').textContent;
    loadNetworks(cfg);
    renderWifiNetworks();
    /* Preserved default hostname fallback; unchanged for DNS/ACME compatibility. */
    $('hostname').value = cfg.hostname || 'mira-one';
    $('setup_ap_ssid').value = cfg.setup_ap_ssid || '';
    $('setup_ap_security').value = SETUP_AP_SECURITY.includes(cfg.setup_ap_security)
      ? cfg.setup_ap_security : 'wpa2-psk';
    $('setup_ap_password').value = '';
    const hasSetupApPassword = !!cfg.has_setup_ap_password;
    $('setup_ap_password').placeholder = hasSetupApPassword
      ? 'Saved — leave blank to keep' : '8–63 printable characters';
    $('setup_ap_password_hint').textContent = hasSetupApPassword
      ? 'The saved setup AP password is never shown. Leave this blank to keep it; enter 8–63 printable ASCII characters to replace it.'
      : 'Enter 8–63 printable ASCII characters; leaving this blank keeps the default setup AP password.';
    $('vpn_enabled').checked = !!cfg.vpn_enabled;
    $('vpn_type').value = cfg.vpn_control_url ? 'headscale' : 'tailscale';
    $('vpn_control_url').value = cfg.vpn_control_url || '';
    $('vpn_auth_mode').value = (cfg.vpn_enabled && !cfg.has_vpn_auth_key) ? 'login' : 'key';
    $('vpn_auth_key').value = '';
    $('vpn_control_public_key').value = cfg.vpn_control_public_key || '';
    $('vpn_hostname').value = cfg.vpn_hostname || '';
    $('web_https').checked = cfg.web_https !== false;
    $('web_tailnet_only').checked = cfg.web_tailnet_only !== false;
    $('same_user_only').checked = !!cfg.same_user_only;
    const brightness = clampInteger(cfg.led_brightness, 15, 0, 100);
    const quietEnabled = cfg.quiet_enabled !== false;
    const quietGrace = clampInteger(cfg.quiet_grace_seconds, 60, 5, 86400);
    $('led_brightness').value = String(brightness);
    $('quiet_enabled').checked = quietEnabled;
    $('quiet_grace_seconds').value = String(quietGrace);
    syncVpn();
    syncDisplaySettings();
  }
  function setLoginLink(url) {
    const link = $('login-link');
    const safe = (typeof url === 'string' && /^https?:\/\//i.test(url) &&
      !/[\u0000-\u001f\u007f]/.test(url)) ? url : '';
    if (safe) {
      link.href = safe;
      link.textContent = safe;
      $('login-url-row').hidden = false;
      $('copy-login').disabled = false;
    } else {
      link.removeAttribute('href');
      link.textContent = '';
      $('login-url-row').hidden = true;
      $('copy-login').disabled = true;
    }
  }
  function stopPolling() {
    if (pollTimer) {
      clearInterval(pollTimer);
      pollTimer = null;
    }
  }
  function startPolling() {
    if (!pollTimer) pollTimer = setInterval(pollStatus, 2000);
  }
  function renderMode(s) {
    normalMode = !s.setup;
    $('mode-label').textContent = normalMode ? 'Tailnet settings' : 'Local setup';
    document.title = normalMode ? 'Signet One settings' : 'Signet One setup';
    $('setup-notice').hidden = normalMode;
    $('reset-normal').hidden = !normalMode;
    $('reset-setup').hidden = normalMode;
  }
  function renderNodeStatus(s) {
    const fqdn = s.fqdn || '';
    $('node-fqdn').textContent = fqdn || 'Not available yet';
    $('wifi-mac').textContent = s.wifi_mac || 'Not available yet';
    let line = 'Certificate: ' + (s.cert_status || 'disabled');
    if (s.cert_domain && s.cert_domain !== fqdn) line += ' · ' + s.cert_domain;
    if (s.cert_error) line += ' — ' + s.cert_error;
    $('cert-status').textContent = line;
    const row = $('https-link-row');
    const link = $('https-link');
    const httpsSafe = typeof s.https_url === 'string' && /^https:\/\//.test(s.https_url) &&
      !/[\u0000-\u001f\u007f]/.test(s.https_url);
    if (s.https && httpsSafe) {
      link.href = s.https_url;
      link.textContent = s.https_url;
      row.hidden = false;
    } else {
      link.removeAttribute('href');
      link.textContent = '';
      row.hidden = true;
    }
  }
  function applyStatus(s) {
    renderMode(s);
    renderNodeStatus(s);
    renderStatus(s);
  }
  function renderStatus(s) {
    const panel = $('login-panel');
    const url = s.login_url || '';
    const probe = !!s.login_probe;
    const vpn = s.vpn || '';
    const wifi = s.wifi || '';
    const active = probe || !!url || vpn === 'needs_login' || vpn === 'connected' || loginVisible;
    if (!active) {
      panel.hidden = true;
      stopPolling();
      return;
    }
    panel.hidden = false;
    if (vpn === 'connected' && (probe || loginVisible)) {
      setLoginLink('');
      $('login-status').textContent = 'Login complete. Wi-Fi and Tailscale are connected; Signet One is closing the setup access point and switching to normal mode.';
      stopPolling();
      return;
    }
    setLoginLink(url);
    let msg;
    if (vpn === 'error') {
      msg = 'VPN connection error. Check the control server settings and save again.';
    } else if (url) {
      msg = 'Open this link on an internet-connected device and approve Signet One. This page updates automatically.';
    } else if (wifi === 'error') {
      msg = 'Wi-Fi connection failed; Signet One is retrying. Check the network name and password and save again if needed.';
    } else if (wifi === 'connected') {
      msg = 'Wi-Fi connected. Waiting for the VPN control server to issue a login link…';
    } else {
      msg = 'Connecting to Wi-Fi and requesting a login link…';
    }
    $('login-status').textContent = msg;
  }
  async function pollStatus() {
    if (pollInFlight) return;
    pollInFlight = true;
    try {
      const status = await jsonRequest('/api/status');
      applyStatus(status);
    } catch (err) {
      if (!$('login-panel').hidden) {
        $('login-status').textContent = 'Waiting for Signet One… The setup access point closes after Wi-Fi and Tailscale connect; reconnect to Wi-Fi if it closed.';
      }
    } finally {
      pollInFlight = false;
    }
  }
  function setConsoleStatus(text) {
    consoleStatus.textContent = text;
  }
  function parseU32(value) {
    if (typeof value !== 'string' || !/^[0-9]{1,10}$/.test(value)) return null;
    const n = Number(value);
    return Number.isSafeInteger(n) && n <= 0xffffffff ? n : null;
  }
  function appendConsole(text) {
    if (!text) return;
    const nearBottom = consoleEl.scrollHeight - consoleEl.scrollTop - consoleEl.clientHeight < 32;
    const previousScroll = consoleEl.scrollTop;
    const combined = consoleEl.textContent + text;
    if (combined.length > CONSOLE_MAX_CHARS) {
      let cut = combined.length - CONSOLE_MAX_CHARS;
      const nl = combined.indexOf('\n', cut);
      if (nl >= 0 && nl - cut < 1024) cut = nl + 1;
      consoleEl.textContent = '[earlier console output truncated]\n' + combined.slice(cut);
    } else {
      consoleEl.textContent = combined;
    }
    if (nearBottom) consoleEl.scrollTop = consoleEl.scrollHeight;
    else consoleEl.scrollTop = previousScroll;
  }
  function applyConsoleResponse(res, text, sentAfter) {
    const next = parseU32(res.headers.get('X-Signet-Console-Cursor'));
    if (next === null) {
      setConsoleStatus('Console response had an invalid cursor; retrying…');
      return;
    }
    const droppedHeader = parseU32(res.headers.get('X-Signet-Console-Dropped'));
    const dropped = droppedHeader === null ? 0 : droppedHeader;
    const movedBack = sentAfter !== null && next !== sentAfter &&
      ((sentAfter - next) >>> 0) < 0x80000000;
    if (movedBack) {
      /* Cursor moved backwards: the device rebooted and restarted the ring. */
      consoleEl.textContent = '';
      appendConsole('[console reset: device restarted; reloaded retained output]\n');
      appendConsole(text || '');
    } else {
      if (sentAfter !== null && dropped > 0) {
        appendConsole('\n[console: ' + dropped + ' earlier bytes were overwritten before they could be read]\n');
      }
      appendConsole(text || '');
    }
    consoleCursor = next;
    if (consolePaused) setConsoleStatus('Paused. Log lines stay buffered on the device.');
    else if (document.hidden) setConsoleStatus('Paused while this tab is hidden.');
    else setConsoleStatus('Live (cursor ' + next + ').');
  }
  function consoleCanPoll() {
    return !resetInProgress && !consolePaused && !document.hidden;
  }
  function stopConsolePolling() {
    if (consoleTimer) {
      clearTimeout(consoleTimer);
      consoleTimer = null;
    }
  }
  function abortConsoleFetch() {
    if (consoleController) {
      const controller = consoleController;
      consoleController = null;
      controller.abort();
    }
  }
  function scheduleConsolePoll(delay) {
    stopConsolePolling();
    if (!consoleCanPoll()) return;
    consoleTimer = setTimeout(pollConsole, delay);
  }
  async function pollConsole() {
    consoleTimer = null;
    if (!consoleCanPoll()) return;
    if (consoleInFlight) {
      /* A poll is already running; keep a retry timer alive in case its
       * settlement callback is delayed, while its finally also reschedules. */
      scheduleConsolePoll(CONSOLE_POLL_MS);
      return;
    }
    consoleInFlight = true;
    const sentAfter = consoleCursor;
    const controller = new AbortController();
    consoleController = controller;
    let timedOut = false;
    const timeoutTimer = setTimeout(() => {
      timedOut = true;
      controller.abort();
    }, CONSOLE_FETCH_TIMEOUT_MS);
    try {
      const path = sentAfter === null ? '/api/console' : '/api/console?after=' + sentAfter;
      const res = await fetch(path, { cache: 'no-store', signal: controller.signal });
      if (!consoleCanPoll() || controller.signal.aborted) return;
      if (!res.ok) {
        let detail = '';
        try {
          const err = await res.json();
          detail = err && err.error ? ': ' + err.error : '';
        } catch (e) { detail = ''; }
        setConsoleStatus('Console request failed (' + res.status + ')' + detail + '; retrying…');
        return;
      }
      const text = await res.text();
      if (controller.signal.aborted) return;
      applyConsoleResponse(res, text, sentAfter);
    } catch (err) {
      if (!consoleCanPoll() || (!timedOut && controller.signal.aborted)) return;
      setConsoleStatus(timedOut ? 'Console request timed out; retrying…'
        : 'Console unavailable; retrying…');
    } finally {
      clearTimeout(timeoutTimer);
      if (consoleController === controller) consoleController = null;
      consoleInFlight = false;
      if (consoleCanPoll()) scheduleConsolePoll(CONSOLE_POLL_MS);
    }
  }
  async function load() {
    busy(true);
    try {
      const status = await jsonRequest('/api/status');
      const cfg = await jsonRequest('/api/config');
      cfg.firmware_version = status.version;
      showConfig(cfg);
      applyStatus(status);
      say(normalMode ? 'Connected to Signet One over the tailnet.' : 'Connected to Signet One setup.', 'ok');
      if (!$('login-panel').hidden && status.vpn !== 'connected') startPolling();
      if (!statusTimer) statusTimer = setInterval(pollStatus, 5000);
    } catch (err) {
      say(err.message || 'Could not load configuration.', 'error');
    } finally {
      busy(false);
    }
  }
  $('scan').addEventListener('click', async () => {
    busy(true);
    say('Scanning nearby networks…');
    try {
      const data = await jsonRequest('/api/scan', { method: 'POST' });
      const list = $('scan-list');
      list.textContent = '';
      (data.networks || []).forEach((net) => {
        const li = document.createElement('li');
        const b = document.createElement('button');
        b.type = 'button';
        b.className = 'secondary';
        const a = document.createElement('span'); a.textContent = net.ssid;
        const r = document.createElement('span'); r.textContent = net.rssi + ' dBm';
        b.append(a, r);
        b.addEventListener('click', () => {
          const security = securityDef(net.security).value;
          const existing = wifiNetworks.find((n) => n.ssid === net.ssid);
          if (existing) {
            existing.security = security;
          } else {
            const blank = wifiNetworks.find((n) => n.ssid === '');
            if (blank) {
              blank.ssid = net.ssid;
              blank.security = security;
            } else if (wifiNetworks.length < 8) {
              wifiNetworks.push(newNetwork(net.ssid, security));
            } else {
              say('Maximum of 8 Wi-Fi networks.', 'error');
              return;
            }
          }
          renderWifiNetworks();
          list.hidden = true;
          say('Added network. Enter credentials if needed.', 'ok');
        });
        li.appendChild(b); list.appendChild(li);
      });
      list.hidden = false;
      say((data.networks || []).length ? 'Select your network.' : 'No networks found.', 'ok');
    } catch (err) {
      say(err.message || 'Scan failed.', 'error');
    } finally {
      busy(false);
    }
  });
  $('add-network').addEventListener('click', () => {
    if (wifiNetworks.length >= 8) {
      say('Maximum of 8 Wi-Fi networks.', 'error');
      return;
    }
    wifiNetworks.push(newNetwork('', 'wpa2-psk'));
    renderWifiNetworks();
  });
  $('vpn_type').addEventListener('change', syncVpn);
  $('vpn_enabled').addEventListener('change', syncVpn);
  $('vpn_auth_mode').addEventListener('change', syncVpn);
  $('led_brightness').addEventListener('input', syncDisplaySettings);
  $('quiet_enabled').addEventListener('change', syncDisplaySettings);
  $('form').addEventListener('submit', async (ev) => {
    ev.preventDefault();
    const vpnEnabled = $('vpn_enabled').checked;
    const loginMode = $('vpn_auth_mode').value === 'login';
    const enteredKey = $('vpn_auth_key').value;
    if (vpnEnabled && !loginMode && enteredKey === '' && !(saved && saved.has_vpn_auth_key)) {
      say('Enter a pre-authentication key or choose Browser login.', 'error');
      return;
    }
    if (!wifiNetworks.length) {
      say('Add at least one Wi-Fi network.', 'error');
      return;
    }
    const seenSsids = new Set();
    for (const net of wifiNetworks) {
      const def = securityDef(net.security);
      if (!net.ssid) {
        say('Enter a network name for every Wi-Fi entry.', 'error');
        return;
      }
      if (seenSsids.has(net.ssid)) {
        say('Each Wi-Fi network may appear only once.', 'error');
        return;
      }
      seenSsids.add(net.ssid);
      if (def.needsIdentity && !net.identity) {
        say('Enter the 802.1X identity for ' + net.ssid + '.', 'error');
        return;
      }
      if (def.needsPassword && !net.password && !(net.hasPassword && net.savedSsid === net.ssid)) {
        say('Enter the Wi-Fi password for ' + net.ssid + '.', 'error');
        return;
      }
    }
    const apError = validateSetupApFields();
    if (apError) {
      say(apError, 'error');
      return;
    }
    const brightness = parseIntegerInput('led_brightness', 0, 100);
    if (brightness === null) {
      say('LED brightness must be a whole number from 0 to 100.', 'error');
      return;
    }
    const quietEnabled = $('quiet_enabled').checked;
    const quietGrace = parseIntegerInput('quiet_grace_seconds', 5, 86400);
    if (quietGrace === null) {
      say('Quiet grace period must be a whole number from 5 to 86400 seconds.', 'error');
      return;
    }
    const apPassword = $('setup_ap_password').value;
    busy(true);
    const wifiPayload = wifiNetworks.map((net) => {
      const def = securityDef(net.security);
      const item = { ssid: net.ssid, security: def.value };
      if (def.needsIdentity) item.identity = net.identity;
      if (def.needsPassword && net.password !== '') item.password = net.password;
      return item;
    });
    const payload = {
      wifi_networks: wifiPayload,
      hostname: $('hostname').value,
      setup_ap_ssid: $('setup_ap_ssid').value,
      setup_ap_security: $('setup_ap_security').value,
      vpn_enabled: vpnEnabled,
      vpn_control_url: $('vpn_type').value === 'headscale' ? $('vpn_control_url').value : '',
      vpn_control_public_key: $('vpn_control_public_key').value,
      vpn_hostname: $('vpn_hostname').value,
      web_https: $('web_https').checked,
      web_tailnet_only: $('web_tailnet_only').checked,
      same_user_only: $('same_user_only').checked,
      led_brightness: brightness,
      quiet_enabled: quietEnabled,
      quiet_grace_seconds: quietGrace
    };
    if (vpnEnabled) {
      if (loginMode) {
        payload.vpn_auth_key = null; /* clear any saved key for browser login */
      } else if (enteredKey !== '') {
        payload.vpn_auth_key = enteredKey;
      }
    }
    if (apPassword !== '') {
      payload.setup_ap_password = apPassword;
    }
    try {
      const data = await jsonRequest('/api/config', {
        method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(payload)
      });
      if (data.login) {
        saved.has_vpn_auth_key = false;
        saved.vpn_enabled = vpnEnabled;
        loginVisible = true;
        $('login-panel').hidden = false;
        setLoginLink('');
        $('login-status').textContent = 'Saved. Connecting to Wi-Fi and requesting a login link; the setup access point stays open until Wi-Fi and Tailscale are connected…';
        say('Saved. Connecting to Wi-Fi and requesting a login link; the setup access point stays open until Wi-Fi and Tailscale are connected.', 'ok');
        startPolling();
      } else if (data.setup_login) {
        loginVisible = false;
        stopPolling();
        say('Saved. Browser login selected; Signet One is rebooting into the local setup access point to show the login link.', 'ok');
      } else {
        loginVisible = false;
        stopPolling();
        say(normalMode ? 'Saved. Signet One is rebooting.' : 'Saved. Connecting to Wi-Fi and Tailscale when enabled; the setup access point stays open until Wi-Fi is connected and Tailscale is connected or disabled.', 'ok');
      }
    } catch (err) {
      say(err.message || 'Save failed.', 'error');
    } finally {
      busy(false);
    }
  });
  $('copy-login').addEventListener('click', async () => {
    const url = $('login-link').getAttribute('href') || '';
    if (!url) return;
    try {
      if (navigator.clipboard && window.isSecureContext) {
        await navigator.clipboard.writeText(url);
      } else {
        const ta = document.createElement('textarea');
        ta.value = url;
        ta.style.position = 'fixed';
        ta.style.opacity = '0';
        document.body.appendChild(ta);
        ta.select();
        const ok = document.execCommand('copy');
        ta.remove();
        if (!ok) throw new Error('copy failed');
      }
      $('copy-login').textContent = 'Copied';
      setTimeout(() => { $('copy-login').textContent = 'Copy login link'; }, 1500);
    } catch (err) {
      $('login-status').textContent = 'Select and copy the link above manually.';
    }
  });
  async function requestFactoryReset() {
    if (!normalMode) return;
    const ok = window.confirm('Factory reset Signet One? This permanently erases all configuration, Wi-Fi and VPN credentials, certificates, and setup AP settings, then reboots into the default setup access point. This cannot be undone.');
    if (!ok) return;
    const typed = window.prompt('Type FACTORY-RESET to confirm permanent factory reset.');
    if (typed !== 'FACTORY-RESET') return;
    resetInProgress = true;
    stopConsolePolling();
    abortConsoleFetch();
    busy(true);
    say('Factory resetting: erasing all settings and rebooting into the default setup access point…', 'ok');
    try {
      await jsonRequest('/api/factory-reset', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ confirm: 'factory-reset' })
      });
      say('Factory reset confirmed. Signet One is erasing all NVS data and rebooting into the default setup access point. This page will disconnect.', 'ok');
      stopPolling();
      stopConsolePolling();
      abortConsoleFetch();
    } catch (err) {
      resetInProgress = false;
      say(err.message || 'Factory reset failed.', 'error');
      busy(false);
      scheduleConsolePoll(0);
    }
  }
  $('factory-reset').addEventListener('click', requestFactoryReset);
  $('reboot').addEventListener('click', async () => {
    if (!window.confirm(normalMode ? 'Reboot Signet One without saving?' : 'Reboot without saving?')) return;
    busy(true);
    try {
      await jsonRequest('/api/reboot', { method: 'POST' });
      say(normalMode ? 'Rebooting. The HTTPS page will disconnect.' : 'Rebooting. The setup access point will close.', 'ok');
    } catch (err) {
      say(err.message || 'Reboot failed.', 'error');
      busy(false);
    }
  });
  consolePause.addEventListener('click', () => {
    consolePaused = !consolePaused;
    consolePause.textContent = consolePaused ? 'Resume' : 'Pause';
    if (consolePaused) {
      stopConsolePolling();
      abortConsoleFetch();
      setConsoleStatus('Paused. Log lines stay buffered on the device.');
    } else {
      setConsoleStatus('Resuming console…');
      scheduleConsolePoll(0);
    }
  });
  $('console-clear').addEventListener('click', () => {
    consoleEl.textContent = '';
    setConsoleStatus('View cleared; console cursor kept.');
  });
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) {
      stopConsolePolling();
      abortConsoleFetch();
      if (!consolePaused) setConsoleStatus('Paused while this tab is hidden.');
    } else if (!consolePaused && !resetInProgress) {
      setConsoleStatus('Resuming console…');
      scheduleConsolePoll(0);
    }
  });
  load();
  scheduleConsolePoll(0);
})();
