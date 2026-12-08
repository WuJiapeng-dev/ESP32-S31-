/**
 * @file frames.js
 * @brief 提示词 16 §8 检验网站 —— 二进制帧分流 / 拼帧 / CRC 校验（纯逻辑，无 DOM）
 *
 * 契约来源：§11.1 / 00-shared/include/link_proto.h（唯一源，不得新造）
 *
 * 【帧格式】
 *   A5 5A | type u8 | len u16LE | payload | CRC16 高位在前
 *   CRC16-CCITT poly 0x1021 init 0xFFFF，覆盖 type + len + payload
 *   帧头 5 B，开销 7 B（含 CRC 2 B），payload 上限 40000 B
 *
 * 【帧类型与载荷】
 *   0x01 热像帧   80×60 RGB565 = 9600 B   15 fps
 *   0x02 状态帧   8 B（state/t_max(float)/station/relay/motor_pwr）
 *   0x03 命令帧   4 B（cmd/arg/seq）
 *   0x04 应答帧   3 B（ack_type/seq/ok）
 *   0x05 可见光   160×120 RGB565 = 38400 B
 *
 * 【本模块职责（§8.3-1/2）】
 *   1. 同一个 reader 会同时吐文本日志与二进制帧 → 必须扫描帧头分流
 *   2. 流式拼帧：一次 read 可能是半帧、也可能多帧粘连 → 跨 chunk 拼接
 *   3. 超长帧/超时半帧丢弃并计数，绝不卡死
 *   4. 不通过的字节退回按 \n 切行当日志
 *
 * 【零 DOM 依赖】可在浏览器与 Node 下运行（供 selftest.js 与二期小程序复用）
 */
'use strict';

/* ===================================================================== */
/* 1. 契约常量（与 link_proto.h 一一对应）                                 */
/* ===================================================================== */
const LINK = {
  MAGIC0: 0xA5,
  MAGIC1: 0x5A,
  HEADER_BYTES: 5,          // magic(2) + type(1) + len(2)
  CRC_BYTES: 2,
  OVERHEAD_BYTES: 7,        // header + CRC
  CRC16_POLY: 0x1021,
  CRC16_INIT: 0xFFFF,
  MAX_PAYLOAD: 40000,
  TYPE_THERMAL: 0x01,
  TYPE_STATUS: 0x02,
  TYPE_CMD: 0x03,
  TYPE_ACK: 0x04,
  TYPE_VISIBLE: 0x05,
  THERMAL_PIXELS: 80 * 60,      // 4800
  THERMAL_BYTES: 9600,
  VISIBLE_PIXELS: 160 * 120,    // 19200
  VISIBLE_BYTES: 38400,
  STATUS_BYTES: 8,
  CMD_BYTES: 4,
  ACK_BYTES: 3,
};

/** cmd 1–12（§11.1，不得发明） */
const CMD_NAMES = {
  1: 'MOVE', 2: 'DOCK', 3: 'RESET_ACK',
  4: 'FORWARD', 5: 'BACKWARD', 6: 'TURN_LEFT', 7: 'TURN_RIGHT',
  8: 'STOP', 9: 'SPEED', 10: 'KEY_SHORT', 11: 'KEY_LONG', 12: 'ESTOP',
};

function cmdName(c) {
  return CMD_NAMES[c] || ('UNKNOWN_' + c);
}

/* ===================================================================== */
/* 2. CRC16-CCITT（与 00-shared/src/link_proto.c 同算法）                  */
/* ===================================================================== */
/**
 * 计算 CRC16-CCITT
 * @param {Uint8Array} data
 * @param {number} [crc] 初值，默认 LINK.CRC16_INIT
 * @returns {number} 16 位 CRC
 */
function crc16(data, crc) {
  let c = (crc === undefined) ? LINK.CRC16_INIT : crc;
  for (let i = 0; i < data.length; i++) {
    c ^= (data[i] & 0xFF) << 8;
    for (let b = 0; b < 8; b++) {
      c = (c & 0x8000) ? (((c << 1) ^ LINK.CRC16_POLY) & 0xFFFF) : ((c << 1) & 0xFFFF);
    }
  }
  return c & 0xFFFF;
}

/* ===================================================================== */
/* 3. 打包（用于命令下发与自测）                                          */
/* ===================================================================== */
/**
 * 打包一帧
 * @param {number} type
 * @param {Uint8Array|number[]} payload
 * @returns {Uint8Array}
 */
function packFrame(type, payload) {
  const plen = payload ? payload.length : 0;
  if (plen > LINK.MAX_PAYLOAD) {
    throw new Error('payload too large: ' + plen);
  }
  const out = new Uint8Array(LINK.OVERHEAD_BYTES + plen);
  out[0] = LINK.MAGIC0;
  out[1] = LINK.MAGIC1;
  out[2] = type & 0xFF;
  out[3] = plen & 0xFF;
  out[4] = (plen >> 8) & 0xFF;
  for (let i = 0; i < plen; i++) {
    out[LINK.HEADER_BYTES + i] = payload[i] & 0xFF;
  }
  // CRC 覆盖 type + len + payload = out[2 .. HEADER+plen-1]
  const crc = crc16(out.subarray(2, LINK.HEADER_BYTES + plen));
  out[LINK.HEADER_BYTES + plen] = (crc >> 8) & 0xFF;
  out[LINK.HEADER_BYTES + plen + 1] = crc & 0xFF;
  return out;
}

/* ===================================================================== */
/* 4. 载荷编解码（§11.1）                                                 */
/* ===================================================================== */
/** 命令帧 4 B：cmd(u8) arg(i16 LE) seq(u8) */
function packCmd(cmd, arg, seq) {
  const p = new Uint8Array(LINK.CMD_BYTES);
  p[0] = cmd & 0xFF;
  p[1] = arg & 0xFF;
  p[2] = (arg >> 8) & 0xFF;
  p[3] = seq & 0xFF;
  return packFrame(LINK.TYPE_CMD, p);
}

function decodeCmd(payload) {
  return {
    cmd: payload[0],
    arg: (payload[1] | (payload[2] << 8)) << 16 >> 16,   // 符号扩展
    seq: payload[3],
    cmdName: cmdName(payload[0]),
  };
}

/** 应答帧 3 B：ack_type(u8) seq(u8) ok(u8) */
function decodeAck(payload) {
  return { ackType: payload[0], seq: payload[1], ok: payload[2] };
}

/** 状态帧 8 B：state(u8) t_max(float LE) station(u8) relay(u8) motor_pwr(u8) */
function decodeStatus(payload) {
  const dv = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);
  return {
    state: payload[0],
    tMax: dv.getFloat32(1, true),
    station: payload[5],
    relay: payload[6],
    motorPwr: payload[7],
  };
}

/** 热像/可见光帧：RGB565 小端 → Uint16Array */
function decodeRgb565(payload) {
  const n = payload.length >> 1;
  const out = new Uint16Array(n);
  for (let i = 0; i < n; i++) {
    out[i] = payload[i * 2] | (payload[i * 2 + 1] << 8);   // 小端
  }
  return out;
}

/* ===================================================================== */
/* 5. 流式解析器（环形缓冲 + 帧头扫描）                                    */
/* ===================================================================== */
class FrameReader {
  /**
   * @param {object} [opts]
   * @param {number} [opts.maxBuffer] 缓冲上限，超限强制丢弃
   * @param {number} [opts.partialTimeoutMs] 半帧最长等待，超时丢弃
   * @param {function} [opts.onFrame] 收到完整帧回调
   * @param {function} [opts.onLogLine] 非帧字节按 \n 切成日志行时回调
   */
  constructor(opts) {
    opts = opts || {};
    this.buf = new Uint8Array(opts.maxBuffer || (LINK.OVERHEAD_BYTES + LINK.MAX_PAYLOAD));
    this.len = 0;
    this.partialSince = 0;
    this.partialTimeoutMs = opts.partialTimeoutMs || 3000;
    this.onFrame = opts.onFrame || function () {};
    this.onLogLine = opts.onLogLine || function () {};

    /* 统计（§8.3-4：页面要显示 fps / 丢帧 / CRC 错） */
    this.stats = {
      frames: 0,
      thermal: 0,
      visible: 0,
      status: 0,
      cmd: 0,
      ack: 0,
      crcErrors: 0,
      badLen: 0,
      badType: 0,
      droppedBytes: 0,
      partialTimeouts: 0,
      logLines: 0,
    };
    this._logBytes = [];
  }

  /** 当前缓冲占用（字节） */
  pending() {
    return this.len;
  }

  /** 重置缓冲（断线时调用） */
  reset() {
    this.len = 0;
    this.partialSince = 0;
    this._logBytes = [];
  }

  /**
   * 喂入数据（§8.3-1/2 的核心）
   * @param {Uint8Array} chunk
   * @param {number} [nowMs]
   */
  feed(chunk, nowMs) {
    const now = (nowMs === undefined) ? Date.now() : nowMs;

    if (!chunk || chunk.length === 0) {
      return;
    }

    /*
     * 【健壮性修复 2026-12-08】单次 chunk 可能比内部缓冲还大。
     *
     * 原实现直接 this.buf.set(chunk, this.len)：当 chunk.length > buf.length 时，
     * Uint8Array.set 抛 RangeError: offset is out of bounds，整个 reader 崩溃。
     * 实测：从真实串口一次读 60 KB（含多个热像帧 + 日志）时必现。
     *
     * 现在：把大块切成不超过缓冲长度的片段依次处理，
     *       既保证不越界，也保证每一片都能被正常解析。
     */
    const cap = this.buf.length;
    if (chunk.length > cap) {
      for (let off = 0; off < chunk.length; off += cap) {
        const piece = chunk.subarray(off, Math.min(off + cap, chunk.length));
        this.feed(piece, now);
      }
      return;
    }

    /* 半帧超时检查：超时则整段丢弃，避免卡死（§8.3-2） */
    if (this.len > 0 && this.partialSince && (now - this.partialSince) > this.partialTimeoutMs) {
      this.stats.partialTimeouts++;
      this.stats.droppedBytes += this.len;
      this.len = 0;
    }

    /* 追加到缓冲 */
    if (this.len + chunk.length > this.buf.length) {
      /* 缓冲不够：先尝试解析，仍不够则丢弃最老数据 */
      this._parse(now);
      if (this.len + chunk.length > this.buf.length) {
        this.stats.droppedBytes += this.len;
        this.len = 0;
      }
    }
    this.buf.set(chunk, this.len);
    this.len += chunk.length;
    if (this.partialSince === 0) {
      this.partialSince = now;
    }

    this._parse(now);
  }

  _consume(n) {
    if (n >= this.len) {
      this.len = 0;
      this.partialSince = 0;
      return;
    }
    this.buf.copyWithin(0, n, this.len);
    this.len -= n;
  }

  /**
   * 把 [0, n) 当作文本日志行切分输出
   * @param {number} n 待处理字节数
   */
  _flushAsLog(n) {
    if (n <= 0) {
      return;
    }
    let start = 0;
    for (let i = 0; i < n; i++) {
      if (this.buf[i] === 0x0A) {
        const slice = this.buf.subarray(start, i);
        if (slice.length) {
          this._emitLog(slice);
        }
        start = i + 1;
      }
    }
    /* 剩余无换行的部分：整段作为一条日志输出（不留在缓冲里，
     * 否则会与后续二进制帧混在一起，导致日志行丢失） */
    if (start < n) {
      const rest = this.buf.subarray(start, n);
      if (rest.length) {
        this._emitLog(rest);
      }
    }
    this._consume(n);
  }

  _emitLog(bytes) {
    this._logBytes.push(bytes);
    const total = this._logBytes.reduce((a, b) => a + b.length, 0);
    if (total > 8192) {
      this._logBytes = [];   // 防止日志无限增长
      return;
    }
    try {
      const text = new TextDecoder('utf-8', { fatal: false }).decode(bytes).trim();
      if (text) {
        this.stats.logLines++;
        this.onLogLine(text);
      }
    } catch (e) {
      /* 非文本，丢弃 */
    }
  }

  /** 主解析循环 */
  _parse(now) {
    for (;;) {
      if (this.len < LINK.HEADER_BYTES) {
        /*
         * 不足一个帧头。两种情况：
         *   a) 缓冲以魔数开头 → 可能是半帧，**保留等待**（配合 partialTimeoutMs 超时丢弃）
         *   b) 不是魔数开头 → 一定是文本日志，当日志输出
         */
        if (this.len > 0) {
          const startsWithMagic = (this.len >= 2 &&
                                   this.buf[0] === LINK.MAGIC0 &&
                                   this.buf[1] === LINK.MAGIC1) ||
                                  (this.len === 1 && this.buf[0] === LINK.MAGIC0);
          if (!startsWithMagic) {
            this._flushAsLog(this.len);
            this.partialSince = 0;
          }
        }
        return;
      }
      /* 1. 找魔数 */
      let i = 0;
      while (i + 1 < this.len &&
             !(this.buf[i] === LINK.MAGIC0 && this.buf[i + 1] === LINK.MAGIC1)) {
        i++;
      }
      if (i > 0) {
        /* 魔数前的字节按日志处理 */
        this._flushAsLog(i);
        if (this.len < LINK.HEADER_BYTES) {
          continue;   /* 回到外层判断，会把剩余当日志收尾 */
        }
      }

      /* 2. 读长度与类型 */
      const type = this.buf[2];
      const plen = this.buf[3] | (this.buf[4] << 8);

      if (plen > LINK.MAX_PAYLOAD) {
        this.stats.badLen++;
        this._consume(1);
        continue;
      }
      const total = LINK.OVERHEAD_BYTES + plen;
      if (this.len < total) {
        /* 半帧：等更多数据 */
        if (this.partialSince === 0) {
          this.partialSince = now;
        }
        return;
      }

      /* 3. 校验 CRC（覆盖 type + len + payload） */
      const crcCalc = crc16(this.buf.subarray(2, LINK.HEADER_BYTES + plen));
      const crcWire = (this.buf[LINK.HEADER_BYTES + plen] << 8) |
                       this.buf[LINK.HEADER_BYTES + plen + 1];
      if (crcCalc !== crcWire) {
        this.stats.crcErrors++;
        /* 不通过的字节退回当日志，滑一字节重找魔数 */
        this._consume(1);
        continue;
      }

      /* 4. 出帧 */
      const payload = this.buf.slice(LINK.HEADER_BYTES, LINK.HEADER_BYTES + plen);
      this.stats.frames++;
      switch (type) {
        case LINK.TYPE_THERMAL: this.stats.thermal++; break;
        case LINK.TYPE_VISIBLE: this.stats.visible++; break;
        case LINK.TYPE_STATUS:  this.stats.status++;  break;
        case LINK.TYPE_CMD:     this.stats.cmd++;     break;
        case LINK.TYPE_ACK:     this.stats.ack++;     break;
        default:
          this.stats.badType++;
          this._consume(total);
          continue;
      }
      this.onFrame({ type, payload, len: plen, totalBytes: total });
      this._consume(total);
      this.partialSince = 0;
    }
  }
}

/* ===================================================================== */
/* 6. 导出（浏览器 + Node 双端）                                          */
/* ===================================================================== */
if (typeof module !== 'undefined' && module.exports) {
  module.exports = {
    LINK, CMD_NAMES, cmdName, crc16,
    packFrame, packCmd, decodeCmd, decodeAck, decodeStatus, decodeRgb565,
    FrameReader,
  };
} else {
  window.FRAMES = {
    LINK, CMD_NAMES, cmdName, crc16,
    packFrame, packCmd, decodeCmd, decodeAck, decodeStatus, decodeRgb565,
    FrameReader,
  };
}
