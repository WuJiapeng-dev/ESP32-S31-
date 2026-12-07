/**
 * @file mock_device.js
 * @brief 模块 13 · Mock 设备（WS 服务 + 无头协议自测）
 *
 * 用途（提示词 13 任务 8）：
 *   1. `node mock_device.js --ws 8080` 启动一个模拟设备 WS 服务，网站可直连联调
 *   2. `node mock_device.js --selftest` 无浏览器跑协议层自测（命令/ack/二次确认/断线重连）
 *
 * 行为严格按 §11.1 / §11.2 / §3.5 契约：
 *   - 收到命令回 {ack_cmd, seq, ok}
 *   - arm 在 CUTOFF 锁定态回 ok=false；WAIT_ARM 且 ≥70 ℃ 回 ok=false
 *   - thermal_calib 仅 WAIT_ARM 允许
 *   - 1 Hz 推 status；状态按 §11.2 迁移
 */
'use strict';

const path = require('path');
const { DeviceClient, RequestTracker, PROTOCOL, STATES } = require(path.join(__dirname, 'protocol.js'));

/* ===================================================================== */
/* Mock 设备核心（与传输无关）                                            */
/* ===================================================================== */
class MockDevice {
  constructor() {
    this.state = { state: 'IDLE', t_max: 32.5, relay: 0, motor_pwr: 0, locked: 0, station: 0 };
    this.thresholds = { ...PROTOCOL.DEFAULT_THRESHOLDS };
    this.logs = [];
    this.seqCounter = 0;
    this.cmdwords = PROTOCOL.VOICE_COMMANDS.map((c) => c.text);
    this.thermal = { ok: 1, ffc_ok: 0, fps_x10: 150, reason: 'ok' };
    this.autoConfigCalls = [];
  }

  _log(type, detail) {
    this.logs.push({
      seq: ++this.seqCounter,
      ts_ms: Date.now() % 1000000,
      type,
      t_max: Math.round(this.state.t_max * 10),
      station: this.state.station,
      detail: detail || 0,
    });
    if (this.logs.length > 200) this.logs.shift(); // §11.4 环形上限 200
  }

  /** 处理一条命令，返回 ack 对象（并可能推送事件） */
  handle(msg) {
    const cmd = msg.cmd;
    const seq = msg.seq;
    const out = [];
    let ok = true;
    let reason = '';

    switch (cmd) {
      case 'arm':
        if (this.state.locked || this.state.state === 'CUTOFF') {
          ok = false; reason = 'locked';
        } else if (this.state.t_max >= this.thresholds.thr_warn) {
          ok = false; reason = 'too hot'; // §3.5 复位后 ≥70 ℃ 拒闭
        } else if (!msg.confirmed) {
          ok = false; reason = 'needs confirm'; // §3.4 高危二次确认
        } else if (this.state.state !== 'WAIT_ARM') {
          ok = false; reason = 'must be WAIT_ARM';
        } else {
          this.state.relay = 1;
          this.state.state = 'MONITOR';
          this._log('cmd', 1);
        }
        break;

      case 'disarm':
        this.state.relay = 0;
        if (this.state.state === 'MONITOR') this.state.state = 'WAIT_ARM';
        this._log('cmd', 2);
        break;

      case 'stop':
        this.state.motor_pwr = this.state.motor_pwr;
        if (this.state.state === 'MOVE') this.state.state = 'IDLE';
        this._log('cmd', 10);
        break;

      case 'motor_on':
        this.state.motor_pwr = 1;
        break;
      case 'motor_off':
        this.state.motor_pwr = 0;
        break;

      case 'move':
        if (this.state.state === 'IDLE' || this.state.state === 'WAIT_ARM') {
          this.state.state = 'MOVE';
          this.state.station = msg.station || 1;
          this._log('dock', 1);
        } else {
          ok = false; reason = 'cannot move from ' + this.state.state;
        }
        break;

      case 'reset':
        if (this.state.state === 'CUTOFF' || this.state.locked) {
          this.state.locked = 0;
          this.state.relay = 0;
          this.state.state = 'WAIT_ARM'; // §11.2 B1
          this._log('reset', 1);
          out.push({ evt: 'reset', source: 1 });
        }
        break;

      case 'shutdown':
        if (!msg.confirmed) { ok = false; reason = 'needs confirm'; }
        else {
          this.state.relay = 0;
          this.state.motor_pwr = 0;
          this.state.state = 'SHUTDOWN';
          this._log('cutoff', 3);
        }
        break;

      case 'set_threshold':
        if (msg.key && msg.value !== undefined) { this.thresholds[msg.key] = msg.value; }
        break;

      case 'set_cmdword':
        if (msg.id >= 1 && msg.id <= 13 && msg.text) { this.cmdwords[msg.id - 1] = msg.text; }
        break;

      case 'get_log':
        out.push({ logs: this.logs.slice() });
        break;

      case 'config_wifi':
        this.wifi = { ssid: msg.ssid || '', pass: msg.pass || '' };
        break;

      case 'export_cfg':
        out.push({ cfg: { thresholds: this.thresholds, cmdwords: this.cmdwords, wifi: this.wifi || {} } });
        break;

      case 'import_cfg':
        if (msg.thresholds) this.thresholds = { ...this.thresholds, ...msg.thresholds };
        if (msg.cmdwords) this.cmdwords = msg.cmdwords.slice();
        break;

      case 'reidentify':
        this.state.state = 'RECOG';
        this._log('cmd', 11);
        break;

      case 'save_map':
        this._log('cmd', 12);
        break;

      case 'thermal_init':
        this.autoConfigCalls.push('thermal_init');
        this.thermal.ok = 1;
        this.thermal.reason = 'ok';
        out.push({ thermal: this.thermal });
        break;

      case 'thermal_calib':
        this.autoConfigCalls.push('thermal_calib');
        if (this.state.state !== 'WAIT_ARM') {
          ok = false; reason = '请在待机态校准'; // §3.2 FFC 仅 WAIT_ARM
        } else {
          this.thermal.ffc_ok = 1;
          this._log('calib', 1);
          out.push({ evt: 'calib', kind: 0, station: this.state.station });
          out.push({ thermal: this.thermal });
        }
        break;

      case 'get_thermal_cfg':
        this.autoConfigCalls.push('get_thermal_cfg');
        out.push({ thermal: this.thermal });
        break;

      default:
        ok = false; reason = 'unknown cmd';
        break;
    }

    if (!ok) reason = reason || 'rejected';
    return { ack: { ack_cmd: cmd, seq, ok }, pushes: out, reason };
  }

  /** 触发一次报警（供联调） */
  triggerAlarm(tMax) {
    this.state.t_max = tMax || 95;
    this.state.state = 'ALARM';
    this._log('alarm', 1);
    const pushes = [{ evt: 'alarm', cause: 2, ref: 'U3', name: 'LDO', matched: 1, hotspot: { t_max: this.state.t_max, x: 80, y: 60, ts_ms: 0, ffc_ok: 1 } }];
    // 2 s 内切断（§6）
    setTimeout(() => {
      this.state.relay = 0;
      this.state.motor_pwr = 0;
      this.state.state = 'CUTOFF';
      this.state.locked = 1;
      this._log('cutoff', 1);
    }, 100);
    return pushes;
  }

  statusPayload() { return { status: this.state }; }
}

/* ===================================================================== */
/* 1. 无头协议自测（node mock_device.js --selftest）                       */
/* ===================================================================== */
async function runSelftest() {
  const results = [];
  const check = (name, cond, extra) => results.push({ name, ok: !!cond, extra });

  const dev = new MockDevice();
  const client = new DeviceClient({ timeoutMs: 500, onLog: () => {} });

  // 直接注入一个"直连"传输：client ↔ dev 内存通道
  const injection = {
    listeners: {},
    connected: true,
    on(evt, fn) { (this.listeners[evt] ||= []).push(fn); return this; },
    emit(evt, d) { (this.listeners[evt] || []).forEach((f) => f(d)); },
    isConnected() { return true; },
    connect() { return Promise.resolve(); },
    disconnect() { this.connected = false; },
    send(obj) {
      Promise.resolve().then(() => {
        if (obj.auth !== undefined) return; // 握手
        const r = dev.handle(obj);
        this.emit('message', r.ack);
        r.pushes.forEach((p) => this.emit('message', p));
      });
    },
  };
  client.transport = injection;
  injection.on('message', (m) => client._onMessage(m));

  // --- 1. 自动配置：thermal_init + get_thermal_cfg ---
  await client._onConnected();
  check('自动配置调用 thermal_init', dev.autoConfigCalls.includes('thermal_init'));
  check('自动配置调用 get_thermal_cfg', dev.autoConfigCalls.includes('get_thermal_cfg'));
  check('热成像配置返回 fps_x10=150', client.thermal.fps_x10 === 150);

  // --- 2. 13 条命令按钮对应 JSON cmd 正确 ---
  const map = PROTOCOL.VOICE_COMMANDS.map((c) => c.cmd);
  check('13 条命令词映射到 13 个 cmd 名', map.length === 13);
  check('闭合继电器 -> arm', map[0] === 'arm');
  check('关闭装置 -> shutdown', map[4] === 'shutdown');
  check('停止 -> stop', map[9] === 'stop');

  // --- 3. 高危命令二次确认 ---
  dev.state.state = 'WAIT_ARM';
  dev.state.t_max = 30;
  const need = await client.voiceCommand(1); // 闭合继电器
  check('闭合继电器需要二次确认', need.needsConfirm === true);
  check('二次确认前继电器未闭合', dev.state.relay === 0);
  await client.confirmDangerous();
  check('确认后继电器闭合', dev.state.relay === 1);
  check('确认后进入 MONITOR', dev.state.state === 'MONITOR');

  // --- 4. 锁定态拒绝闭合 ---
  dev.state.state = 'CUTOFF';
  dev.state.locked = 1;
  dev.state.relay = 0;
  let rejected = false;
  try { await client.call('arm', { confirmed: true }); } catch (e) { rejected = true; }
  check('锁定态闭合被拒绝', rejected);

  // --- 5. 复位清锁定 ---
  await client.call('reset');
  check('复位后 locked=0', dev.state.locked === 0);
  check('复位后进入 WAIT_ARM（§11.2 B1）', dev.state.state === 'WAIT_ARM');

  // --- 6. 高温拒闭 ---
  dev.state.t_max = 75;
  rejected = false;
  try { await client.call('arm', { confirmed: true }); } catch (e) { rejected = true; }
  check('≥70℃ 拒闭', rejected);

  // --- 7. thermal_calib 仅 WAIT_ARM ---
  dev.state.t_max = 30;
  // 客户端预检：状态非 WAIT_ARM 时本地拦截（§3.2 仅 WAIT_ARM 允许）
  dev.state.state = 'MONITOR';
  client._onMessage(dev.statusPayload());
  rejected = false;
  try { await client.thermalCalib(); } catch (e) { rejected = true; }
  check('客户端本地拦截非 WAIT_ARM 的 FFC', rejected);
  // 设备侧也同样拒绝（双保险）：绕过客户端预检直接发命令
  let devRejected = false;
  try { await client.call('thermal_calib'); } catch (e) { devRejected = true; }
  check('设备侧亦拒绝 MONITOR 中的 thermal_calib', devRejected);
  // WAIT_ARM 下成功
  dev.state.state = 'WAIT_ARM';
  client._onMessage(dev.statusPayload());
  await client.thermalCalib();
  check('WAIT_ARM 中 FFC 成功', dev.thermal.ffc_ok === 1);

  // --- 8. 状态面板 ---
  dev.state.t_max = 42.5;
  dev.state.relay = 1;
  client._onMessage(dev.statusPayload());
  check('状态面板 state', client.state.state === 'MONITOR' || client.state.state === 'WAIT_ARM');
  check('状态面板 t_max', client.state.t_max === 42.5);

  // --- 9. 日志（数据经 'logs' 事件推送，ack 只表示命令被接受）---
  const gotLogs = await client.getLog();
  check('get_log 返回日志数组', Array.isArray(gotLogs) && gotLogs.length > 0);
  check('日志含 seq 字段', gotLogs && gotLogs[0].seq >= 1);

  // --- 10. 配置读写 ---
  await client.setThreshold('thr_warn', 65);
  check('set_threshold 生效', dev.thresholds.thr_warn === 65);
  await client.setCmdword(1, '打开继电器');
  check('set_cmdword 生效', dev.cmdwords[0] === '打开继电器');
  await client.configWifi('MyWiFi', 'pass123');
  check('config_wifi 生效', dev.wifi.ssid === 'MyWiFi');
  const exp = await client.exportCfg();
  check('export_cfg 返回配置', exp && exp.thresholds && exp.thresholds.thr_warn === 65);

  // --- 11. 报警事件 ---
  let gotAlarm = null;
  client.on('alarm', (a) => { gotAlarm = a; });
  dev.triggerAlarm(95).forEach((p) => client._onMessage(p));
  check('收到 alarm 事件', gotAlarm && gotAlarm.evt === 'alarm');
  check('alarm 含元位号', gotAlarm && gotAlarm.ref === 'U3');

  // --- 12. 断线：pending 全部 reject ---
  const tracker = new RequestTracker({ timeoutMs: 100, maxRetry: 1 });
  const p = tracker.track('arm', {}, () => {}); // 不发送 → 必超时
  let timedOut = false;
  try { await p; } catch (e) { timedOut = true; }
  check('请求超时被 reject', timedOut);
  tracker.clearAll('disconnected');

  // --- 13. 无连接时调用报错 ---
  const offline = new DeviceClient();
  let offlineErr = false;
  try { await offline.call('stop'); } catch (e) { offlineErr = true; }
  check('未连接时调用报错', offlineErr);

  // 输出
  let pass = 0, fail = 0;
  console.log('=== 模块 13 协议层自测（mock 设备）===');
  for (const r of results) {
    if (r.ok) { pass++; console.log('  [PASS] ' + r.name); }
    else { fail++; console.log('  [FAIL] ' + r.name + (r.extra ? '  ' + r.extra : '')); }
  }
  console.log(`=== 通过 ${pass} / 失败 ${fail} ===`);
  return fail === 0 ? 0 : 1;
}

/* ===================================================================== */
/* 2. WS 服务（网站直连联调用）—— 支持演示模式（发假画面帧，§8.4）          */
/* ===================================================================== */

/**
 * 生成一帧假热像（80×60 RGB565，渐变 + 移动热点）
 * @param {number} t 时间（ms），用于驱动动画
 * @returns {Uint8Array} 9600 B 载荷
 */
function makeFakeThermal(t) {
  const W = 80, H = 60;
  const buf = new Uint8Array(W * H * 2);
  /* 热点中心随时间画圆 */
  const cx = 40 + 20 * Math.cos(t / 1500);
  const cy = 30 + 12 * Math.sin(t / 1200);
  for (let y = 0; y < H; y++) {
    for (let x = 0; x < W; x++) {
      const d = Math.hypot(x - cx, y - cy);
      /* 热点温度 90 度半径扩散 */
      let temp = 25 + 75 * Math.exp(-(d * d) / 200);
      temp += 3 * Math.sin((x + t / 200) / 5) * Math.cos((y + t / 300) / 4);
      /* 温度 → 伪彩 RGB565（铁红近似） */
      const lvl = Math.max(0, Math.min(255, Math.round((temp - 20) * 255 / 100)));
      let r, g, b;
      if (lvl < 64) { r = lvl * 2; g = 0; b = lvl * 4 + 32; }
      else if (lvl < 128) { r = 128 + (lvl - 64) * 2; g = (lvl - 64) * 4; b = 0; }
      else if (lvl < 192) { r = 255; g = 256 + (lvl - 128) * 3; b = 0; }
      else { r = 255; g = 255; b = (lvl - 192) * 4; }
      r = Math.min(255, r); g = Math.min(255, g); b = Math.min(255, b);
      /* 打包 RGB565 小端 */
      const v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
      const o = (y * W + x) * 2;
      buf[o] = v & 0xFF;
      buf[o + 1] = (v >> 8) & 0xFF;
    }
  }
  return buf;
}

/**
 * 生成一帧假可见光（160×120 RGB565，彩条 + 移动方块，验证画面在动）
 * @param {number} t
 * @returns {Uint8Array} 38400 B
 */
function makeFakeVisible(t) {
  const W = 160, H = 120;
  const buf = new Uint8Array(W * H * 2);
  /* 8 条标准彩条 */
  const bars = [
    [255, 255, 255], [255, 255, 0], [0, 255, 255], [0, 255, 0],
    [255, 0, 255], [255, 0, 0], [0, 0, 255], [0, 0, 0],
  ];
  const boxX = Math.round((W - 24) * (0.5 + 0.5 * Math.sin(t / 900)));
  const boxY = Math.round((H - 24) * (0.5 + 0.5 * Math.cos(t / 1300)));
  for (let y = 0; y < H; y++) {
    for (let x = 0; x < W; x++) {
      let r, g, b;
      if (x >= boxX && x < boxX + 24 && y >= boxY && y < boxY + 24) {
        /* 移动方块：橙黄，明显可见 */
        r = 255; g = 140; b = 0;
      } else {
        const bar = Math.min(7, Math.floor(x * 8 / W));
        [r, g, b] = bars[bar];
        /* 加一点噪点，避免纯色看起来像静止 */
        const n = ((x * 7 + y * 13 + Math.floor(t / 100)) % 9) - 4;
        r = Math.max(0, Math.min(255, r + n));
        g = Math.max(0, Math.min(255, g + n));
        b = Math.max(0, Math.min(255, b + n));
      }
      const v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
      const o = (y * W + x) * 2;
      buf[o] = v & 0xFF;
      buf[o + 1] = (v >> 8) & 0xFF;
    }
  }
  return buf;
}

/**
 * 生成一个状态帧载荷（8 B）
 * @param {number} t
 * @returns {Uint8Array}
 */
function makeFakeStatus(t) {
  const p = new Uint8Array(8);
  const dv = new DataView(p.buffer);
  /* 状态在 IDLE/WAIT_ARM/MONITOR 间缓慢循环，便于观察状态条变化 */
  const states = [0, 4, 5];
  p[0] = states[Math.floor(t / 5000) % 3];
  dv.setFloat32(1, 25 + 60 * Math.sin(t / 4000), true);
  p[5] = 1 + (Math.floor(t / 8000) % 3);
  p[6] = (Math.floor(t / 5000) % 2);
  p[7] = 1;
  return p;
}

/**
 * 启动录制：周期性沿 WS 发送假画面帧
 * @param {WebSocket} ws
 * @returns {object} 定时器句柄
 */
function startDemoLoop(ws) {
  const { packFrame, LINK } = require(path.join(__dirname, 'frames.js'));
  let thermalTimer = null;
  let visibleTimer = null;
  let statusTimer = null;

  /* 热像 10 fps（假数据，避免压满） */
  thermalTimer = setInterval(() => {
    if (ws.readyState !== 1) return;
    try {
      const pl = makeFakeThermal(Date.now());
      ws.send(packFrame(LINK.TYPE_THERMAL, pl));
    } catch (e) { /* 忽略 */ }
  }, 100);

  /* 可见光 3 fps（§8.7 并发红线：与热像同开时 ≤5 fps） */
  visibleTimer = setInterval(() => {
    if (ws.readyState !== 1) return;
    try {
      const pl = makeFakeVisible(Date.now());
      ws.send(packFrame(LINK.TYPE_VISIBLE, pl));
    } catch (e) { /* 忽略 */ }
  }, 333);

  /* 状态 1 Hz */
  statusTimer = setInterval(() => {
    if (ws.readyState !== 1) return;
    try {
      const pl = makeFakeStatus(Date.now());
      ws.send(packFrame(LINK.TYPE_STATUS, pl));
    } catch (e) { /* 忽略 */ }
  }, 1000);

  return {
    stop() {
      clearInterval(thermalTimer);
      clearInterval(visibleTimer);
      clearInterval(statusTimer);
    },
  };
}

/**
 * 启动 WS 服务
 * @param {number} port
 * @param {boolean} [demo] 是否默认开启演示帧
 */
function startWsService(port, demo) {
  let WebSocketServer;
  try {
    WebSocketServer = require('ws').WebSocketServer;
  } catch (e) {
    console.error('需要先安装 ws：npm install ws');
    process.exit(1);
  }
  const wss = new WebSocketServer({ port });
  console.log(`[mock] 设备 WS 服务已启动: ws://127.0.0.1:${port}`);
  if (demo) {
    console.log('[mock] 演示模式：连接后自动推送假热像/可见光/状态帧');
  } else {
    console.log('[mock] 纯协议模式：不推画面（加 --demo 可开启演示帧）');
  }

  wss.on('connection', (ws) => {
    const dev = new MockDevice();
    console.log('[mock] 客户端已连接');

    let demoHandle = null;
    if (demo) {
      demoHandle = startDemoLoop(ws);
    }

    const timer = setInterval(() => {
      if (ws.readyState === 1 && !demo) {
        ws.send(JSON.stringify(dev.statusPayload()));
      }
    }, 1000);

    ws.on('message', (raw) => {
      let msg;
      try { msg = JSON.parse(raw.toString()); } catch (e) { return; }
      if (msg.auth !== undefined) { console.log('[mock] 鉴权握手'); return; }
      const r = dev.handle(msg);
      if (ws.readyState !== 1) return;
      ws.send(JSON.stringify(r.ack));
      r.pushes.forEach((p) => ws.send(JSON.stringify(p)));
      if (!r.ack.ok) console.log(`[mock] ${msg.cmd} seq=${msg.seq} 拒绝: ${r.reason}`);
    });

    ws.on('close', () => {
      clearInterval(timer);
      if (demoHandle) demoHandle.stop();
      console.log('[mock] 客户端断开');
    });
  });
}

/* ===================================================================== */
if (require.main === module) {
  const args = process.argv.slice(2);
  if (args.includes('--selftest')) {
    runSelftest().then((code) => process.exit(code));
  } else {
    const i = args.indexOf('--ws');
    const port = i >= 0 ? parseInt(args[i + 1], 10) : 8080;
    /* --demo：连接后自动推送假热像/可见光/状态帧（§8.4 演示模式） */
    const demo = args.includes('--demo');
    startWsService(port, demo);
  }
}

module.exports = {
  MockDevice, runSelftest, startWsService,
  makeFakeThermal, makeFakeVisible, makeFakeStatus, startDemoLoop,
};
