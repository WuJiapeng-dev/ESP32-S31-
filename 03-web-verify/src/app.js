/**
 * @file app.js
 * @brief 模块 13 · 一期检验网站 UI 层
 *
 * 本文件只做 UI 绑定；协议与契约逻辑全在 src/protocol.js（供二期小程序复用）。
 *
 * 面板：总览 / 命令台 / 热像 / 日志快照 / 配置 / 双串口 / 验收清单
 * 契约：§11.1 JSON 19 命令 + 5 事件；§11.4 NVS 键；§3.2 thermal_*；§7 验收 1–19
 */
'use strict';

const client = new DeviceClient({ timeoutMs: 3000 });
let serial = { esp32: null, stm32: null, lines: { esp32: [], stm32: [] }, paused: { esp32: false, stm32: false } };

/* ===================================================================== */
/* 1. 通用工具                                                           */
/* ===================================================================== */
const $ = (s) => document.querySelector(s);
const $$ = (s) => Array.from(document.querySelectorAll(s));
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
const nowStr = () => {
  const d = new Date();
  return d.toTimeString().slice(0, 8) + '.' + String(d.getMilliseconds()).padStart(3, '0');
};

function protoLog(level, text) {
  const el = $('#protoLog');
  const div = document.createElement('div');
  div.innerHTML = `<span class="t">[${nowStr()}]</span> <span class="l-${level}">${esc(text)}</span>`;
  el.appendChild(div);
  el.scrollTop = el.scrollHeight;
  while (el.children.length > 500) el.removeChild(el.firstChild);
}

/* ===================================================================== */
/* 2. 标签页                                                             */
/* ===================================================================== */
$$('nav button').forEach((b) => {
  b.onclick = () => {
    $$('nav button').forEach((x) => x.classList.remove('active'));
    $$('.panel').forEach((p) => p.classList.remove('active'));
    b.classList.add('active');
    $('#panel-' + b.dataset.tab).classList.add('active');
  };
});

/* ===================================================================== */
/* 3. 连接管理                                                           */
/* ===================================================================== */
$('#transportSel').onchange = () => {
  const v = $('#transportSel').value;
  $('#wsUrl').style.display = v === 'websocket' ? '' : 'none';
};

$('#btnConnect').onclick = async () => {
  const kind = $('#transportSel').value;
  const url = $('#wsUrl').value;
  const authKey = $('#authKey').value;
  try {
    protoLog('info', `连接 ${kind} …`);
    await client.connect(kind, { url, authKey });
  } catch (e) {
    protoLog('error', '连接失败：' + e.message);
  }
};

$('#btnDisconnect').onclick = () => {
  client.disconnect();
  setConnected(false);
};

function setConnected(on, kind) {
  $('#connDot').classList.toggle('on', on);
  $('#connText').textContent = on ? '已连接 (' + (kind || '') + ')' : '未连接';
  $('#btnConnect').disabled = on;
  $('#btnDisconnect').disabled = !on;
}

client.on('connected', (d) => setConnected(true, d.kind));
client.on('disconnected', () => { setConnected(false); protoLog('warn', '连接已断开'); });
client.on('reconnecting', (r) => protoLog('warn', `将在 ${r.delay} ms 后重连（第 ${r.attempt} 次）`));
client.on('log', (l) => protoLog(l.level, l.text));

/* ===================================================================== */
/* 4. 状态面板                                                           */
/* ===================================================================== */
client.on('state', (s) => {
  const el = $('#st-state');
  el.textContent = s.state;
  el.className = 'v ' + (s.state === 'CUTOFF' || s.state === 'ALARM' ? 'err' : s.state === 'MONITOR' ? 'ok' : '');
  const t = $('#st-tmax');
  t.textContent = (typeof s.t_max === 'number') ? s.t_max.toFixed(1) + ' ℃' : '--';
  t.className = 'v ' + (s.t_max >= 90 ? 'err' : s.t_max >= 70 ? 'warn' : 'ok');
  $('#st-station').textContent = s.station;
  $('#st-relay').textContent = s.relay ? '闭合' : '断开';
  $('#st-relay').className = 'v ' + (s.relay ? 'warn' : '');
  $('#st-motor').textContent = s.motor_pwr ? '通' : '断';
  $('#st-locked').textContent = s.locked ? '是（须复位）' : '否';
  $('#st-locked').className = 'v ' + (s.locked ? 'err' : 'ok');
});

client.on('thermalcfg', (t) => {
  $('#th-ok').textContent = t.ok ? '正常' : '异常';
  $('#th-ok').className = 'v ' + (t.ok ? 'ok' : 'err');
  $('#th-ffc').textContent = t.ffc_ok ? '已校准' : '未校准';
  $('#th-ffc').className = 'v ' + (t.ffc_ok ? 'ok' : 'warn');
  $('#th-fps').textContent = ((t.fps_x10 || 0) / 10).toFixed(1) + ' fps';
  $('#th-reason').textContent = t.reason || '—';
});

client.on('ack', (m) => {
  const tr = document.createElement('tr');
  tr.innerHTML = `<td class="mono">${nowStr()}</td><td class="mono">${esc(m.ack_cmd || '-')}</td>
    <td class="mono">${m.seq}</td><td><span class="tag ${m.ok === false || m.ok === 0 ? 'r' : 'g'}">${m.ok === false || m.ok === 0 ? '失败' : 'OK'}</span></td>`;
  const body = $('#ackBody');
  body.insertBefore(tr, body.firstChild);
  while (body.children.length > 50) body.removeChild(body.lastChild);
});

/* ===================================================================== */
/* 5. 命令台                                                             */
/* ===================================================================== */
let pendingDangerous = null;

function buildCommandGrid() {
  /*
   * 2026-12-10 改（提示词 18 §4）：按钮改用新固件 12 条命令映射。
   *
   * 旧：PROTOCOL.VOICE_COMMANDS 的 13 条 → client.voiceCommand(id)
   *     → 发 arm/disarm/motor_on/motor_off/shutdown 等旧命令 → 设备不认 → ack timeout。
   * 新：PROTOCOL.NEW_FW_BUTTONS 的 13 个按钮 → client.pressButton(id)
   *     → 直发 relay/motor/move/stop/dock，不等 ack。
   *     其中「重新识别/保存地图/确认」新固件未接通 → 按钮置灰并注明。
   */
  const g = $('#cmdGrid');
  g.innerHTML = '';
  PROTOCOL.NEW_FW_BUTTONS.forEach((bdef) => {
    const b = document.createElement('button');
    b.className = bdef.dangerous ? 'hi' : '';
    b.dataset.btnId = bdef.id;
    b.innerHTML = `${esc(bdef.label)}${bdef.dangerous ? ' ⚠' : ''}` +
                  (bdef.unsupported ? ' <span style="opacity:.55">(未接通)</span>' : '');
    if (bdef.unsupported) {
      b.title = '新固件未接通该功能，点击只会发送 stats';
      b.style.opacity = '0.6';
    }
    b.onclick = async () => {
      try {
        const r = await client.pressButton(bdef.id);
        if (r && r.needsConfirm) {
          pendingDangerous = r;
          $('#modalText').textContent = `即将执行「${bdef.label}」。`;
          $('#modal').classList.add('show');
          return;
        }
        if (r && r.ok === false) {
          protoLog('warn', `${bdef.label}：${r.msg || '被设备拒绝'}`);
        } else if (r) {
          protoLog('ok', `${bdef.label}：${r.msg || '已下发'}`);
        } else {
          protoLog('warn', `${bdef.label}：3 秒内无响应（设备可能未连接或固件不匹配）`);
        }
      } catch (e) {
        protoLog('error', `${bdef.label} 失败：${e.message}`);
      }
    };
    g.appendChild(b);
  });
}
buildCommandGrid();

$('#modalCancel').onclick = () => {
  $('#modal').classList.remove('show');
  client.cancelDangerous();
  protoLog('info', '已取消高危命令');
};
$('#modalOk').onclick = async () => {
  $('#modal').classList.remove('show');
  try {
    const r = await client.confirmNew();
    protoLog('ok', '高危命令已确认执行' + (r && r.msg ? '：' + r.msg : ''));
  } catch (e) {
    protoLog('error', '确认执行失败：' + e.message);
  }
};

/* 语音入口（提示词 18 §6：必须是一个明确按钮，不靠用户敲 JSON） */
$('#btnVoice').onclick = async () => {
  protoLog('info', '🎤 已发送 voice，请在 3 秒内说话（例如：断开继电器）');
  try {
    const r = await client.voice();
    if (r && r.ok) {
      protoLog('ok', '设备已开始收音：' + (r.msg || 'listening 3s'));
    } else {
      protoLog('error', '语音未启动：' + (r && r.msg ? r.msg : '无响应'));
    }
  } catch (e) {
    protoLog('error', 'voice 失败：' + e.message);
  }
};

/* 麦克风自检（不联网，只验证麦克风通路） */
$('#btnMicTest').onclick = async () => {
  protoLog('info', '麦克风自检中，请看串口 [MIC-TEST] 行…');
  try {
    const r = await client.micTest();
    protoLog(r && r.ok ? 'ok' : 'warn', '自检结果：' + (r && r.msg ? r.msg : '无响应'));
  } catch (e) {
    protoLog('error', 'mic 自检失败：' + e.message);
  }
};

/* 解除报警锁定 */
$('#btnUnlock').onclick = async () => {
  try {
    const r = await client.unlock();
    protoLog(r && r.ok ? 'ok' : 'warn', '解除锁定：' + (r && r.msg ? r.msg : '无响应'));
  } catch (e) {
    protoLog('error', 'unlock 失败：' + e.message);
  }
};

$('#btnSendJson').onclick = async () => {
  let msg;
  try { msg = JSON.parse($('#jsonInput').value); } catch (e) { protoLog('error', 'JSON 解析失败：' + e.message); return; }

  /*
   * 2026-12-10 改：12 条新命令走直发（不进 RequestTracker、不等 ack）；
   * 其余命令仍走旧 call() 并给出明确警告。
   */
  if (PROTOCOL.NEW_FW_CMDS.includes(msg.cmd)) {
    try {
      const r = await client.sendNew(msg);
      if (r === null) {
        protoLog('warn', `${msg.cmd}：3 秒内无响应`);
      } else {
        protoLog(r.ok === false ? 'warn' : 'ok',
                 `${msg.cmd}：${r.msg || (r.stats ? 'stats 已返回' : JSON.stringify(r))}`);
      }
    } catch (e) {
      protoLog('error', `${msg.cmd} 失败：${e.message}`);
    }
    return;
  }

  protoLog('warn', `命令 "${msg.cmd}" 不是新固件的 12 条（手册 §5.3），将按旧协议发送，很可能超时`);
  const args = { ...msg };
  delete args.cmd;
  try { await client.call(msg.cmd, args); } catch (e) { protoLog('error', `${msg.cmd} 失败：${e.message}`); }
};

/* ===================================================================== */
/* 6. 热像                                                               */
/* ===================================================================== */
function ironbow(level) {
  // 与 F103 display.c 的 Ironbow 同风格
  let r, g, b;
  if (level < 64) { r = level * 2; g = 0; b = level * 4 + 32; }
  else if (level < 128) { r = 128 + (level - 64) * 2; g = (level - 64) * 4; b = 0; }
  else if (level < 192) { r = 255; g = 256 + (level - 128) * 3; b = 0; }
  else { r = 255; g = 255; b = (level - 192) * 4; }
  return [Math.min(255, r), Math.min(255, g), Math.min(255, b)];
}

client.on('heatmap', (hm) => {
  // hm: {w, h, data:[uint16 RGB565...]} 或 {w,h,raw:[...]}
  const cv = $('#heatCanvas');
  const ctx = cv.getContext('2d');
  const W = hm.w || 80, H = hm.h || 60;
  const img = ctx.createImageData(320, 240);
  for (let y = 0; y < 240; y++) {
    for (let x = 0; x < 320; x++) {
      const sx = Math.floor(x * W / 320), sy = Math.floor(y * H / 240);
      let r, g, b;
      if (hm.data) {
        const v = hm.data[sy * W + sx];
        r = ((v >> 11) & 0x1f) << 3; g = ((v >> 5) & 0x3f) << 2; b = (v & 0x1f) << 3;
      } else {
        const raw = (hm.raw || [])[sy * W + sx] || 0;
        const lvl = Math.max(0, Math.min(255, Math.round((raw - 18000) / 120)));
        [r, g, b] = ironbow(lvl);
      }
      const i = (y * 320 + x) * 4;
      img.data[i] = r; img.data[i + 1] = g; img.data[i + 2] = b; img.data[i + 3] = 255;
    }
  }
  ctx.putImageData(img, 0, 0);
});

/*
 * 2026-12-10 改（提示词 18 §4）：
 * thermal_init / get_thermal_cfg / thermal_calib 都是旧固件命令，新固件不认，
 * 改为发 {"cmd":"stats"} —— 热像状态（t_max / frames / fps / ffc）从 stats 里读。
 */
$('#btnThermalInit').onclick = async () => {
  const s = await client.stats().catch((e) => { protoLog('error', e.message); return null; });
  if (s) protoLog('ok', `热像状态：t_max=${s.t_max}℃ frames=${s.frames} fps=${s.fps} ffc=${s.ffc}`);
  else protoLog('warn', 'stats 无响应');
};
$('#btnThermalInit2').onclick = $('#btnThermalInit').onclick;
$('#btnThermalCfg').onclick = $('#btnThermalInit').onclick;
/* FFC 在新固件里是自动的（上电 + 周期），按钮改为显示 ffc 状态 */
$('#btnThermalCalib').onclick = async () => {
  const s = await client.stats().catch(() => null);
  if (s) protoLog(s.ffc === 1 ? 'ok' : 'warn', `FFC 状态：${s.ffc === 1 ? '已完成（自动）' : '未完成/进行中'}`);
  else protoLog('warn', 'stats 无响应');
};

/* ===================================================================== */
/* 7. 日志与快照                                                         */
/* ===================================================================== */
const LOG_TYPES = ['alarm', 'cutoff', 'dock', 'reset', 'calib', 'link_fault', 'cmd', 'estop'];

$('#btnGetLog').onclick = async () => {
  try {
    const logs = await client.getLog();
    const body = $('#logBody');
    body.innerHTML = '';
    logs.slice().reverse().forEach((l) => {
      const tr = document.createElement('tr');
      const cls = l.type <= 1 ? 'r' : l.type === 5 ? 'y' : 'b';
      tr.innerHTML = `<td class="mono">${l.seq}</td><td class="mono">${l.ts_ms}</td>
        <td><span class="tag ${cls}">${LOG_TYPES[l.type] || l.type}</span></td>
        <td class="mono">${(l.t_max / 10).toFixed(1)}</td><td>${l.station}</td><td>${l.detail}</td>`;
      body.appendChild(tr);
    });
    $('#logCount').textContent = `共 ${logs.length} 条`;
  } catch (e) {
    protoLog('error', '拉取日志失败：' + e.message);
  }
};

client.on('alarm', (a) => {
  const el = $('#snapshotArea');
  if (el.classList.contains('muted')) { el.classList.remove('muted'); el.innerHTML = ''; }
  const box = document.createElement('div');
  box.style.marginBottom = '8px';
  box.innerHTML = `<span class="tag r">ALARM</span> t_max=${(a.hotspot ? a.hotspot.t_max : 0).toFixed(1)}℃
    位号=<b>${esc(a.ref || '未命中')}</b> 名称=${esc(a.name || '')} 原因=${a.cause}
    @ ${nowStr()}`;
  el.appendChild(box);
});

/* ===================================================================== */
/* 8. 配置面板                                                           */
/* ===================================================================== */
$$('[data-set-thr]').forEach((b) => {
  b.onclick = async () => {
    const key = b.dataset.setThr;
    const val = parseFloat($('#' + b.dataset.input).value);
    try { await client.setThreshold(key, val); protoLog('ok', `${key} = ${val}`); }
    catch (e) { protoLog('error', e.message); }
  };
});

$('#btnWifi').onclick = async () => {
  try {
    await client.configWifi($('#cfgSsid').value, $('#cfgPass').value);
    protoLog('ok', 'WiFi 配置已下发');
  } catch (e) { protoLog('error', e.message); }
};

function buildCmdwords() {
  const wrap = $('#cmdwordList');
  PROTOCOL.VOICE_COMMANDS.forEach((vc) => {
    const row = document.createElement('div');
    row.className = 'row';
    row.style.marginBottom = '6px';
    row.innerHTML = `<span class="mono muted" style="width:34px">#${vc.id}</span>
      <input value="${esc(vc.text)}" data-cw="${vc.id}" style="flex:1">
      <button data-cw-save="${vc.id}">保存</button>`;
    wrap.appendChild(row);
  });
  $$('[data-cw-save]').forEach((b) => {
    b.onclick = async () => {
      const id = parseInt(b.dataset.cwSave, 10);
      const text = document.querySelector(`[data-cw="${id}"]`).value;
      try { await client.setCmdword(id, text); protoLog('ok', `命令词 #${id} = ${text}`); }
      catch (e) { protoLog('error', e.message); }
    };
  });
}
buildCmdwords();

$('#btnExport').onclick = async () => {
  try {
    const cfg = await client.exportCfg();
    $('#cfgJson').value = JSON.stringify(cfg, null, 2);
    protoLog('ok', '配置已导出');
  } catch (e) { protoLog('error', e.message); }
};
$('#btnImport').onclick = async () => {
  let cfg;
  try { cfg = JSON.parse($('#cfgJson').value); } catch (e) { protoLog('error', 'JSON 无效'); return; }
  try { await client.importCfg(cfg); protoLog('ok', '配置已导入'); }
  catch (e) { protoLog('error', e.message); }
};

/* ===================================================================== */
/* 9. 双串口（WebSerial，两独立面板）                                     */
/* ===================================================================== */
async function serialConnect(tag) {
  if (!('serial' in navigator)) { protoLog('error', '此浏览器不支持 WebSerial（需 Chrome/Edge）'); return; }
  try {
    const port = await navigator.serial.requestPort();
    await port.open({ baudRate: 115200 });
    serial[tag] = { port, reader: null, running: true };
    protoLog('ok', `${tag} 串口已连接`);
    readSerial(tag);
  } catch (e) { protoLog('error', `${tag} 串口连接失败：${e.message}`); }
}

async function readSerial(tag) {
  const st = serial[tag];
  if (!st) return;
  const decoder = new TextDecoder();
  let buf = '';
  while (st.running && st.port.readable) {
    try {
      st.reader = st.port.readable.getReader();
      for (;;) {
        const { value, done } = await st.reader.read();
        if (done) break;
        buf += decoder.decode(value, { stream: true });
        let idx;
        while ((idx = buf.indexOf('\n')) >= 0) {
          const line = buf.slice(0, idx).replace(/\r$/, '');
          buf = buf.slice(idx + 1);
          serialAppend(tag, line);
        }
      }
    } catch (e) { break; }
    finally { if (st.reader) { st.reader.releaseLock(); st.reader = null; } }
  }
}

function serialAppend(tag, line) {
  if (serial.paused[tag]) return;
  const filter = document.querySelector(`[data-serial-filter="${tag}"]`).value.trim();
  if (filter && !line.includes(filter)) return;
  // 行格式与 00-shared/tools/serial 同源：[tag hh:mm:ss.mmm] line
  const out = `[${tag} ${nowStr()}] ${line}`;
  serial.lines[tag].push(out);
  if (serial.lines[tag].length > 5000) serial.lines[tag].shift();
  const el = $('#serial' + (tag === 'esp32' ? 'Esp32' : 'Stm32'));
  const div = document.createElement('div');
  div.textContent = out;
  el.appendChild(div);
  el.scrollTop = el.scrollHeight;
  while (el.children.length > 2000) el.removeChild(el.firstChild);
}

$$('[data-serial]').forEach((b) => { b.onclick = () => serialConnect(b.dataset.serial); });
$$('[data-serial-stop]').forEach((b) => {
  b.onclick = async () => {
    const tag = b.dataset.serialStop;
    if (serial[tag]) {
      serial[tag].running = false;
      try { if (serial[tag].reader) await serial[tag].reader.cancel(); } catch (e) {}
      try { await serial[tag].port.close(); } catch (e) {}
      serial[tag] = null;
      protoLog('info', `${tag} 串口已断开`);
    }
  };
});
$$('[data-serial-pause]').forEach((b) => {
  b.onclick = () => {
    const tag = b.dataset.serialPause;
    serial.paused[tag] = !serial.paused[tag];
    b.textContent = serial.paused[tag] ? '继续' : '暂停';
  };
});
$$('[data-serial-clear]').forEach((b) => {
  b.onclick = () => {
    const tag = b.dataset.serialClear;
    serial.lines[tag] = [];
    $('#serial' + (tag === 'esp32' ? 'Esp32' : 'Stm32')).innerHTML = '';
  };
});
$$('[data-serial-dl]').forEach((b) => {
  b.onclick = () => {
    const tag = b.dataset.serialDl;
    const blob = new Blob([serial.lines[tag].join('\n')], { type: 'text/plain' });
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = `${tag}-${new Date().toISOString().replace(/[:.]/g, '-')}.log`;
    a.click();
  };
});

/* ===================================================================== */
/* 10. 验收清单（§7 第 1–19 条）                                          */
/* ===================================================================== */
const ACCEPT_ITEMS = [
  [1, '热点与元件匹配，准确播报异常元器件位置（位号）'],
  [2, '先播报后 ≤2 s 断电，仅断被测板不锁整机'],
  [3, 'ILI9341 实时显示热像 ≥9 fps 与最高温，报警热点高亮'],
  [4, '底盘按工位移动、到站固定后监测，工位切换加载对应标定'],
  [5, '继电器上电常开，语音"闭合继电器"（二次确认）才供电'],
  [6, '语音电源控制全部离线可用（断被测板/断电机/自关机）'],
  [7, '高危语音指令二次确认生效；确认超时播报提示'],
  [8, '报警断电后进锁定态；锁定态拒绝闭合；复位后可恢复'],
  [9, '急停按键任何状态 ≤200 ms 断继电器+切电机'],
  [10, '语音"前进/后退/左转/右转/停止"控制底盘；MONITOR 拒绝运动'],
  [11, 'F103 备用键短按切换继电器、长按清锁定，事件经链路回传'],
  [12, '≥90 ℃ 连续 2 帧 ≤1 s 断电；单帧尖峰只记日志不脱扣'],
  [13, '报警多帧热像快照 + 日志可复盘'],
  [14, '无缓存且断网时降级为区域告警，不阻塞保护链'],
  [15, '链路 watchdog 500 ms 失效安全：F103 自主断继电器+切电机'],
  [16, '播报含元件位号（位号拼读）'],
  [17, 'MOVE 期间屏蔽除停止/急停外的语音命令'],
  [18, '网站自动配置（thermal_init/thermal_calib/get_thermal_cfg）即出热像'],
  [19, '契约一致性（双端静态断言+loopback）+ UART 吞吐达标'],
];

function buildAccept() {
  const body = $('#acceptBody');
  const saved = JSON.parse(localStorage.getItem('accept_v1') || '{}');
  ACCEPT_ITEMS.forEach(([id, text]) => {
    const tr = document.createElement('tr');
    const st = saved[id] || { result: '', note: '' };
    tr.innerHTML = `<td class="mono">§7.${id}</td><td>${esc(text)}</td>
      <td><select data-acc="${id}">
        <option value="">未测</option>
        <option value="pass" ${st.result === 'pass' ? 'selected' : ''}>通过</option>
        <option value="fail" ${st.result === 'fail' ? 'selected' : ''}>失败</option>
        <option value="na" ${st.result === 'na' ? 'selected' : ''}>不适用</option>
      </select></td>
      <td><input data-accnote="${id}" value="${esc(st.note || '')}" placeholder="证据/备注" style="width:100%"></td>`;
    body.appendChild(tr);
  });
  body.addEventListener('change', saveAccept);
  body.addEventListener('input', saveAccept);
  saveAccept();
}

function collectAccept() {
  const out = {};
  $$('[data-acc]').forEach((sel) => {
    const id = sel.dataset.acc;
    const note = document.querySelector(`[data-accnote="${id}"]`).value;
    out[id] = { result: sel.value, note };
  });
  return out;
}

function saveAccept() {
  const data = collectAccept();
  localStorage.setItem('accept_v1', JSON.stringify(data));
  const vals = Object.values(data);
  const pass = vals.filter((v) => v.result === 'pass').length;
  const fail = vals.filter((v) => v.result === 'fail').length;
  $('#acceptSummary').textContent = `通过 ${pass} / 失败 ${fail} / 共 ${ACCEPT_ITEMS.length}`;
}
buildAccept();

function download(name, text, mime) {
  const blob = new Blob([text], { type: mime || 'text/plain' });
  const a = document.createElement('a');
  a.href = URL.createObjectURL(blob);
  a.download = name;
  a.click();
}

$('#btnExportReport').onclick = () => {
  const report = {
    project: '电路板过热保护器 · 一期检验报告',
    generated_at: new Date().toISOString(),
    device: { transport: $('#transportSel').value, url: $('#wsUrl').value },
    state_snapshot: client.state,
    thermal: client.thermal,
    items: ACCEPT_ITEMS.map(([id, text]) => ({ id, text, ...(collectAccept()[id] || {}) })),
  };
  download(`inspection-report-${Date.now()}.json`, JSON.stringify(report, null, 2), 'application/json');
};

$('#btnExportReportMd').onclick = () => {
  const acc = collectAccept();
  let md = `# 电路板过热保护器 · 一期检验报告\n\n生成时间：${new Date().toLocaleString()}\n\n`;
  md += '## 设备状态快照\n\n```json\n' + JSON.stringify(client.state, null, 2) + '\n```\n\n';
  md += '## §7 验收清单\n\n| 编号 | 验收条 | 结果 | 证据/备注 |\n|---|---|---|---|\n';
  ACCEPT_ITEMS.forEach(([id, text]) => {
    const v = acc[id] || {};
    const r = v.result === 'pass' ? '✅ 通过' : v.result === 'fail' ? '❌ 失败' : v.result === 'na' ? '— 不适用' : '未测';
    md += `| §7.${id} | ${text} | ${r} | ${v.note || ''} |\n`;
  });
  download(`inspection-report-${Date.now()}.md`, md, 'text/markdown');
};

/* ===================================================================== */
/* 11. 画面页签（提示词16 §8：热像 + 可见光同屏 + 状态条 + 计数）           */
/*                                                                        */
/* 数据来源：同一个 reader 会同时吐文本日志与二进制帧（§8.3-1）            */
/*   热像 0x01 9600 B / 可见光 0x05 38400 B / 状态 0x02 8 B                */
/* 渲染：rAF 统一绘制，只保留最新一帧，UI 跟不上就丢帧（§8.3-4）           */
/* ===================================================================== */
let screenInited = false;
let frameReader = null;
let viewThermal = null;
let viewVisible = null;
let statusBar = null;
let statsCounter = null;
let latestStatus = null;
let visibleOn = false;
let screenCmdSeq = 0;

/* 阈值从固件常量读一处（§8.3-5）：
 * 默认值与 00-shared/include/contract.h 一致；设备连上后可用 get_thermal_cfg 覆盖。 */
const THRESHOLDS_DEFAULT = { warn: 70, cut: 90 };

function initScreen() {
  if (screenInited) {
    return;
  }
  const cvT = $('#cvThermal');
  const cvV = $('#cvVisible');
  if (!cvT || !cvV) {
    return;   /* 页面未加载画面页签 */
  }
  screenInited = true;

  /* 帧率 / 丢帧 / CRC 计数 */
  viewThermal = new RENDER.CanvasView(cvT, 80, 60, true);
  viewVisible = new RENDER.CanvasView(cvV, 160, 120, true);
  viewThermal.clear();
  viewVisible.clear();

  statusBar = new RENDER.StatusBar({
    root: $('#panel-screen'),
    els: {
      state: $('#scr-state'),
      tmax: $('#scr-tmax'),
      station: $('#scr-station'),
      relay: $('#scr-relay'),
      motor: $('#scr-motor'),
    },
    thresholds: THRESHOLDS_DEFAULT,
  });

  statsCounter = new RENDER.StatsCounter({
    fps: $('#scr-fps'),
    thermal: $('#scr-thermal-count'),
    visible: $('#scr-visible-count'),
    dropped: $('#scr-dropped'),
    crc: $('#scr-crc'),
  });

  /* 帧解析器：把二进制帧分流出来 */
  frameReader = new FRAMES.FrameReader({
    onFrame: (f) => {
      switch (f.type) {
        case FRAMES.LINK.TYPE_THERMAL:
          if (f.len === FRAMES.LINK.THERMAL_BYTES) {
            viewThermal.submit(FRAMES.decodeRgb565(f.payload));
            statsCounter.update(frameReader.stats, viewThermal, viewVisible);
          }
          break;
        case FRAMES.LINK.TYPE_VISIBLE:
          if (f.len === FRAMES.LINK.VISIBLE_BYTES) {
            viewVisible.submit(FRAMES.decodeRgb565(f.payload));
            /* 收到可见光即认为画面已打开 */
            visibleOn = true;
            setScreenStatus('可见光画面接收中');
          }
          break;
        case FRAMES.LINK.TYPE_STATUS:
          if (f.len === FRAMES.LINK.STATUS_BYTES) {
            const st = FRAMES.decodeStatus(f.payload);
            latestStatus = st;
            statusBar.update(st);
          }
          break;
        case FRAMES.LINK.TYPE_ACK:
          if (f.len === FRAMES.LINK.ACK_BYTES) {
            const a = FRAMES.decodeAck(f.payload);
            setScreenStatus(a.ok ? ('命令已确认 seq=' + a.seq) : ('命令被拒绝 seq=' + a.seq));
          }
          break;
        default:
          break;
      }
    },
    onLogLine: (line) => {
      /* 二进制流里夹带的文本 -> 追加到双串口面板（§8.3-1） */
      if (serial && serial.lines && serial.lines.esp32) {
        serialAppend('esp32', line);
      }
    },
  });

  /* rAF 统一绘制（§8.3-4） */
  function rafLoop() {
    /* 页面切到后台暂停渲染，切回来只补最新一帧（§8.7） */
    if (!document.hidden) {
      viewThermal.draw();
      viewVisible.draw();
    }
    requestAnimationFrame(rafLoop);
  }
  requestAnimationFrame(rafLoop);

  /* 命令面板（§8.3-6：pending / ack / 失败三态） */
  $('#scr-btnCapture').onclick = () => sendScreenCmd(FRAMES.LINK.TYPE_CMD, 0, 0, '拍照');
  $('#scr-btnToggleVis').onclick = () => sendScreenCmd(FRAMES.LINK.TYPE_CMD, 0, 0, '切换可见光');
  $('#scr-btnPwrCut').onclick = () => sendScreenCmd(FRAMES.LINK.TYPE_CMD, 8, 0, '断电(STOP)');
}

function setScreenStatus(text) {
  const el = $('#scr-cmdStatus');
  if (el) {
    el.textContent = text;
  }
}

/**
 * 发一条命令帧（0x03，带 seq，200ms 超时重发 ×3）
 * 注意：本轮设备侧没有 WS 服务（§8.6），此路径主要给演示/未来用。
 */
function sendScreenCmd(type, cmd, arg, label) {
  initScreen();
  if (!client.transport || !client.transport.isConnected || !client.transport.isConnected()) {
    setScreenStatus(label + '：未连接');
    return;
  }
  screenCmdSeq = (screenCmdSeq % 255) + 1;
  const frame = FRAMES.packCmd(cmd, arg, screenCmdSeq);
  setScreenStatus(label + '：发送中… seq=' + screenCmdSeq);

  let attempts = 0;
  const sendOnce = () => {
    attempts++;
    try {
      if (client.transport.send instanceof Function) {
        /* WebSerial / WS 均可直接写二进制 */
        client.transport.send(frame);
      } else if (client.transport.ws && client.transport.ws.readyState === 1) {
        client.transport.ws.send(frame);
      }
    } catch (e) {
      setScreenStatus(label + '：发送失败 ' + e.message);
      return;
    }
    if (attempts < 3) {
      setTimeout(() => {
        /* 若期间收到 ack 就不重发（由 onFrame 更新状态文本） */
        if ($('#scr-cmdStatus').textContent.indexOf('已确认') < 0 &&
            $('#scr-cmdStatus').textContent.indexOf('被拒绝') < 0) {
          sendOnce();
        }
      }, 200);
    } else {
      setScreenStatus(label + '：重发 3 次仍未确认');
    }
  };
  sendOnce();
}

/* WebSocket 的二进制帧不走 JSON 解析，由 protocol.js 以 'binary' 事件抛出，
 * 这里接到 frames.js 的 FrameReader（§8.3-1 一个 reader 分流） */
client.on('binary', (u8) => {
  feedScreenBytes(u8);
});

/* 设备连接后：把帧解析器清空，避免残留半帧 */
client.on('connected', () => {
  if (frameReader) {
    frameReader.reset();
  }
});

/* 把收到的原始字节交给 frameReader（由各传输层调用） */
function feedScreenBytes(uint8) {
  if (!screenInited) {
    initScreen();
  }
  if (frameReader) {
    frameReader.feed(uint8);
  }
}

/* WebSocket 的二进制帧不走 JSON 解析，需单独挂载 */
document.addEventListener('DOMContentLoaded', () => {
  initScreen();
});

/* 初始日志 */
protoLog('info', '检验台已就绪。默认 WebSocket；若无设备，可运行 `node src/mock_device.js --ws 8080 --demo` 后连 ws://127.0.0.1:8080（--demo 会自动推送演示画面）');
protoLog('info', '画面页签：热像 0x01 (9600 B) + 可见光 0x05 (38400 B) + 状态 0x02；详见 README_13.md');
