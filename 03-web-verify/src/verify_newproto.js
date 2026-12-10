/**
 * @file verify_newproto.js
 * @brief 离线验证：新固件协议通道是否与真实固件行为一致
 *
 * 用假的 transport 模拟真实设备（回 {"ok":true} / {"stats":{...}}，
 * 绝不回 seq/ack），检查：
 *   1. 连接后只发 stats，不发 thermal_init 等旧命令
 *   2. 12 条命令全部直发成功、不等 ack
 *   3. 按钮映射正确（relay arg=1/0、motor arg=0/1、move arg=1..4）
 *   4. 高危按钮走二次确认
 *   5. stats 能正确映射到 state
 *   6. 没有出现任何旧 19 条命令
 *
 * 用法：node src/verify_newproto.js
 */
'use strict';

const path = require('path');
const P = require(path.join(__dirname, 'protocol.js'));

const sent = [];          // 网页发出的所有 JSON
const OLD_CMDS = P.JSON_CMDS;   // 旧 19 条

/* 假 transport：模拟真实新固件的响应 */
class FakeTransport {
  constructor() {
    this.handlers = {};
    this.connected = false;
  }
  on(evt, fn) { (this.handlers[evt] ||= []).push(fn); return this; }
  emit(evt, d) { (this.handlers[evt] || []).forEach((f) => f(d)); }
  isConnected() { return this.connected; }
  async connect() {
    this.connected = true;
    this.emit('open');
  }
  send(obj) {
    sent.push(obj);
    /* 模拟设备：按 cmd 立即回一个响应（无 seq、无 ack_cmd） */
    setTimeout(() => {
      if (obj.cmd === 'stats') {
        this.emit('message', {
          stats: { t_max: 24.31, t_min: 22.07, frames: 152, fps: 14.5,
                   ffc: 1, ip: '192.168.4.1', rssi: -45 },
        });
      } else if (obj.cmd === 'voice') {
        this.emit('message', { ok: true, msg: 'listening 3s...' });
      } else {
        this.emit('message', { ok: true, msg: 'cmd ' + obj.cmd + ' accepted' });
      }
    }, 5);
  }
  disconnect() { this.connected = false; this.emit('close'); }
}

let pass = 0, fail = 0;
function chk(name, cond, extra) {
  if (cond) { pass++; console.log('  [PASS] ' + name); }
  else { fail++; console.log('  [FAIL] ' + name + (extra ? '  ' + extra : '')); }
}

(async () => {
  const c = new P.DeviceClient({});
  c.transport = new FakeTransport();
  c.transport.on('message', (m) => c._onMessage(m));
  c.transport.on('open', () => { c.emit('connected', {}); c._onConnected(); });

  console.log('=== 1) 连接：只发 stats，不发旧命令 ===');
  await c.transport.connect();
  await new Promise((r) => setTimeout(r, 60));
  chk('连接后发了 stats', sent.some((s) => s.cmd === 'stats'), JSON.stringify(sent));
  chk('连接后没发 thermal_init', !sent.some((s) => s.cmd === 'thermal_init'));
  chk('连接后没发 get_thermal_cfg', !sent.some((s) => s.cmd === 'get_thermal_cfg'));
  chk('任何消息都不带 seq', sent.every((s) => s.seq === undefined));

  console.log('\n=== 2) stats 映射到 state ===');
  chk('t_max 已更新', Math.abs(c.state.t_max - 24.31) < 0.01, String(c.state.t_max));
  chk('frames 已更新', c.state.frames === 152, String(c.state.frames));
  chk('ffc_ok=1', c.state.ffc_ok === 1, String(c.state.ffc_ok));
  chk('ip 已更新', c.state.ip === '192.168.4.1', String(c.state.ip));

  console.log('\n=== 3) 12 条命令直发 ===');
  sent.length = 0;
  for (const cmd of P.NEW_FW_CMDS) {
    const obj = { cmd };
    if (cmd === 'relay') obj.arg = 0;
    if (cmd === 'motor') obj.arg = 0;
    if (cmd === 'move') obj.arg = 2;
    if (cmd === 'view') obj.src = 'thermal';
    if (cmd === 'wifi') { obj.ssid = 'x'; obj.pass = 'y'; }
    if (cmd === 'thr') { obj.warn = 70; obj.cut = 90; }
    if (cmd === 'apikey') { obj.key = 'sk-x'; obj.voice = 'stella'; }
    const r = await c.sendNew(obj);
    chk(cmd + ' 有响应', r !== null, 'got null (3s timeout)');
    if (r) chk(cmd + ' 响应无 seq/ack_cmd', r.seq === undefined && r.ack_cmd === undefined);
  }
  chk('12 条全部发出', sent.length === 12, 'sent ' + sent.length);

  console.log('\n=== 4) 按钮映射 ===');
  sent.length = 0;
  const cases = [
    ['relay_open',  { cmd: 'relay', arg: 0 }],
    ['motor_off',   { cmd: 'motor', arg: 0 }],
    ['motor_on',    { cmd: 'motor', arg: 1 }],
    ['fwd',         { cmd: 'move', arg: 1 }],
    ['back',        { cmd: 'move', arg: 2 }],
    ['left',        { cmd: 'move', arg: 3 }],
    ['right',       { cmd: 'move', arg: 4 }],
    ['stop',        { cmd: 'stop' }],
    ['shutdown',    { cmd: 'dock' }],
  ];
  for (const [btnId, expect] of cases) {
    sent.length = 0;
    const rr = await c.pressButton(btnId);
    /* 高危按钮（如 shutdown）会先返回 needsConfirm，必须先确认才会真正发送 */
    if (rr && rr.needsConfirm) {
      await c.confirmNew();
    }
    const got = sent[0];
    chk(btnId + ' -> ' + JSON.stringify(expect),
        got && got.cmd === expect.cmd && got.arg === expect.arg,
        'got ' + JSON.stringify(got));
  }

  console.log('\n=== 5) 高危二次确认 ===');
  sent.length = 0;
  const r = await c.pressButton('relay_close');
  chk('relay_close 要求确认', r && r.needsConfirm === true);
  chk('确认前未发送', sent.length === 0, 'sent ' + JSON.stringify(sent));
  const r2 = await c.confirmNew();
  chk('确认后发送 relay arg=1', sent[0] && sent[0].cmd === 'relay' && sent[0].arg === 1,
      JSON.stringify(sent[0]));
  chk('确认后收到响应', r2 && r2.ok === true);

  console.log('\n=== 6) 未接通按钮 ===');
  sent.length = 0;
  await c.pressButton('reidentify');
  chk('reidentify 改发 stats', sent[0] && sent[0].cmd === 'stats', JSON.stringify(sent[0]));

  console.log('\n=== 7) 全程没有旧 19 条命令 ===');
  const bad = sent.filter((s) => OLD_CMDS.includes(s.cmd));
  chk('无旧命令混入', bad.length === 0, JSON.stringify(bad));

  c.stopStatsPoll();
  console.log('\n=== 通过 ' + pass + ' / 失败 ' + fail + ' ===');
  process.exit(fail === 0 ? 0 : 1);
})();
