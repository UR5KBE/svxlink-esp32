/* OpenSVX web UI */
"use strict";

const $ = (id) => document.getElementById(id);

const state = {
  statusTimer: null,
  config: null,
  boards: [],
};

const gpioNames = [
  "ptt", "sql", "rx_led", "tx_led",
  "i2s_bck", "i2s_ws", "i2s_dout", "i2s_din", "i2s_mclk",
  "i2c_sda", "i2c_scl", "trx_tx", "trx_rx", "trx_hl", "trx_pd",
  "boot", "dac_out", "adc_in", "phys_ptt1", "phys_ptt2", "pixels",
  "hw_ver0", "hw_ver1",
];
const validGpioPins = [
  0, 1, 2, 3, 4, 5, 12, 13, 14, 15, 16, 17, 18, 19,
  21, 22, 23, 25, 26, 27, 32, 33, 34, 35, 36, 37, 38, 39,
];
const ctcssTones = [
  "67.0", "71.9", "74.4", "77.0", "79.7", "82.5", "85.4", "88.5",
  "91.5", "94.8", "97.4", "100.0", "103.5", "107.2", "110.9", "114.8",
  "118.8", "123.0", "127.3", "131.8", "136.5", "141.3", "146.2", "151.4",
  "156.7", "162.2", "167.9", "173.8", "179.9", "186.2", "192.8", "203.5",
  "210.7", "218.1", "225.7", "233.6", "241.8", "250.3",
];

/* ------------------------------------------------------------------ */
/* HTTP helpers                                                        */
/* ------------------------------------------------------------------ */

async function api(path, options = {}) {
  const opts = {
    credentials: "same-origin",
    headers: { "X-OSVX-Request": "1" },
    ...options,
  };
  if (opts.body && typeof opts.body !== "string" && !(opts.body instanceof Blob)) {
    opts.headers["Content-Type"] = "application/json";
    opts.body = JSON.stringify(opts.body);
  }
  const res = await fetch(path, opts);
  let data = null;
  const text = await res.text();
  if (text) {
    try { data = JSON.parse(text); } catch (_) { data = { error: text }; }
  }
  if (!res.ok) {
    const err = new Error((data && data.error) || `HTTP ${res.status}`);
    err.status = res.status;
    throw err;
  }
  return data;
}

/* ------------------------------------------------------------------ */
/* Login                                                               */
/* ------------------------------------------------------------------ */

function showLogin() {
  $("login").classList.remove("hidden");
  $("app").classList.add("hidden");
  $("login-pass").focus();
}

function showApp() {
  $("login").classList.add("hidden");
  $("app").classList.remove("hidden");
  startStatus();
  loadConfig();
}

$("login-form").addEventListener("submit", async (e) => {
  e.preventDefault();
  $("login-error").textContent = "";
  try {
    const data = await api("/api/login", {
      method: "POST",
      body: { user: $("login-user").value.trim(), pass: $("login-pass").value },
    });
    $("login-pass").value = "";
    showApp();
    if (data && data.default_password) {
      $("default-pass-warn").classList.remove("hidden");
    }
  } catch (err) {
    $("login-error").textContent =
      err.status === 401 ? "Невірний користувач або пароль" : err.message;
  }
});

$("logout").addEventListener("click", async () => {
  try { await api("/api/logout", { method: "POST" }); } catch (_) { /* ignore */ }
  stopStatus();
  showLogin();
});

/* ------------------------------------------------------------------ */
/* Tabs                                                                */
/* ------------------------------------------------------------------ */

document.querySelectorAll(".tab[data-tab]").forEach((btn) => {
  btn.addEventListener("click", () => {
    document.querySelectorAll(".tab[data-tab]").forEach((b) =>
      b.classList.toggle("active", b === btn));
    ["status", "config", "update", "account"].forEach((name) => {
      $("tab-" + name).classList.toggle("hidden", name !== btn.dataset.tab);
    });
  });
});

/* ------------------------------------------------------------------ */
/* Status                                                              */
/* ------------------------------------------------------------------ */

function fmtUptime(sec) {
  sec = Math.floor(sec || 0);
  const d = Math.floor(sec / 86400);
  const h = Math.floor((sec % 86400) / 3600);
  const m = Math.floor((sec % 3600) / 60);
  const s = sec % 60;
  if (d > 0) return `${d} д ${h} год ${m} хв`;
  if (h > 0) return `${h} год ${m} хв`;
  return `${m} хв ${s} с`;
}

function fmtBytes(n) {
  n = Number(n) || 0;
  if (n > 1024 * 1024) return (n / 1048576).toFixed(1) + " МБ";
  if (n > 1024) return (n / 1024).toFixed(1) + " КБ";
  return n + " Б";
}

function fmtHz(hz) {
  if (!hz) return "—";
  return (hz / 1000000).toFixed(4) + " МГц";
}

async function refreshStatus() {
  let st;
  try {
    st = await api("/api/status");
  } catch (err) {
    if (err.status === 401) {
      stopStatus();
      showLogin();
    } else {
      $("status-error").classList.remove("hidden");
    }
    return false;
  }

  $("status-error").classList.add("hidden");
  const cfg = st.config || {};
  const rf = st.reflector || {};
  const wifi = st.wifi || {};
  const radio = st.radio || {};

  $("version").textContent = st.firmware ? "v" + st.firmware : "";
  $("st-callsign").textContent = cfg.callsign || "—";
  $("st-reflector").textContent = cfg.server ?
    `${cfg.server}:${cfg.port}` : "не налаштовано";
  const reflectorStates = {
    idle: "Немає з'єднання",
    connecting: "Підключення…",
    proto: "Узгодження протоколу…",
    auth: "Авторизація…",
  };
  $("st-state").textContent = rf.connected && rf.authenticated ? "Авторизовано" :
    (rf.state === "ready" ? "Немає з'єднання" :
      (reflectorStates[rf.state] || rf.state || "—"));
  $("st-tg").textContent = rf.tg ?? "—";
  $("st-nodes").textContent = rf.nodes != null ? rf.nodes : "—";
  $("st-talker").textContent = rf.talker || "—";

  $("st-wifi").textContent = wifi.ap ? "точка доступу" :
    (wifi.connected ? "підключено" : "немає зв'язку");
  $("st-ssid").textContent = wifi.ssid || "—";
  $("st-ip").textContent = wifi.ip || "—";
  $("st-rssi").textContent = wifi.connected ? `${wifi.rssi} dBm` : "—";
  $("st-board").textContent = st.board_variant || cfg.board || "—";
  $("st-sa818").textContent = st.sa818 ? "відповідає" : "не відповідає";
  $("st-sql").textContent = radio.sql_gpio >= 0 ?
    `GPIO${radio.sql_gpio}: ${radio.sql_open ? "відкритий" : "закритий"}` : "не задано";
  $("st-ptt").textContent = radio.ptt_gpio >= 0 ?
    `GPIO${radio.ptt_gpio}: ${radio.ptt_active ? "активний" : "вимкнений"}` : "не задано";
  $("st-local-audio").textContent = radio.local_audio ? "відправляється" : "не відправляється";
  $("st-local-frames").textContent = radio.local_frames_sent ?? "—";
  $("st-local-dropped").textContent = radio.local_frames_dropped ?? "—";
  $("st-local-level").textContent =
    radio.local_audio_peak != null && radio.local_audio_avg_abs != null ?
      `${radio.local_audio_peak} / ${radio.local_audio_avg_abs}` : "—";
  $("st-local-send-errors").textContent = radio.local_send_errors ?? "—";
  $("st-local-encode-errors").textContent = radio.local_encode_errors ?? "—";
  $("st-adc-errors").textContent = radio.adc_read_errors ?? "—";
  $("st-remote-packets").textContent = radio.remote_packets_received ?? "—";
  $("st-remote-dropped").textContent = radio.remote_packets_dropped ?? "—";
  $("st-remote-frames").textContent = radio.remote_frames_decoded ?? "—";
  $("st-decode-errors").textContent = radio.remote_decode_errors ?? "—";
  $("st-playback-dropped").textContent = radio.playback_samples_dropped ?? "—";

  $("st-uptime").textContent = fmtUptime(st.uptime);
  $("st-heap").textContent = fmtBytes(st.heap);
  $("st-fw").textContent = st.firmware || "—";
  const resetReasons = {
    1: "увімкнення живлення", 2: "зовнішній сигнал",
    3: "програмний перезапуск", 4: "помилка (panic)",
    5: "сторожовий таймер", 6: "сторожовий таймер задачі",
    7: "інший сторожовий таймер", 8: "вихід з глибокого сну",
    9: "просадка живлення", 10: "SDIO",
  };
  $("st-reset").textContent = resetReasons[st.reset_reason] || `код ${st.reset_reason}`;

  $("default-pass-warn").classList.toggle("hidden", !st.default_password);
  return true;
}

function startStatus() {
  stopStatus();
  refreshStatus();
  state.statusTimer = setInterval(refreshStatus, 3000);
}

function stopStatus() {
  if (state.statusTimer) {
    clearInterval(state.statusTimer);
    state.statusTimer = null;
  }
}

/* ------------------------------------------------------------------ */
/* Config                                                              */
/* ------------------------------------------------------------------ */

function num(id, value) { $(id).value = value == null ? "" : value; }
function setText(id, value) { $(id).value = value == null ? "" : value; }

function fillGpioSelects(gpio = {}) {
  gpioNames.forEach((name) => {
    const sel = $("gpio-" + name);
    sel.replaceChildren(new Option("Профіль плати", "-1"));
    for (const pin of validGpioPins) {
      sel.add(new Option(`GPIO ${pin}`, String(pin)));
    }
    const value = Number.isInteger(gpio[name]) ? gpio[name] : -1;
    sel.value = String(validGpioPins.includes(value) ? value : -1);
  });
}

function fillBoards(boards, current) {
  const sel = $("cfg-board");
  sel.innerHTML = "";
  (boards || []).forEach((b) => {
    const opt = document.createElement("option");
    opt.value = b.name;
    opt.textContent = b.variant + " (" + b.name + ")";
    sel.appendChild(opt);
  });
  const auto = document.createElement("option");
  auto.value = "auto";
  auto.textContent = "Автовизначення";
  sel.appendChild(auto);
  if (current) {
    let found = false;
    for (const opt of sel.options) {
      if (opt.value === current) found = true;
    }
    if (!found) {
      const opt = document.createElement("option");
      opt.value = current;
      opt.textContent = current;
      sel.appendChild(opt);
    }
    sel.value = current;
  }
}

function fillCtcssSelects() {
  for (const id of ["cfg-ctcss-tx", "cfg-ctcss-rx"]) {
    const select = $(id);
    select.replaceChildren(new Option("Вимкнено", "0"));
    ctcssTones.forEach((tone, index) => {
      select.add(new Option(`${tone} Гц`, String(index + 1)));
    });
  }
}

async function loadConfig() {
  let data;
  try {
    data = await api("/api/config");
  } catch (_) {
    return;
  }
  const cfg = data.config || {};
  state.config = cfg;
  state.boards = data.boards || [];

  fillBoards(state.boards, cfg.board);
  setText("cfg-callsign", cfg.callsign);
  setText("cfg-auth-key", "");
  setText("cfg-server", cfg.server);
  num("cfg-port", cfg.port);
  num("cfg-tg", cfg.tg);

  const mon = cfg.monitor || [];
  setText("cfg-monitor", mon.join(", "));

  const node = cfg.node || {};
  setText("cfg-node-name", node.name);
  setText("cfg-qth", node.qth);

  const wifi = cfg.wifi || {};
  setText("cfg-wifi-ssid", wifi.ssid);
  setText("cfg-wifi-pass", "");
  $("cfg-wifi-open").checked = !!wifi.open;
  $("cfg-wifi-pass").placeholder = wifi.pass_set ? "(без змін)" : "";
  $("cfg-wifi-pass").disabled = !!wifi.open;

  const ap = cfg.ap || {};
  setText("cfg-ap-ssid", ap.ssid);
  setText("cfg-ap-pass", ap.pass);
  $("cfg-ap-fallback").checked = !!ap.fallback;
  fillGpioSelects(cfg.gpio);

  num("cfg-volume", cfg.volume);
  $("cfg-dtmf").checked = !!cfg.dtmf_enable;

  const trx = cfg.trx || {};
  fillCtcssSelects();
  num("cfg-rx", trx.rx_hz ? (trx.rx_hz / 1000000).toFixed(4) : "");
  num("cfg-tx", trx.tx_hz ? (trx.tx_hz / 1000000).toFixed(4) : "");
  $("cfg-bw").value = String(trx.bw || 0);
  num("cfg-squelch", trx.squelch);
  num("cfg-ctcss-tx", trx.ctcss_tx);
  num("cfg-ctcss-rx", trx.ctcss_rx);

  const disp = cfg.display || {};
  $("cfg-disp-type").value = String(disp.type || 0);
  num("cfg-disp-sck", disp.sck);
  num("cfg-disp-mosi", disp.mosi);
  num("cfg-disp-dc", disp.dc);
  num("cfg-disp-cs", disp.cs);
  num("cfg-disp-rst", disp.rst);
  num("cfg-disp-bl", disp.bl);
  num("cfg-disp-w", disp.width);
  num("cfg-disp-h", disp.height);

  $("config-msg").textContent = "";
}

function parseMonitor(text) {
  return text.split(/[,\s]+/)
    .map((s) => parseInt(s, 10))
    .filter((n) => Number.isFinite(n) && n > 0);
}

function hzFromMhz(value) {
  const v = parseFloat(value);
  return Number.isFinite(v) ? Math.round(v * 1000000) : 0;
}

$("config-form").addEventListener("submit", async (e) => {
  e.preventDefault();
  const msg = $("config-msg");
  const wifiPass = $("cfg-wifi-pass").value;
  const wifiOpen = $("cfg-wifi-open").checked;
  if (!wifiOpen && wifiPass && (wifiPass.length < 8 || wifiPass.length > 63)) {
    msg.textContent = "Пароль Wi-Fi має містити 8–63 символи або виберіть відкриту мережу.";
    return;
  }
  if (!wifiOpen && !wifiPass && !state.config?.wifi?.pass_set &&
      $("cfg-wifi-ssid").value.trim()) {
    msg.textContent = "Введіть пароль Wi-Fi або позначте «Відкрита мережа».";
    return;
  }
  msg.textContent = "Збереження…";

  const body = {
    config: {
      board: $("cfg-board").value,
      callsign: $("cfg-callsign").value.trim().toUpperCase(),
      server: $("cfg-server").value.trim(),
      port: parseInt($("cfg-port").value, 10) || 5300,
      tg: parseInt($("cfg-tg").value, 10) || 0,
      monitor: parseMonitor($("cfg-monitor").value),
      node: {
        name: $("cfg-node-name").value.trim(),
        qth: $("cfg-qth").value.trim(),
      },
      wifi: {
        ssid: $("cfg-wifi-ssid").value.trim(),
        pass: wifiPass,
        open: wifiOpen,
      },
      ap: {
        ssid: $("cfg-ap-ssid").value.trim(),
        pass: $("cfg-ap-pass").value,
        fallback: $("cfg-ap-fallback").checked,
      },
      volume: parseInt($("cfg-volume").value, 10) || 0,
      dtmf_enable: $("cfg-dtmf").checked,
      gpio: Object.fromEntries(gpioNames.map((name) => [
        name, parseInt($("gpio-" + name).value, 10),
      ])),
      trx: {
        rx_hz: hzFromMhz($("cfg-rx").value),
        tx_hz: hzFromMhz($("cfg-tx").value),
        bw: parseInt($("cfg-bw").value, 10) || 0,
        squelch: parseInt($("cfg-squelch").value, 10) || 0,
        ctcss_tx: parseInt($("cfg-ctcss-tx").value, 10) || 0,
        ctcss_rx: parseInt($("cfg-ctcss-rx").value, 10) || 0,
      },
      display: {
        type: parseInt($("cfg-disp-type").value, 10) || 0,
        sck: parseInt($("cfg-disp-sck").value, 10),
        mosi: parseInt($("cfg-disp-mosi").value, 10),
        dc: parseInt($("cfg-disp-dc").value, 10),
        cs: parseInt($("cfg-disp-cs").value, 10),
        rst: parseInt($("cfg-disp-rst").value, 10),
        bl: parseInt($("cfg-disp-bl").value, 10),
        width: parseInt($("cfg-disp-w").value, 10) || 0,
        height: parseInt($("cfg-disp-h").value, 10) || 0,
      },
    },
  };

  const key = $("cfg-auth-key").value;
  if (key) {
    body.config.auth_key = key;
  }

  try {
    const data = await api("/api/config", { method: "POST", body });
    msg.textContent = data.reboot_required ?
      "Збережено. Потрібне перезавантаження." : "Збережено.";
    if (data.reboot_required && confirm("Застосувати зміни зараз? Пристрій перезавантажиться.")) {
      await reboot();
    }
    await refreshStatus();
  } catch (err) {
    msg.textContent = "Помилка: " + err.message;
  }
});

$("cfg-wifi-open").addEventListener("change", (e) => {
  const pass = $("cfg-wifi-pass");
  pass.disabled = e.target.checked;
  if (e.target.checked) {
    pass.value = "";
  }
});

$("btn-reload-config").addEventListener("click", loadConfig);

/* ------------------------------------------------------------------ */
/* Reboot                                                              */
/* ------------------------------------------------------------------ */

async function reboot() {
  try {
    await api("/api/reboot", { method: "POST" });
  } catch (_) { /* connection drops while rebooting */ }
  stopStatus();
  document.body.innerHTML =
    '<div class="login"><form><h1>Перезавантаження…</h1>' +
    '<p class="muted">Сторінка оновиться автоматично, коли пристрій буде готовий.</p>' +
    "</form></div>";
  setTimeout(() => location.reload(), 20000);
}

$("btn-reboot").addEventListener("click", () => {
  if (confirm("Перезавантажити пристрій?")) {
    reboot();
  }
});

/* ------------------------------------------------------------------ */
/* OTA                                                                 */
/* ------------------------------------------------------------------ */

$("btn-ota").addEventListener("click", () => {
  const file = $("ota-file").files[0];
  const msg = $("ota-msg");
  const bar = $("ota-progress");
  if (!file) {
    msg.textContent = "Виберіть файл прошивки.";
    return;
  }

  msg.textContent = "Завантаження…";
  bar.classList.remove("hidden");
  bar.value = 0;

  const xhr = new XMLHttpRequest();
  xhr.open("POST", "/api/ota");
  xhr.setRequestHeader("X-OSVX-Request", "1");
  xhr.setRequestHeader("Content-Type", "application/octet-stream");

  xhr.upload.onprogress = (ev) => {
    if (ev.lengthComputable) {
      bar.value = Math.round((ev.loaded / ev.total) * 100);
      msg.textContent = `Передано ${Math.round(ev.loaded / 1024)} із ` +
        `${Math.round(ev.total / 1024)} КБ…`;
    }
  };

  xhr.onload = () => {
    if (xhr.status >= 200 && xhr.status < 300) {
      bar.value = 100;
      msg.textContent = "Прошивку прийнято. Пристрій перезавантажується…";
      $("btn-ota").disabled = true;
      setTimeout(() => location.reload(), 20000);
    } else {
      let err = xhr.statusText;
      try { err = JSON.parse(xhr.responseText).error || err; } catch (_) { /* ignore */ }
      msg.textContent = "Помилка: " + err;
    }
  };

  xhr.onerror = () => {
    msg.textContent = "Помилка передачі.";
  };

  xhr.send(file);
});

/* ------------------------------------------------------------------ */
/* Password                                                            */
/* ------------------------------------------------------------------ */

$("password-form").addEventListener("submit", async (e) => {
  e.preventDefault();
  const msg = $("pw-msg");
  const pass = $("pw-pass").value;
  if (pass.length < 6) {
    msg.textContent = "Пароль має містити щонайменше 6 символів.";
    return;
  }
  if (pass !== $("pw-pass2").value) {
    msg.textContent = "Паролі не збігаються.";
    return;
  }
  msg.textContent = "Збереження…";
  try {
    await api("/api/password", {
      method: "POST",
      body: { user: $("pw-user").value.trim(), pass },
    });
    $("pw-pass").value = "";
    $("pw-pass2").value = "";
    msg.textContent = "Пароль змінено. Увійдіть знову.";
    setTimeout(() => {
      stopStatus();
      showLogin();
    }, 1500);
  } catch (err) {
    msg.textContent = "Помилка: " + err.message;
  }
});

/* ------------------------------------------------------------------ */
/* Boot                                                                */
/* ------------------------------------------------------------------ */

(async function boot() {
  if (await refreshStatus()) {
    showApp();
  }
})();
