/**
 * @file verify_usb_mirror.js
 * @brief 验证固件 USB CDC 镜像输出能被网站 frames.js 正确解析
 *
 * 由于 serialport 需要原生编译，这里改为两步：
 *   1) PowerShell 把 COM8 原始字节抓进 .bin 文件
 *   2) 本脚本用 03-web-verify/src/frames.js 解析该文件
 *
 * 用法：node tools/verify_usb_mirror.js <raw.bin>
 */
'use strict';

const fs = require('fs');
const path = require('path');

const FRAMES = require(path.join(__dirname, '..', '03-web-verify', 'src', 'frames.js'));
const L = FRAMES.LINK;

const file = process.argv[2];
if (!file || !fs.existsSync(file)) {
  console.error('用法: node tools/verify_usb_mirror.js <raw.bin>');
  process.exit(2);
}

const buf = fs.readFileSync(file);
const st = { thermal: 0, status: 0, ack: 0, cmd: 0, logLines: 0, changed: 0 };
let prev = null;
let lastStatus = null;
const logs = [];

const reader = new FRAMES.FrameReader({
  onFrame: (f) => {
    if (f.type === L.TYPE_THERMAL) {
      if (f.len !== L.THERMAL_BYTES) return;
      st.thermal++;
      const px = FRAMES.decodeRgb565(f.payload);
      if (prev) {
        let diff = 0;
        for (let i = 0; i < px.length; i++) if (px[i] !== prev[i]) diff++;
        if (diff > 0) st.changed++;
      }
      prev = px;
    } else if (f.type === L.TYPE_STATUS) {
      if (f.len !== L.STATUS_BYTES) return;
      st.status++;
      lastStatus = FRAMES.decodeStatus(f.payload);
    } else if (f.type === L.TYPE_ACK) {
      st.ack++;
    } else if (f.type === L.TYPE_CMD) {
      st.cmd++;
    }
  },
  onLogLine: (line) => {
    st.logLines++;
    if (logs.length < 4) logs.push(line);
  },
});

reader.feed(new Uint8Array(buf));

console.log('=== USB 镜像解析（用网站 frames.js 真实解析器）===');
console.log(`  文件            : ${path.basename(file)}  ${buf.length} 字节`);
console.log(`  热像帧 (0x01)   : ${st.thermal}，内容变化 ${st.changed}`);
console.log(`  状态帧 (0x02)   : ${st.status}`);
console.log(`  ack 帧 (0x04)   : ${st.ack}`);
console.log(`  日志行          : ${st.logLines}`);
console.log(`  CRC 错          : ${reader.stats.crcErrors}`);
console.log(`  badLen          : ${reader.stats.badLen}`);
console.log(`  badType         : ${reader.stats.badType}`);
if (lastStatus) {
  console.log(`  最后状态        : state=${lastStatus.state} `
    + `tMax=${lastStatus.tMax.toFixed(1)}C station=${lastStatus.station} `
    + `relay=${lastStatus.relay} motor=${lastStatus.motorPwr}`);
}
if (logs.length) {
  console.log('  日志样例        :');
  logs.forEach((l) => console.log(`    ${l.slice(0, 95)}`));
}
console.log('');

let ok = 0, bad = 0;
function chk(name, cond, extra) {
  if (cond) { ok++; console.log(`  [PASS] ${name}`); }
  else { bad++; console.log(`  [FAIL] ${name}${extra ? '  ' + extra : ''}`); }
}
chk('收到热像帧', st.thermal > 0, `got ${st.thermal}`);
chk('热像尺寸正确 9600B', st.thermal > 0 && reader.stats.badLen === 0);
chk('热像画面在变化', st.changed >= 1, `changed ${st.changed}`);
chk('收到状态帧', st.status > 0, `got ${st.status}`);
chk('状态帧 t_max 有效', lastStatus !== null && Number.isFinite(lastStatus.tMax));
chk('CRC 全对', reader.stats.crcErrors === 0);
chk('无长度错', reader.stats.badLen === 0);
chk('无类型错', reader.stats.badType === 0);
chk('日志与二进制帧共存', st.logLines > 0, `lines ${st.logLines}`);

console.log('');
console.log(`=== 通过 ${ok} / 失败 ${bad} ===`);
process.exit(bad === 0 ? 0 : 1);
