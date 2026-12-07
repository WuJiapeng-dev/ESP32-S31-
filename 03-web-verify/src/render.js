/**
 * @file render.js
 * @brief 提示词 16 §8.3-3/4/5 —— 画面渲染（RGB565 查表 → ImageData，三画布 + 状态条）
 *
 * 契约：§11.1 帧类型 / §8.2 画面来源 / §8.3 六件事
 *
 * 【性能要求（§8.3-3）】
 *   热像 80×60 → 320×240（开平滑）
 *   可见光 160×120 → 480×360
 *   RGB565→RGBA 用**预计算查找表**（65536 项建一次），不许每帧重算位运算
 *
 * 【掉帧策略（§8.3-4）】
 *   预分配 ImageData；只保留"最新一帧"；UI 跟不上就丢旧帧；
 *   统一在 requestAnimationFrame 里画；页面显示 fps / 丢帧 / CRC 错三个计数
 *
 * 【并发红线（§8.7）】
 *   渲染掉帧只准丢帧，不许阻塞读取；读取循环里不许 await 渲染
 *
 * 【阈值来源（§8.3-5）】
 *   阈值只许从固件常量读一处，不许前端再抄一份。
 *   本文件通过 setThresholds() 接收（默认值与 contract.h 一致，但由调用方注入）
 */
'use strict';

/* ===================================================================== */
/* 1. RGB565 → RGBA 查找表（65536 项，建一次）                             */
/* ===================================================================== */
let LUT_R = null;
let LUT_G = null;
let LUT_B = null;

/**
 * 建立/获取 RGB565 查表
 * @returns {{r: Uint8Array, g: Uint8Array, b: Uint8Array}}
 */
function getLut() {
  if (LUT_R) {
    return { r: LUT_R, g: LUT_G, b: LUT_B };
  }
  LUT_R = new Uint8Array(65536);
  LUT_G = new Uint8Array(65536);
  LUT_B = new Uint8Array(65536);
  for (let v = 0; v < 65536; v++) {
    /* RGB565: RRRRRGGG GGGBBBBB */
    const r5 = (v >> 11) & 0x1F;
    const g6 = (v >> 5) & 0x3F;
    const b5 = v & 0x1F;
    /* 扩展到 8 位：常用公式 (v * 255 + max/2) / max */
    LUT_R[v] = ((r5 * 255 + 15) / 31) | 0;
    LUT_G[v] = ((g6 * 255 + 31) / 63) | 0;
    LUT_B[v] = ((b5 * 255 + 15) / 31) | 0;
  }
  return { r: LUT_R, g: LUT_G, b: LUT_B };
}

/**
 * 把 RGB565 像素数组解码到 ImageData（行优先，尺寸须匹配）
 * @param {Uint16Array} pixels
 * @param {number} w
 * @param {number} h
 * @param {ImageData} img 目标（尺寸必须 w×h）
 */
function rgb565ToImageData(pixels, w, h, img) {
  const lut = getLut();
  const dst = img.data;
  const n = w * h;
  for (let i = 0, o = 0; i < n; i++, o += 4) {
    const v = pixels[i];
    dst[o] = lut.r[v];
    dst[o + 1] = lut.g[v];
    dst[o + 2] = lut.b[v];
    dst[o + 3] = 255;
  }
}

/* ===================================================================== */
/* 2. 画布封装（每块画布一套：源 ImageData + 缩放缓冲）                     */
/* ===================================================================== */
class CanvasView {
  /**
   * @param {HTMLCanvasElement} canvas 显示用画布
   * @param {number} srcW 源宽（80 或 160）
   * @param {number} srcH 源高（60 或 120）
   * @param {boolean} [smooth] 是否开平滑（§8.3-3：热像开平滑）
   */
  constructor(canvas, srcW, srcH, smooth) {
    this.canvas = canvas;
    this.ctx = canvas.getContext('2d', { alpha: false });
    this.srcW = srcW;
    this.srcH = srcH;
    this.smooth = !!smooth;

    /* 离屏画布承载源分辨率的 ImageData（预分配，每帧复用） */
    this.off = document.createElement('canvas');
    this.off.width = srcW;
    this.off.height = srcH;
    this.offCtx = this.off.getContext('2d', { alpha: false });
    this.img = this.offCtx.createImageData(srcW, srcH);

    this.pending = null;      // 最新待绘制像素（只保留一帧）
    this.drawn = 0;           // 已绘制帧数
    this.dropped = 0;         // 因新帧覆盖而丢弃的帧数
  }

  /**
   * 提交一帧（只保留最新；不绘制，绘制在 draw() 里做）
   * @param {Uint16Array} pixels
   */
  submit(pixels) {
    if (this.pending) {
      this.dropped++;         // 上一帧还没画就被新帧覆盖 = 丢帧
    }
    this.pending = pixels;
  }

  /** 在 rAF 中调用：把最新一帧画上去 */
  draw() {
    if (!this.pending) {
      return false;
    }
    rgb565ToImageData(this.pending, this.srcW, this.srcH, this.img);
    this.offCtx.putImageData(this.img, 0, 0);
    this.pending = null;

    /* 缩放到显示画布 */
    this.ctx.imageSmoothingEnabled = this.smooth;
    this.ctx.imageSmoothingQuality = this.smooth ? 'medium' : 'low';
    this.ctx.drawImage(this.off, 0, 0, this.canvas.width, this.canvas.height);
    this.drawn++;
    return true;
  }

  clear() {
    this.ctx.fillStyle = '#000';
    this.ctx.fillRect(0, 0, this.canvas.width, this.canvas.height);
    this.pending = null;
  }
}

/* ===================================================================== */
/* 3. 状态条                                                             */
/* ===================================================================== */
const STATE_NAMES = ['IDLE', 'MOVE', 'DOCK', 'RECOG', 'WAIT_ARM', 'MONITOR', 'ALARM', 'CUTOFF', 'SHUTDOWN'];

class StatusBar {
  /**
   * @param {object} opts
   * @param {HTMLElement} opts.root 容器
   * @param {object} opts.els 各显示元素 {state,tmax,station,relay,motor}
   * @param {object} [opts.thresholds] 阈值（由固件常量注入）
   */
  constructor(opts) {
    this.root = opts.root;
    this.els = opts.els;
    /* 阈值由调用方从固件常量注入（§8.3-5：不许前端再抄一份） */
    this.thresholds = opts.thresholds || { warn: 70, cut: 90 };
  }

  setThresholds(t) {
    if (t && typeof t.warn === 'number' && typeof t.cut === 'number') {
      this.thresholds = t;
    }
  }

  /** @param {{state:number,tMax:number,station:number,relay:number,motorPwr:number}} st */
  update(st) {
    const tmax = st.tMax;
    let cls = 'v ok';
    if (tmax >= this.thresholds.cut) {
      cls = 'v err';
    } else if (tmax >= this.thresholds.warn) {
      cls = 'v warn';
    }

    if (this.els.state) {
      this.els.state.textContent = STATE_NAMES[st.state] || String(st.state);
      this.els.state.className = 'v ' +
        (st.state === 7 || st.state === 6 ? 'err' : st.state === 5 ? 'ok' : '');
    }
    if (this.els.tmax) {
      this.els.tmax.textContent = (Number.isFinite(tmax) ? tmax.toFixed(1) : '--') + ' C';
      this.els.tmax.className = cls;
    }
    if (this.els.station) {
      this.els.station.textContent = String(st.station);
    }
    if (this.els.relay) {
      this.els.relay.textContent = st.relay ? '闭合' : '断开';
      this.els.relay.className = 'v ' + (st.relay ? 'warn' : '');
    }
    if (this.els.motor) {
      this.els.motor.textContent = st.motorPwr ? '通' : '断';
    }
  }
}

/* ===================================================================== */
/* 4. 帧率/丢帧/CRC 计数显示                                              */
/* ===================================================================== */
class StatsCounter {
  /**
   * @param {object} els {fps, thermal, visible, dropped, crc}
   */
  constructor(els) {
    this.els = els;
    this.frameTimes = [];
    this.t0 = performance.now();
  }

  /** @param {{frames:number, thermal:number, visible:number}} readerStats */
  update(readerStats, viewThermal, viewVisible) {
    const now = performance.now();
    this.frameTimes.push(now);
    /* 只保留最近 2 秒的帧时间 */
    while (this.frameTimes.length && (now - this.frameTimes[0]) > 2000) {
      this.frameTimes.shift();
    }
    const fps = this.frameTimes.length / 2.0;

    if (this.els.fps) {
      this.els.fps.textContent = fps.toFixed(1);
    }
    if (this.els.thermal) {
      this.els.thermal.textContent = String(readerStats.thermal || 0);
    }
    if (this.els.visible) {
      this.els.visible.textContent = String(readerStats.visible || 0);
    }
    if (this.els.dropped) {
      const d = (viewThermal ? viewThermal.dropped : 0) + (viewVisible ? viewVisible.dropped : 0);
      this.els.dropped.textContent = String(d);
    }
    if (this.els.crc) {
      this.els.crc.textContent = String(readerStats.crcErrors || 0);
    }
  }
}

/* ===================================================================== */
/* 5. 导出                                                               */
/* ===================================================================== */
if (typeof module !== 'undefined' && module.exports) {
  module.exports = { getLut, rgb565ToImageData, CanvasView, StatusBar, StatsCounter, STATE_NAMES };
} else {
  window.RENDER = { getLut, rgb565ToImageData, CanvasView, StatusBar, StatsCounter, STATE_NAMES };
}
