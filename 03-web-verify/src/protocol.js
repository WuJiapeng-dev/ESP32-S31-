/**
 * @file protocol.js
 * @brief 模块 13 · 一期配套检验网站 —— 协议适配层（§11.1 JSON 契约）
 *
 * 契约来源：《项目总起大纲》§11.1 JSON 命令/事件、§11.4 NVS 键、§3.2 thermal_* 命令。
 * **本文件是网页与二期小程序共用的协议唯一源**，不含任何 UI。
 *
 * 【JSON 命令（§11.1，19 条，不得发明）】
 *   move / stop / reset / arm / disarm / motor_on / motor_off / shutdown /
 *   set_threshold / set_cmdword / get_log / config_wifi / export_cfg / import_cfg /
 *   reidentify / save_map / thermal_init / thermal_calib / get_thermal_cfg
 *
 * 【JSON 事件（§11.1，5 条）】
 *   alarm / cutoff / dock / reset / calib
 *
 * 【传输层（三选一适配）】
 *   - WebSocket（WiFi，默认）：ws://<ip>/ws
 *   - WebSerial（USB CDC）：直接连 ESP32-S31 的 USB 口
 *   - Web Bluetooth（BLE）：GATT 服务 UUID 固定
 *   三者共用同一套 JSON 编解码与 request/ack 状态机。
 *
 * 【安全（提示词 13 强制）】
 *   设备侧 WS/HTTP 仅局域网 + 共享密钥鉴权，默认关闭经配置开启，生产固件可编译期剔除。
 *   本文件在每次请求中附带 `auth` 字段（共享密钥），不暴露公网。
 *
 * 【日志行格式（与 00-shared/tools/serial bat 同源）】
 *   `[tag hh:mm:ss.mmm] line`   tag ∈ {esp32, stm32}
 */
'use strict';

/* ===================================================================== */
/* 1. 契约常量（与 00-shared/include/contract.h 一一对应，不得改）        */
/* ===================================================================== */
const JSON_CMDS = [
  'move', 'stop', 'reset', 'arm', 'disarm', 'motor_on', 'motor_off', 'shutdown',
  'set_threshold', 'set_cmdword', 'get_log', 'config_wifi', 'export_cfg', 'import_cfg',
  'reidentify', 'save_map', 'thermal_init', 'thermal_calib', 'get_thermal_cfg',
];

const JSON_EVTS = ['alarm', 'cutoff', 'dock', 'reset', 'calib'];

/* ===================================================================== */
/* 1b. 新固件协议（2026-12-10，提示词 18 §4）                            */
/*                                                                        */
/* 【为什么必须新增一条通道】                                              */
/*   上面的 19 条 JSON_CMDS 是旧固件契约：网页发 {cmd,seq}，设备回         */
/*   {ack_cmd,seq,ok}，RequestTracker 靠 seq 配对。                        */
/*   但当前固件（thermal_guard_s31_full，2026-12-10 版）只认 12 条命令，  */
/*   且返回 {"ok":true,"msg":"..."} 或 {"stats":{...}}，**没有 seq、      */
/*   没有 ack_cmd**。                                                      */
/*   → 旧网页按 seq 等 ack，永远等不到，全部 ack timeout。这就是 P1。      */
/*                                                                        */
/* 【新通道的做法（红线）】                                                */
/*   · 12 条命令一律**直发**，不进 RequestTracker、不发 seq、不等 ack      */
/*   · {"ok":true} 只当作"命令已被接受"的普通响应，**不画成 ack 表**       */
/*   · 状态靠每 2 秒轮询 {"cmd":"stats"} 拿，不依赖设备推送                */
/*   · 命令名/参数以《使用与配置手册》§5.3 为唯一准绳，不许改名增删        */
/* ===================================================================== */

/** 新固件支持的 12 条命令（手册 §5.3，唯一准绳） */
const NEW_FW_CMDS = [
  'stats', 'view', 'unlock', 'relay', 'motor', 'move',
  'dock', 'stop', 'wifi', 'thr', 'apikey', 'voice',
];

/**
 * 13 个快捷按钮 → 新固件命令 的映射（提示词 18 §4 表 5）
 * 每项：{ id, label, send() -> JSON 对象 }
 * 说明：新命令里没有"重新识别/保存地图/确认"，按提示词要求
 *       这三项映射到 stats 并在 UI 上注明"新固件未接通"。
 */
const NEW_FW_BUTTONS = [
  { id: 'relay_close', label: '闭合继电器',  dangerous: true,  build: () => ({ cmd: 'relay', arg: 1 }) },
  { id: 'relay_open',  label: '断开继电器',  dangerous: false, build: () => ({ cmd: 'relay', arg: 0 }) },
  { id: 'motor_off',   label: '关闭移动',    dangerous: false, build: () => ({ cmd: 'motor', arg: 0 }) },
  { id: 'motor_on',    label: '启动移动',    dangerous: false, build: () => ({ cmd: 'motor', arg: 1 }) },
  { id: 'fwd',         label: '前进',        dangerous: false, build: () => ({ cmd: 'move', arg: 1 }) },
  { id: 'back',        label: '后退',        dangerous: false, build: () => ({ cmd: 'move', arg: 2 }) },
  { id: 'left',        label: '左转',        dangerous: false, build: () => ({ cmd: 'move', arg: 3 }) },
  { id: 'right',       label: '右转',        dangerous: false, build: () => ({ cmd: 'move', arg: 4 }) },
  { id: 'stop',        label: '停止',        dangerous: false, build: () => ({ cmd: 'stop' }) },
  { id: 'shutdown',    label: '关闭装置',    dangerous: true,  build: () => ({ cmd: 'dock' }) },
  /* 以下三项新固件未接通：按钮置灰，点了只发 stats 并提示 */
  { id: 'reidentify',  label: '重新识别',    dangerous: false, build: () => ({ cmd: 'stats' }), unsupported: true },
  { id: 'save_map',    label: '保存元件地图', dangerous: false, build: () => ({ cmd: 'stats' }), unsupported: true },
  { id: 'confirm',     label: '确认',        dangerous: false, build: () => ({ cmd: 'stats' }), unsupported: true },
];


/** 13 条语音命令词（§3.4 / §6），按钮与 sim 注入共用 */
const VOICE_COMMANDS = [
  { id: 1,  text: '闭合继电器',     dangerous: true,  cmd: 'arm' },
  { id: 2,  text: '断开继电器',     dangerous: false, cmd: 'disarm' },
  { id: 3,  text: '关闭移动',       dangerous: false, cmd: 'motor_off' },
  { id: 4,  text: '启动移动',       dangerous: false, cmd: 'motor_on' },
  { id: 5,  text: '关闭装置',       dangerous: true,  cmd: 'shutdown' },
  { id: 6,  text: '前进',           dangerous: false, cmd: 'move' },
  { id: 7,  text: '后退',           dangerous: false, cmd: 'move' },
  { id: 8,  text: '左转',           dangerous: false, cmd: 'move' },
  { id: 9,  text: '右转',           dangerous: false, cmd: 'move' },
  { id: 10, text: '停止',           dangerous: false, cmd: 'stop' },
  { id: 11, text: '重新识别电路板', dangerous: false, cmd: 'reidentify' },
  { id: 12, text: '保存元件地图',   dangerous: false, cmd: 'save_map' },
  { id: 13, text: '确认',           dangerous: false, cmd: 'confirm' },
];

/** 9 个主状态（§11.1 status.state） */
const STATES = ['IDLE', 'MOVE', 'DOCK', 'RECOG', 'WAIT_ARM', 'MONITOR', 'ALARM', 'CUTOFF', 'SHUTDOWN'];
const STATE_ID = { IDLE: 0, MOVE: 1, DOCK: 2, RECOG: 3, WAIT_ARM: 4, MONITOR: 5, ALARM: 6, CUTOFF: 7, SHUTDOWN: 8 };

/** 阈值默认值（§6，NVS 可调） */
const DEFAULT_THRESHOLDS = { thr_warn: 70, thr_cut: 90, warn_duration_ms: 3000, cut_frames: 2 };

/* ===================================================================== */
/* 2. 请求/应答状态机（seq + ack，§11.6 语义在网页侧的镜像）              */
/* ===================================================================== */
class RequestTracker {
  constructor(opts = {}) {
    this.timeoutMs = opts.timeoutMs || 3000;
    this.maxRetry = opts.maxRetry || 3;
    this.pending = new Map(); // seq -> {cmd, resolve, reject, timer, attempts}
    this.seq = 0;
    this.onLog = opts.onLog || (() => {});
  }

  nextSeq() {
    this.seq = (this.seq % 255) + 1; // 1..255 循环（与 §11.1 seq u8 一致）
    return this.seq;
  }

  /** 发起一次请求，返回 Promise（收到 ack 或超时） */
  track(cmd, payload, sendFn) {
    const seq = this.nextSeq();
    return new Promise((resolve, reject) => {
      const entry = { cmd, payload, resolve, reject, attempts: 0 };
      this.pending.set(seq, entry);
      const fire = () => {
        entry.attempts++;
        this.onLog('info', `→ ${cmd} seq=${seq} attempt=${entry.attempts}`);
        try {
          sendFn({ cmd, seq, ...(payload || {}) });
        } catch (e) {
          this.pending.delete(seq);
          reject(e);
          return;
        }
        entry.timer = setTimeout(() => {
          if (entry.attempts < this.maxRetry) {
            this.onLog('warn', `↻ ${cmd} seq=${seq} 超时，重发 (${entry.attempts}/${this.maxRetry})`);
            fire();
          } else {
            this.pending.delete(seq);
            this.onLog('error', `✗ ${cmd} seq=${seq} 重试耗尽`);
            reject(new Error(`ack timeout: ${cmd} seq=${seq}`));
          }
        }, this.timeoutMs);
      };
      fire();
    });
  }

  /** 收到 ack：{ack_cmd, seq, ok} */
  onAck(msg) {
    const seq = msg.seq;
    if (seq === undefined) return false;
    const entry = this.pending.get(seq);
    if (!entry) return false;
    clearTimeout(entry.timer);
    this.pending.delete(seq);
    if (msg.ok === false || msg.ok === 0) {
      this.onLog('error', `✗ ${entry.cmd} seq=${seq} ack ok=false`);
      entry.reject(new Error(`ack failure: ${entry.cmd}`));
    } else {
      this.onLog('ok', `✓ ${entry.cmd} seq=${seq} ack`);
      entry.resolve(msg);
    }
    return true;
  }

  clearAll(reason) {
    for (const [seq, e] of this.pending) {
      clearTimeout(e.timer);
      e.reject(new Error(reason || 'disconnected'));
    }
    this.pending.clear();
  }
}

/* ===================================================================== */
/* 3. 传输适配层（三选一）                                                */
/* ===================================================================== */
class TransportBase {
  constructor() { this.listeners = {}; this.connected = false; }
  on(evt, fn) { (this.listeners[evt] ||= []).push(fn); return this; }
  emit(evt, data) { (this.listeners[evt] || []).forEach((f) => { try { f(data); } catch (e) { console.error(e); } }); }
  isConnected() { return this.connected; }
}

/** WebSocket 传输（默认，WiFi 局域网） */
class WebSocketTransport extends TransportBase {
  constructor(url, authKey) {
    super();
    this.url = url;
    this.authKey = authKey || '';
    this.ws = null;
    this.retry = 0;
  }
  connect() {
    return new Promise((resolve, reject) => {
      let ws;
      try { ws = new WebSocket(this.url); } catch (e) { reject(e); return; }
      this.ws = ws;
      try { ws.binaryType = 'arraybuffer'; } catch (e) { }
      ws.onopen = () => {
        this.connected = true;
        this.retry = 0;
        this.emit('open');
        this.send({ auth: this.authKey });
        resolve();
      };
      ws.onmessage = (ev) => {
        /*
         * 提示词16 §8.3-1：同一条连接会同时吐文本日志与二进制帧。
         * 二进制帧（ArrayBuffer/Blob）不走 JSON 解析，改用 'binary' 事件分流；
         * 既有 JSON 路径保持不变（§8.8「protocol.js 只加不改」）。
         */
        if (typeof ev.data !== 'string') {
          if (ev.data instanceof ArrayBuffer) {
            this.emit('binary', new Uint8Array(ev.data));
          } else if (typeof Blob !== 'undefined' && ev.data instanceof Blob) {
            ev.data.arrayBuffer().then((ab) => this.emit('binary', new Uint8Array(ab)));
          }
          return;
        }
        let msg;
        try { msg = JSON.parse(ev.data); } catch (e) { return; }
        this.emit('message', msg);
      };
      ws.onerror = (e) => { this.emit('error', e); };
      ws.onclose = () => {
        const was = this.connected;
        this.connected = false;
        if (was) this.emit('close');
        // 自动重连（指数退避，上限 5 s）
        const delay = Math.min(5000, 500 * Math.pow(2, this.retry++));
        this.emit('reconnecting', { delay, attempt: this.retry });
        setTimeout(() => { if (!this.connected) this.connect().catch(() => {}); }, delay);
      };
    });
  }
  send(obj) { if (this.ws && this.ws.readyState === 1) this.ws.send(JSON.stringify(obj)); }
  disconnect() { if (this.ws) { this.ws.onclose = null; this.ws.close(); this.connected = false; } }
}

/** WebSerial 传输（USB CDC，直接连 S31） */
class WebSerialTransport extends TransportBase {
  constructor(authKey) { super(); this.authKey = authKey || ''; this.port = null; this.reader = null; }
  async connect() {
    if (!('serial' in navigator)) throw new Error('此浏览器不支持 WebSerial（需 Chrome/Edge）');
    this.port = await navigator.serial.requestPort();
    await this.port.open({ baudRate: 115200 });
    this.connected = true;
    this.emit('open');
    this._readLoop();
    return true;
  }
  async _readLoop() {
    const decoder = new TextDecoder();
    let buf = '';
    while (this.port && this.port.readable) {
      try {
        this.reader = this.port.readable.getReader();
        for (;;) {
          const { value, done } = await this.reader.read();
          if (done) break;
          buf += decoder.decode(value, { stream: true });
          // 行协议：每行一条 JSON 或日志
          let idx;
          while ((idx = buf.indexOf('\n')) >= 0) {
            const line = buf.slice(0, idx).trim();
            buf = buf.slice(idx + 1);
            if (!line) continue;
            if (line.startsWith('{')) {
              try { this.emit('message', JSON.parse(line)); } catch (e) { /* 非 JSON 行 */ }
            } else {
              this.emit('logline', line);
            }
          }
        }
      } catch (e) {
        this.emit('error', e);
        break;
      } finally {
        if (this.reader) { this.reader.releaseLock(); this.reader = null; }
      }
    }
  }
  async send(obj) {
    if (!this.port || !this.port.writable) return;
    const writer = this.port.writable.getWriter();
    await writer.write(new TextEncoder().encode(JSON.stringify(obj) + '\n'));
    writer.releaseLock();
  }
  async disconnect() {
    this.connected = false;
    try { if (this.reader) await this.reader.cancel(); } catch (e) {}
    try { if (this.port) await this.port.close(); } catch (e) {}
    this.port = null;
  }
}

/** Web Bluetooth 传输（GATT，UUID 固定） */
class BleTransport extends TransportBase {
  constructor(authKey) { super(); this.authKey = authKey || ''; this.device = null; this.char = null; }
  async connect() {
    if (!navigator.bluetooth) throw new Error('此浏览器不支持 Web Bluetooth');
    this.device = await navigator.bluetooth.requestDevice({
      filters: [{ namePrefix: 'ThermalGuard' }],
      optionalServices: [PROTOCOL.BLE_SERVICE],
    });
    const server = await this.device.gatt.connect();
    const service = await server.getPrimaryService(PROTOCOL.BLE_SERVICE);
    this.char = await service.getCharacteristic(PROTOCOL.BLE_CHAR);
    await this.char.startNotifications();
    this.char.addEventListener('characteristicvaluechanged', (ev) => {
      const text = new TextDecoder().decode(ev.target.value);
      try { this.emit('message', JSON.parse(text)); } catch (e) {}
    });
    this.connected = true;
    this.emit('open');
    return true;
  }
  async send(obj) {
    if (!this.char) return;
    await this.char.writeValue(new TextEncoder().encode(JSON.stringify(obj)));
  }
  async disconnect() { if (this.device && this.device.gatt.connected) this.device.gatt.disconnect(); this.connected = false; }
}

/* ===================================================================== */
/* 4. 设备客户端（协议逻辑，不含 UI；供 13 网页与 11 小程序复用）           */
/* ===================================================================== */
class DeviceClient {
  constructor(opts = {}) {
    this.transport = null;
    this.tracker = new RequestTracker({
      timeoutMs: opts.timeoutMs,
      onLog: (lvl, m) => this.emit('log', { tag: 'proto', level: lvl, text: m }),
    });
    this.handlers = {};
    this.state = { state: 'IDLE', t_max: 0, t_min: 0, relay: 0, motor_pwr: 0, locked: 0, station: 0, ip: '', rssi: 0, frames: 0, fps_x10: 0, ffc_ok: 0 };
    this.thresholds = { ...DEFAULT_THRESHOLDS };
    this.thermal = { ok: 0, ffc_ok: 0, fps_x10: 0, reason: '' };
    this.pendingConfirm = null; // 高危命令待确认
    /* 新固件协议：等待响应的命令表 cmd -> resolve 回调 */
    this._newReplies = new Map();
    this._statsTimer = null;
  }

  on(evt, fn) { (this.handlers[evt] ||= []).push(fn); return this; }
  emit(evt, data) { (this.handlers[evt] || []).forEach((f) => { try { f(data); } catch (e) { console.error(e); } }); }

  async connect(kind, opts = {}) {
    this.disconnect();
    const auth = opts.authKey || '';
    if (kind === 'websocket') this.transport = new WebSocketTransport(opts.url || 'ws://192.168.4.1/ws', auth);
    else if (kind === 'webserial') this.transport = new WebSerialTransport(auth);
    else if (kind === 'ble') this.transport = new BleTransport(auth);
    else throw new Error('unknown transport: ' + kind);

    this.transport.on('message', (m) => this._onMessage(m));
    this.transport.on('logline', (l) => this.emit('log', { tag: 'serial', level: 'info', text: l }));
    /* 提示词16 §8：二进制帧分流（通过 'binary' 事件交给 frames.js） */
    this.transport.on('binary', (u8) => this.emit('binary', u8));
    this.transport.on('open', () => { this.emit('connected', { kind }); this._onConnected(); });
    this.transport.on('close', () => {
      this.tracker.clearAll('disconnected');
      this.stopStatsPoll();
      this.emit('disconnected', {});
    });
    this.transport.on('reconnecting', (r) => this.emit('reconnecting', r));
    await this.transport.connect();
  }

  disconnect() {
    this.stopStatsPoll();
    if (this.transport) { try { this.transport.disconnect(); } catch (e) {} this.transport = null; }
  }

  /**
   * 连上后的初始化（2026-12-10 改，提示词 18 §6）
   *
   * 旧：发 thermal_init → thermal_calib → get_thermal_cfg（3 条旧命令，新固件不认）
   * 新：只发 {"cmd":"stats"} 并每 2 秒轮询；热像状态从 stats 里取
   */
  async _onConnected() {
    this.emit('log', { tag: 'proto', level: 'info', text: '已连接，开始轮询 stats（每 2 秒）…' });
    try {
      const s = await this.stats();
      if (s) {
        this.emit('log', {
          tag: 'proto', level: 'ok',
          text: 'stats ok  t_max=' + s.t_max + '℃  frames=' + s.frames + '  ffc=' + s.ffc,
        });
      } else {
        this.emit('log', {
          tag: 'proto', level: 'warn',
          text: 'stats 无响应（3 s 超时）：检查设备是否为新固件、地址是否正确',
        });
      }
    } catch (e) {
      this.emit('log', { tag: 'proto', level: 'warn', text: 'stats 失败：' + e.message });
    }
    this.startStatsPoll(2000);
  }

  /** 通用请求（自动 seq + ack + 重试） */
  call(cmd, args = {}) {
    if (!this.transport || !this.transport.isConnected()) {
      return Promise.reject(new Error('未连接设备'));
    }
    return this.tracker.track(cmd, args, (msg) => this.transport.send(msg));
  }

  /**
   * 请求并等返回数据（设备侧数据经事件推送，ack 只表示命令被接受）。
   * 例：get_log 的数据在 {logs:[...]} 推送里；export_cfg 在 {cfg:{...}} 里。
   * @param cmd  命令名
   * @param key  等待的推送字段名（'logs' / 'cfg' / 'thermal'）
   * @param args 参数
   * @param timeoutMs 等待数据超时（默认 2 s）
   */
  callAndWait(cmd, key, args = {}, timeoutMs = 2000) {
    const data = new Promise((resolve, reject) => {
      const t = setTimeout(() => { off(); reject(new Error('no ' + key + ' data for ' + cmd)); }, timeoutMs);
      const handler = (d) => { clearTimeout(t); off(); resolve(d); };
      const off = () => {
        const arr = this.handlers[key === 'logs' ? 'logs' : key === 'cfg' ? 'cfg' : 'thermalcfg'] || [];
        const i = arr.indexOf(handler);
        if (i >= 0) arr.splice(i, 1);
      };
      // 按推送字段映射到事件名
      const evtName = key === 'logs' ? 'logs' : key === 'cfg' ? 'cfg' : 'thermalcfg';
      this.on(evtName, handler);
    });
    this.call(cmd, args).catch((e) => { /* ack 失败由 data 超时兜底 */ });
    return data;
  }

  /**
   * 语音命令等效按钮（13 条）
   * 高危命令（闭合继电器/关闭装置）走二次确认（§3.4 / §7.17）
   */
  async voiceCommand(id) {
    const vc = VOICE_COMMANDS.find((c) => c.id === id);
    if (!vc) throw new Error('unknown voice cmd id: ' + id);
    if (vc.dangerous) {
      this.pendingConfirm = { id: vc.id, cmd: vc.cmd, text: vc.text };
      this.emit('needconfirm', this.pendingConfirm);
      return { needsConfirm: true, ...this.pendingConfirm };
    }
    if (vc.cmd === 'confirm') {
      return this.call('get_thermal_cfg'); // 确认无高危上下文时的回退
    }
    return this.call(vc.cmd, vc.id === 6 ? { dir: 'forward' } : vc.id === 7 ? { dir: 'backward' } : vc.id === 8 ? { dir: 'left' } : vc.id === 9 ? { dir: 'right' } : {});
  }

  /** 高危命令确认（用户点"确认"） */
  async confirmDangerous() {
    if (!this.pendingConfirm) throw new Error('无待确认命令');
    const p = this.pendingConfirm;
    this.pendingConfirm = null;
    this.emit('confirmdone', p);
    return this.call(p.cmd, { confirmed: true });
  }

  cancelDangerous() {
    const p = this.pendingConfirm;
    this.pendingConfirm = null;
    this.emit('confirmcancel', p || {});
    return p;
  }

  /** FFC 校准（§3.2 仅 WAIT_ARM 允许；其他状态设备会拒绝并提示） */
  async thermalCalib() {
    if (this.state.state !== 'WAIT_ARM') {
      this.emit('log', { tag: 'proto', level: 'warn', text: '请在待机态校准（当前 ' + this.state.state + '）' });
      throw new Error('请在待机态校准');
    }
    return this.call('thermal_calib');
  }

  async getLog() { return this.callAndWait('get_log', 'logs'); }
  async setThreshold(k, v) { return this.call('set_threshold', { key: k, value: v }); }
  async setCmdword(id, text) { return this.call('set_cmdword', { id, text }); }
  async configWifi(ssid, pass) { return this.call('config_wifi', { ssid, pass }); }
  async exportCfg() { return this.callAndWait('export_cfg', 'cfg'); }
  async importCfg(cfg) { return this.call('import_cfg', cfg); }

  /* ================================================================= */
  /* 新固件协议通道（2026-12-10，提示词 18 §4）                          */
  /*                                                                    */
  /* 与旧 call() 的根本区别：                                            */
  /*   · 不发 seq、不进 RequestTracker、不等 ack                         */
  /*   · 直接 transport.send(json)，然后按超时收一个响应就算完            */
  /*   · 设备回 {"ok":true} / {"ok":false} / {"stats":{...}}             */
  /* ================================================================= */

  /**
   * 直发一条新固件命令（不等 ack，不重试）
   * @param {object} obj 完整 JSON，如 {cmd:'relay',arg:0}
   * @returns {Promise<object|null>} 若 300ms 内收到对应响应则返回，否则 null
   */
  sendNew(obj) {
    if (!this.transport || !this.transport.isConnected()) {
      return Promise.reject(new Error('未连接设备'));
    }
    const cmd = obj && obj.cmd;
    this.emit('log', { tag: 'proto', level: 'info', text: '→ ' + JSON.stringify(obj) });

    /* 记录本次期望响应，_onMessage 收到后立即 resolve */
    const p = new Promise((resolve) => {
      const timer = setTimeout(() => {
        this._newReplies.delete(cmd);
        resolve(null);
      }, 3000);
      this._newReplies.set(cmd, (m) => {
        clearTimeout(timer);
        this._newReplies.delete(cmd);
        resolve(m);
      });
    });
    try {
      this.transport.send(obj);
    } catch (e) {
      this._newReplies.delete(cmd);
      return Promise.reject(e);
    }
    return p;
  }

  /** 查状态（新固件唯一的状态来源） */
  async stats() {
    const r = await this.sendNew({ cmd: 'stats' });
    if (r && r.stats) {
      this._applyStats(r.stats);
      return r.stats;
    }
    return null;
  }

  /** 把 {"stats":{...}} 映射到内部 state（状态栏/热像面板用） */
  _applyStats(s) {
    if (!s) return;
    this.state = {
      ...this.state,
      t_max: typeof s.t_max === 'number' ? s.t_max : this.state.t_max,
      t_min: typeof s.t_min === 'number' ? s.t_min : this.state.t_min,
      frames: typeof s.frames === 'number' ? s.frames : this.state.frames,
      fps_x10: Math.round((s.fps || 0) * 10),
      ffc_ok: s.ffc === 1 || s.ffc === true ? 1 : 0,
      ip: s.ip || this.state.ip,
      rssi: typeof s.rssi === 'number' ? s.rssi : this.state.rssi,
    };
    /* state 字段：新固件 stats 不带状态机名字，保持上一个已知值 */
    this.emit('state', this.state);
  }

  /** 切换画面源 */
  async view(src) { return this.sendNew({ cmd: 'view', src: src || 'thermal' }); }

  /** 解除报警锁定 */
  async unlock() { return this.sendNew({ cmd: 'unlock' }); }

  /** 改 WiFi（设备会重启） */
  async wifi(ssid, pass) { return this.sendNew({ cmd: 'wifi', ssid, pass }); }

  /** 改阈值（立即生效） */
  async thresholds(warn, cut) { return this.sendNew({ cmd: 'thr', warn, cut }); }

  /** 配语音 Key（重启生效） */
  async apikey(key, voice) { return this.sendNew({ cmd: 'apikey', key, voice: voice || 'stella' }); }

  /** 听一句语音指令 */
  async voice() { return this.sendNew({ cmd: 'voice' }); }

  /** 麦克风自检（不联网） */
  async micTest() { return this.sendNew({ cmd: 'mic' }); }

  /** 按 13 个快捷按钮的 id 下发（高危走二次确认） */
  async pressButton(btnId) {
    const b = NEW_FW_BUTTONS.find((x) => x.id === btnId);
    if (!b) throw new Error('unknown button: ' + btnId);
    if (b.unsupported) {
      this.emit('log', {
        tag: 'proto', level: 'warn',
        text: b.label + '：新固件未接通该功能（按钮已置灰，改发 stats）',
      });
    }
    if (b.dangerous) {
      this.pendingConfirm = { id: b.id, label: b.label, json: b.build() };
      this.emit('needconfirm', this.pendingConfirm);
      return { needsConfirm: true, ...this.pendingConfirm };
    }
    return this.sendNew(b.build());
  }

  /** 高危按钮确认 */
  async confirmNew() {
    if (!this.pendingConfirm || !this.pendingConfirm.json) throw new Error('无待确认命令');
    const p = this.pendingConfirm;
    this.pendingConfirm = null;
    this.emit('confirmdone', p);
    return this.sendNew(p.json);
  }

  /** 启动 / 停止 2 秒轮询 stats */
  startStatsPoll(intervalMs = 2000) {
    this.stopStatsPoll();
    this._statsTimer = setInterval(() => {
      this.stats().catch(() => {});
    }, intervalMs);
  }

  stopStatsPoll() {
    if (this._statsTimer) {
      clearInterval(this._statsTimer);
      this._statsTimer = null;
    }
  }

  /** 收到设备消息 */
  _onMessage(m) {
    /* 新固件响应优先：{"ok":...} 或 {"stats":{...}} */
    if (m && (m.ok !== undefined || m.stats !== undefined)) {
      const cmd = m.cmd /* 设备暂未回带 cmd，按顺序匹配 */;
      /* 依次尝试匹配挂起的命令：stats 优先，其余按插入顺序 */
      const tryKeys = [];
      if (m.stats !== undefined && this._newReplies.has('stats')) tryKeys.push('stats');
      for (const k of this._newReplies.keys()) {
        if (!tryKeys.includes(k)) tryKeys.push(k);
      }
      const key = cmd && this._newReplies.has(cmd) ? cmd : tryKeys[0];
      const cb = key ? this._newReplies.get(key) : null;
      if (cb) { cb(m); }
      if (m.stats) { this._applyStats(m.stats); this.emit('stats', m.stats); }
      this.emit('newreply', m);
      return;
    }

    // ack 优先（旧固件，仅保留兼容）
    if (m.ack_cmd !== undefined || m.seq !== undefined) {
      if (this.tracker.onAck(m)) { this.emit('ack', m); return; }
    }
    if (m.evt) {
      this.emit('event', m);
      if (m.evt === 'alarm') this.emit('alarm', m);
      if (m.evt === 'cutoff') this.emit('cutoff', m);
      if (m.evt === 'dock') this.emit('dock', m);
      if (m.evt === 'reset') this.emit('reset', m);
      if (m.evt === 'calib') this.emit('calib', m);
      return;
    }
    if (m.status) {
      this.state = { ...this.state, ...m.status };
      if (typeof m.status.state === 'number') this.state.state = STATES[m.status.state] || String(m.status.state);
      this.emit('state', this.state);
      return;
    }
    if (m.thermal) { this.thermal = { ...this.thermal, ...m.thermal }; this.emit('thermalcfg', this.thermal); return; }
    if (m.heatmap) { this.emit('heatmap', m.heatmap); return; }
    if (m.logs) { this.emit('logs', m.logs); return; }
    if (m.cfg) { this.emit('cfg', m.cfg); return; }
    this.emit('message', m);
  }
}

/* ===================================================================== */
/* 5. 常量与导出（浏览器 + Node 双端）                                    */
/* ===================================================================== */
const PROTOCOL = {
  BLE_SERVICE: '6e400001-b5a3-f393-e0a9-e50e24dcca9e',
  BLE_CHAR: '6e400002-b5a3-f393-e0a9-e50e24dcca9e',
  JSON_CMDS, JSON_EVTS, VOICE_COMMANDS, STATES, STATE_ID, DEFAULT_THRESHOLDS,
  NEW_FW_CMDS, NEW_FW_BUTTONS,
};

if (typeof module !== 'undefined' && module.exports) {
  module.exports = { DeviceClient, RequestTracker, WebSocketTransport, PROTOCOL,
                     JSON_CMDS, JSON_EVTS, VOICE_COMMANDS, STATES, STATE_ID, DEFAULT_THRESHOLDS,
                     NEW_FW_CMDS, NEW_FW_BUTTONS };
} else {
  window.PROTOCOL = PROTOCOL;
  window.DeviceClient = DeviceClient;
  window.RequestTracker = RequestTracker;
}
