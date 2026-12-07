/**
 * @file selftest.js
 * @brief 提示词 16 §8.4 —— 检验网站编解码自测（Node，无浏览器/无板）
 *
 * 覆盖 frames.js 的全部路径：
 *   1. CRC16-CCITT 标准值 0x29B1
 *   2. packFrame / FrameReader 往返（各类型帧）
 *   3. CRC 错帧被拒并计数
 *   4. 超长帧（len > 40000）被拒并计数
 *   5. 半帧粘连：两帧一次喂入 → 出 2 帧
 *   6. 半帧拆分：分两次喂入 → 出 1 帧
 *   7. 半帧超时：超过 partialTimeoutMs → 丢弃计数
 *   8. 文本日志与二进制帧混流 → 正确分流
 *   9. 状态帧 t_max float 往返
 *  10. 命令帧符号扩展（arg 为负）
 *
 * 运行：node src/selftest.js
 * 输出：控制台 + 覆盖写 src/selftest.log
 */
'use strict';

const fs = require('fs');
const path = require('path');
const F = require(path.join(__dirname, 'frames.js'));

const { LINK, crc16, packFrame, packCmd, decodeCmd, decodeAck, decodeStatus,
        decodeRgb565, FrameReader } = F;

let pass = 0;
let fail = 0;
const logLines = [];

function log(s) {
  console.log(s);
  logLines.push(s);
}

function check(name, cond, extra) {
  if (cond) {
    pass++;
    log('  [PASS] ' + name);
  } else {
    fail++;
    log('  [FAIL] ' + name + (extra ? '  ' + extra : ''));
  }
}

/* 收集帧的辅助 reader */
function makeReader(opts) {
  opts = opts || {};
  const frames = [];
  const logs = [];
  const r = new FrameReader(Object.assign({
    onFrame: (f) => frames.push(f),
    onLogLine: (l) => logs.push(l),
  }, opts));
  return { reader: r, frames, logs };
}

/* ===================================================================== */
function test1_crc() {
  log('1. CRC16-CCITT 标准向量');
  const data = new TextEncoder().encode('123456789');
  const c = crc16(data);
  log('   crc16("123456789") = 0x' + c.toString(16).toUpperCase().padStart(4, '0') + ' (expect 0x29B1)');
  check('CRC known vector == 0x29B1', c === 0x29B1);
}

/* ===================================================================== */
function test2_roundtrip() {
  log('2. packFrame + FrameReader 往返（各类型）');
  const cases = [
    { name: 'thermal', type: LINK.TYPE_THERMAL, plen: LINK.THERMAL_BYTES },
    { name: 'status', type: LINK.TYPE_STATUS, plen: LINK.STATUS_BYTES },
    { name: 'cmd', type: LINK.TYPE_CMD, plen: LINK.CMD_BYTES },
    { name: 'ack', type: LINK.TYPE_ACK, plen: LINK.ACK_BYTES },
    { name: 'visible', type: LINK.TYPE_VISIBLE, plen: LINK.VISIBLE_BYTES },
  ];
  for (const cs of cases) {
    const payload = new Uint8Array(cs.plen);
    for (let i = 0; i < cs.plen; i++) payload[i] = i & 0xFF;
    const frame = packFrame(cs.type, payload);
    const expectLen = LINK.OVERHEAD_BYTES + cs.plen;
    check(cs.name + ' frame length = ' + expectLen + ' B', frame.length === expectLen,
          'got ' + frame.length);

    const { reader, frames } = makeReader();
    reader.feed(frame);
    check(cs.name + ' 解析出 1 帧', frames.length === 1, 'got ' + frames.length);
    if (frames.length === 1) {
      check(cs.name + ' type 正确', frames[0].type === cs.type);
      check(cs.name + ' payload 长度正确', frames[0].len === cs.plen,
            'got ' + frames[0].len);
      let same = true;
      for (let i = 0; i < cs.plen; i++) {
        if (frames[0].payload[i] !== payload[i]) { same = false; break; }
      }
      check(cs.name + ' payload 内容一致', same);
    }
  }
}

/* ===================================================================== */
function test3_bad_crc() {
  log('3. CRC 错帧被拒并计数');
  const payload = new Uint8Array(LINK.CMD_BYTES);
  payload[0] = 12; payload[3] = 1;
  const frame = packFrame(LINK.TYPE_CMD, payload);
  frame[frame.length - 1] ^= 0xFF;   // 破坏 CRC

  const { reader, frames } = makeReader();
  reader.feed(frame);
  log('   frames=' + frames.length + ' crcErrors=' + reader.stats.crcErrors);
  check('CRC 错帧不产生有效帧', frames.length === 0);
  check('CRC 错计数 >= 1', reader.stats.crcErrors >= 1);
}

/* ===================================================================== */
function test4_oversize() {
  log('4. 超长帧被拒并计数');
  /* 手工构造 len = 0xFFFF */
  const bad = new Uint8Array(16);
  bad[0] = LINK.MAGIC0; bad[1] = LINK.MAGIC1;
  bad[2] = LINK.TYPE_CMD; bad[3] = 0xFF; bad[4] = 0xFF;

  const { reader, frames } = makeReader();
  reader.feed(bad);
  log('   frames=' + frames.length + ' badLen=' + reader.stats.badLen);
  check('超长帧不产生有效帧', frames.length === 0);
  check('badLen 计数 >= 1', reader.stats.badLen >= 1);
}

/* ===================================================================== */
function test5_coalesced() {
  log('5. 两帧粘连一次喂入');
  const p1 = new Uint8Array([1, 0, 0, 10]);
  const p2 = new Uint8Array([8, 0, 0, 11]);
  const f1 = packFrame(LINK.TYPE_CMD, p1);
  const f2 = packFrame(LINK.TYPE_CMD, p2);
  const both = new Uint8Array(f1.length + f2.length);
  both.set(f1, 0);
  both.set(f2, f1.length);

  const { reader, frames } = makeReader();
  reader.feed(both);
  log('   fed ' + both.length + ' B -> ' + frames.length + ' frames');
  check('两帧粘连 -> 解析出 2 帧', frames.length === 2, 'got ' + frames.length);
}

/* ===================================================================== */
function test6_split() {
  log('6. 半帧分两次喂入');
  const p = new Uint8Array([4, 0, 0, 20]);
  const frame = packFrame(LINK.TYPE_CMD, p);
  const half = Math.floor(frame.length / 2);

  const { reader, frames } = makeReader();
  reader.feed(frame.subarray(0, half));
  const midCount = frames.length;
  reader.feed(frame.subarray(half));
  log('   前半 ' + half + ' B -> ' + midCount + ' 帧；补入后 -> ' + frames.length + ' 帧');
  check('前半帧不出帧', midCount === 0);
  check('补入后半帧 -> 1 帧', frames.length === 1, 'got ' + frames.length);
}

/* ===================================================================== */
function test7_partial_timeout() {
  log('7. 半帧超时丢弃');
  const p = new Uint8Array([8, 0, 0, 30]);
  const frame = packFrame(LINK.TYPE_CMD, p);

  const { reader, frames } = makeReader({ partialTimeoutMs: 100 });
  reader.feed(frame.subarray(0, 4), 1000);            // 只有 4 B（头都没齐）
  const beforeLen = reader.pending();
  /* 超过超时时间再喂入新数据 */
  reader.feed(new Uint8Array([0x00]), 1200);
  log('   超时前 pending=' + beforeLen + ', partialTimeouts=' + reader.stats.partialTimeouts);
  check('超时后半帧被计数丢弃', reader.stats.partialTimeouts >= 1);
  check('丢弃后不产生有效帧', frames.length === 0);
}

/* ===================================================================== */
function test8_mixed_stream() {
  log('8. 文本日志与二进制帧混流分流');
  const text1 = new TextEncoder().encode('[esp32 12:00:01.123] boot ok\n');
  const p = new Uint8Array([8, 0, 0, 40]);
  const frame = packFrame(LINK.TYPE_CMD, p);
  const text2 = new TextEncoder().encode('[esp32 12:00:02.456] link up\n');

  const all = new Uint8Array(text1.length + frame.length + text2.length);
  all.set(text1, 0);
  all.set(frame, text1.length);
  all.set(text2, text1.length + frame.length);

  const { reader, frames, logs } = makeReader();
  reader.feed(all);
  log('   frames=' + frames.length + ' logs=' + JSON.stringify(logs));
  check('混流中解析出 1 个二进制帧', frames.length === 1, 'got ' + frames.length);
  check('混流中解析出 2 条日志行', logs.length === 2, 'got ' + logs.length);
  check('日志行内容正确', logs[0].indexOf('boot ok') >= 0 && logs[1].indexOf('link up') >= 0);
}

/* ===================================================================== */
function test9_status_float() {
  log('9. 状态帧 t_max float 往返');
  const buf = new ArrayBuffer(LINK.STATUS_BYTES);
  const dv = new DataView(buf);
  const payload = new Uint8Array(buf);
  payload[0] = 5;                  // state = MONITOR
  dv.setFloat32(1, 73.5, true);    // t_max
  payload[5] = 2;                  // station
  payload[6] = 1;                  // relay
  payload[7] = 1;                  // motor_pwr

  const frame = packFrame(LINK.TYPE_STATUS, payload);
  const { reader, frames } = makeReader();
  reader.feed(frame);
  check('状态帧解析出 1 帧', frames.length === 1);
  if (frames.length === 1) {
    const st = decodeStatus(frames[0].payload);
    log('   state=' + st.state + ' tMax=' + st.tMax.toFixed(2) +
        ' station=' + st.station + ' relay=' + st.relay + ' motorPwr=' + st.motorPwr);
    check('state == 5 (MONITOR)', st.state === 5);
    check('tMax == 73.5', Math.abs(st.tMax - 73.5) < 1e-3, 'got ' + st.tMax);
    check('station == 2', st.station === 2);
    check('relay == 1', st.relay === 1);
    check('motorPwr == 1', st.motorPwr === 1);
  }
}

/* ===================================================================== */
function test10_cmd_sign() {
  log('10. 命令帧符号扩展（arg 为负）+ ack 往返');
  const frame = packCmd(12, -1234, 77);   // ESTOP, arg=-1234
  const { reader, frames } = makeReader();
  reader.feed(frame);
  check('命令帧解析出 1 帧', frames.length === 1);
  if (frames.length === 1) {
    const c = decodeCmd(frames[0].payload);
    log('   cmd=' + c.cmd + '(' + c.cmdName + ') arg=' + c.arg + ' seq=' + c.seq);
    check('cmd == 12 (ESTOP)', c.cmd === 12 && c.cmdName === 'ESTOP');
    check('arg 符号扩展正确 == -1234', c.arg === -1234, 'got ' + c.arg);
    check('seq == 77', c.seq === 77);
  }

  /* ack */
  const ackPl = new Uint8Array([LINK.TYPE_CMD, 77, 1]);
  const ackFrame = packFrame(LINK.TYPE_ACK, ackPl);
  const r2 = makeReader();
  r2.reader.feed(ackFrame);
  check('ack 帧解析出 1 帧', r2.frames.length === 1);
  if (r2.frames.length === 1) {
    const a = decodeAck(r2.frames[0].payload);
    check('ackType == CMD', a.ackType === LINK.TYPE_CMD);
    check('ack seq == 77', a.seq === 77);
    check('ack ok == 1', a.ok === 1);
  }
}

/* ===================================================================== */
function test11_rgb565() {
  log('11. RGB565 小端解码');
  /* 0xF800 = 纯红：(0xF8, 0x00) 小端 */
  const pl = new Uint8Array([0x00, 0xF8, 0xE0, 0x07]);   // 红, 绿(0x07E0)
  const px = decodeRgb565(pl);
  log('   px[0]=0x' + px[0].toString(16) + ' px[1]=0x' + px[1].toString(16));
  check('像素数 == 2', px.length === 2);
  check('px[0] == 0xF800 (红)', px[0] === 0xF800);
  check('px[1] == 0x07E0 (绿)', px[1] === 0x07E0);
}

/* ===================================================================== */
function test12_contract_constants() {
  log('12. 契约常量与 link_proto.h 一致');
  check('MAGIC0 == 0xA5', LINK.MAGIC0 === 0xA5);
  check('MAGIC1 == 0x5A', LINK.MAGIC1 === 0x5A);
  check('HEADER_BYTES == 5', LINK.HEADER_BYTES === 5);
  check('OVERHEAD_BYTES == 7', LINK.OVERHEAD_BYTES === 7);
  check('MAX_PAYLOAD == 40000', LINK.MAX_PAYLOAD === 40000);
  check('THERMAL_BYTES == 9600', LINK.THERMAL_BYTES === 9600);
  check('VISIBLE_BYTES == 38400', LINK.VISIBLE_BYTES === 38400);
  check('STATUS_BYTES == 8', LINK.STATUS_BYTES === 8);
  check('CMD_BYTES == 4', LINK.CMD_BYTES === 4);
  check('ACK_BYTES == 3', LINK.ACK_BYTES === 3);
  check('CRC16_POLY == 0x1021', LINK.CRC16_POLY === 0x1021);
  check('CRC16_INIT == 0xFFFF', LINK.CRC16_INIT === 0xFFFF);
}

/* ===================================================================== */
log('=== 提示词16 §8.4 检验网站编解码自测（Node）===');
test1_crc();
test2_roundtrip();
test3_bad_crc();
test4_oversize();
test5_coalesced();
test6_split();
test7_partial_timeout();
test8_mixed_stream();
test9_status_float();
test10_cmd_sign();
test11_rgb565();
test12_contract_constants();

log('');
log('=== 通过 ' + pass + ' / 失败 ' + fail + ' ===');

/* 写日志 */
const logPath = path.join(__dirname, 'selftest.log');
fs.writeFileSync(logPath, logLines.join('\r\n') + '\r\n', 'utf8');
console.log('日志已写入: ' + logPath);

process.exit(fail === 0 ? 0 : 1);
