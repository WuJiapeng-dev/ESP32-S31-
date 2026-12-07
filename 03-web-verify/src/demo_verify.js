/**
 * @file demo_verify.js
 * @brief 提示词 16 §8.4 验收：演示模式下热像与可见光都在动（无浏览器验证）
 *
 * 模拟浏览器行为：连上 mock WS 演示服务，用 frames.js 解析二进制帧，
 * 统计热像/可见光/状态帧数量与内容变化，验证"画面在动"。
 *
 * 用法：node src/demo_verify.js [--port 8812] [--seconds 6]
 */
'use strict';

const path = require('path');
const FRAMES = require(path.join(__dirname, 'frames.js'));

const args = process.argv.slice(2);
function argOf(name, def) {
  const i = args.indexOf(name);
  return i >= 0 && args[i + 1] ? args[i + 1] : def;
}
const PORT = parseInt(argOf('--port', '8812'), 10);
const SECONDS = parseInt(argOf('--seconds', '6'), 10);

let WebSocket;
try {
  WebSocket = require('ws');
} catch (e) {
  console.error('[FAIL] 缺少 ws 包。安装：pnpm add ws（在 03-web-verify 目录）');
  process.exit(1);
}

let pass = 0;
let fail = 0;
function check(name, cond, extra) {
  if (cond) { pass++; console.log('  [PASS] ' + name); }
  else { fail++; console.log('  [FAIL] ' + name + (extra ? '  ' + extra : '')); }
}

/* 统计 */
const stats = {
  thermalFrames: 0,
  visibleFrames: 0,
  statusFrames: 0,
  ackFrames: 0,
  crcErrors: 0,
  badLen: 0,
  thermalChanged: 0,
  visibleChanged: 0,
  bytesIn: 0,
};
let prevThermal = null;
let prevVisible = null;
let lastStatus = null;

const reader = new FRAMES.FrameReader({
  onFrame: (f) => {
    const L = FRAMES.LINK;
    if (f.type === L.TYPE_THERMAL && f.len === L.THERMAL_BYTES) {
      stats.thermalFrames++;
      const px = FRAMES.decodeRgb565(f.payload);
      if (prevThermal) {
        let diff = 0;
        for (let i = 0; i < px.length; i++) {
          if (px[i] !== prevThermal[i]) diff++;
        }
        if (diff > 0) stats.thermalChanged++;
      }
      prevThermal = px;
    } else if (f.type === L.TYPE_VISIBLE && f.len === L.VISIBLE_BYTES) {
      stats.visibleFrames++;
      const px = FRAMES.decodeRgb565(f.payload);
      if (prevVisible) {
        let diff = 0;
        for (let i = 0; i < px.length; i++) {
          if (px[i] !== prevVisible[i]) diff++;
        }
        if (diff > 0) stats.visibleChanged++;
      }
      prevVisible = px;
    } else if (f.type === L.TYPE_STATUS && f.len === L.STATUS_BYTES) {
      stats.statusFrames++;
      lastStatus = FRAMES.decodeStatus(f.payload);
    } else if (f.type === L.TYPE_ACK) {
      stats.ackFrames++;
    }
  },
  onLogLine: () => { /* 演示模式无日志 */ },
});

console.log('=== 提示词16 §8.4 演示模式验证（无浏览器）===');
console.log(`连接 ws://127.0.0.1:${PORT} ，采集 ${SECONDS} 秒 ...`);

const ws = new WebSocket(`ws://127.0.0.1:${PORT}`);
ws.binaryType = 'arraybuffer';

ws.on('open', () => {
  console.log('  已连接');
});

ws.on('message', (data) => {
  if (typeof data === 'string') {
    /* JSON 消息（ack 等），忽略 */
    return;
  }
  let u8;
  if (data instanceof Buffer) {
    u8 = new Uint8Array(data);
  } else if (data instanceof ArrayBuffer) {
    u8 = new Uint8Array(data);
  } else {
    return;
  }
  stats.bytesIn += u8.length;
  reader.feed(u8);
});

ws.on('error', (e) => {
  console.error('  WS 错误: ' + e.message);
  process.exit(1);
});

setTimeout(() => {
  ws.close();

  console.log('');
  console.log('--- 采集结果 ---');
  console.log('  收到总字节     : ' + stats.bytesIn);
  console.log('  热像帧 (0x01)  : ' + stats.thermalFrames + '，其中内容变化 ' + stats.thermalChanged);
  console.log('  可见光帧 (0x05): ' + stats.visibleFrames + '，其中内容变化 ' + stats.visibleChanged);
  console.log('  状态帧 (0x02)  : ' + stats.statusFrames);
  console.log('  CRC 错         : ' + reader.stats.crcErrors);
  console.log('  badLen         : ' + reader.stats.badLen);
  console.log('  解析器帧总数   : ' + reader.stats.frames);
  if (lastStatus) {
    console.log('  最后状态       : state=' + lastStatus.state +
                ' tMax=' + lastStatus.tMax.toFixed(1) +
                ' station=' + lastStatus.station +
                ' relay=' + lastStatus.relay);
  }
  console.log('');

  check('收到热像帧 (>0)', stats.thermalFrames > 0, 'got ' + stats.thermalFrames);
  check('热像画面在动（至少 2 帧内容不同）', stats.thermalChanged >= 2,
        'changed ' + stats.thermalChanged);
  check('收到可见光帧 (>0)', stats.visibleFrames > 0, 'got ' + stats.visibleFrames);
  check('可见光画面在动（至少 2 帧内容不同）', stats.visibleChanged >= 2,
        'changed ' + stats.visibleChanged);
  check('收到状态帧 (>0)', stats.statusFrames > 0, 'got ' + stats.statusFrames);
  check('CRC 错为 0', reader.stats.crcErrors === 0, 'crcErrors=' + reader.stats.crcErrors);
  check('badLen 为 0', reader.stats.badLen === 0);
  check('可见光帧率 ≤5 fps（§8.7 并发红线）',
        stats.visibleFrames <= SECONDS * 5 + 1,
        'frames=' + stats.visibleFrames + ' in ' + SECONDS + 's');
  if (lastStatus) {
    check('状态帧 tMax 是有效浮点数', Number.isFinite(lastStatus.tMax),
          'tMax=' + lastStatus.tMax);
  }

  console.log('');
  console.log('=== 通过 ' + pass + ' / 失败 ' + fail + ' ===');
  process.exit(fail === 0 ? 0 : 1);
}, SECONDS * 1000);
