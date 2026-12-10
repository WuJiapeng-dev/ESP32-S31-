/**
 * @file ws_probe.js
 * @brief 直接对真实设备发 WebSocket 命令并打印响应（实机联调用）
 *
 * 用法：
 *   node ws_probe.js ws://192.168.1.116/ws stats
 *   node ws_probe.js ws://192.168.1.116/ws mic
 *   node ws_probe.js ws://192.168.1.116/ws voice
 *   node ws_probe.js ws://192.168.1.116/ws relay 0
 */
'use strict';

const path = require('path');

let WebSocket;
try {
  WebSocket = require(path.join(__dirname, '..', 'node_modules', 'ws'));
} catch (e) {
  console.error('需要 ws 模块：cd 03-web-verify && pnpm add ws');
  process.exit(2);
}

const url = process.argv[2] || 'ws://192.168.1.116/ws';
const cmd = process.argv[3] || 'stats';
const argRaw = process.argv[4];

let obj = { cmd };
if (argRaw !== undefined) {
  const n = Number(argRaw);
  obj.arg = Number.isNaN(n) ? argRaw : n;
}
if (cmd === 'view') obj.src = argRaw || 'thermal';

console.log('连接 ' + url + ' ...');
const ws = new WebSocket(url);

const timer = setTimeout(() => {
  console.log('（6 秒无响应，超时退出）');
  try { ws.close(); } catch (e) {}
  process.exit(1);
}, 6000);

ws.on('open', () => {
  console.log('已连接，发送：' + JSON.stringify(obj));
  ws.send(JSON.stringify({ auth: '' }));
  setTimeout(() => ws.send(JSON.stringify(obj)), 100);
});

ws.on('message', (data, isBinary) => {
  /* ws 库第 2 个参数 isBinary 才是权威判断，不要靠长度猜 */
  if (isBinary) {
    const b = Buffer.from(data);
    console.log('[二进制帧] ' + b.length + ' 字节  head=' +
                b.slice(0, 8).toString('hex').replace(/(..)/g, '$1 '));
    return;
  }
  console.log('[文本响应] ' + data.toString());
});

ws.on('close', () => {
  clearTimeout(timer);
  setTimeout(() => process.exit(0), 100);
});

ws.on('error', (e) => {
  clearTimeout(timer);
  console.error('[错误] ' + e.message);
  process.exit(1);
});
