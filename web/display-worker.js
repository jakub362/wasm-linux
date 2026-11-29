// SPDX-License-Identifier: GPL-2.0-only
//
// Wasm Linux screen painter. The kernel's DRM driver (wasmdrm) scans out a buffer that lives in the
// kernel's shared memory; this worker copies it into the page canvas (an OffscreenCanvas) every frame,
// so painting never blocks the page's main thread (which relays all kernel <-> page messages).

let canvas = null, ctx = null, memory = null, image = null;
let scanout = null, visible = false;

const nextFrame = self.requestAnimationFrame
  ? (f) => self.requestAnimationFrame(f)
  : (f) => setTimeout(f, 16);

// XRGB8888 is B,G,R,X in memory; the canvas wants R,G,B,A.
const paint = () => {
  nextFrame(paint);
  if (!scanout || !visible || !memory) return;
  const { addr, width, height, pitch } = scanout;
  const buffer = memory.buffer;
  if (addr + pitch * height > buffer.byteLength || addr % 4) return;
  if (!image || image.width !== width || image.height !== height) image = ctx.createImageData(width, height);
  const dst = new Uint32Array(image.data.buffer);
  const src = new Uint32Array(buffer, addr, (pitch * height) >> 2);
  const stride = pitch >> 2;
  for (let y = 0, d = 0; y < height; y++) {
    for (let x = 0, s = y * stride; x < width; x++, s++, d++) {
      const p = src[s];
      dst[d] = 0xff000000 | ((p & 0xff) << 16) | (p & 0xff00) | ((p >> 16) & 0xff);
    }
  }
  ctx.putImageData(image, 0, 0);
};

self.onmessage = (event) => {
  const m = event.data;
  switch (m.method) {
    case "init":
      canvas = m.canvas;
      ctx = canvas.getContext("2d", { alpha: false });
      nextFrame(paint);
      break;
    case "memory":
      memory = m.memory;
      break;
    case "scanout":
      scanout = m.scanout;
      if (scanout && (canvas.width !== scanout.width || canvas.height !== scanout.height)) {
        canvas.width = scanout.width;
        canvas.height = scanout.height;
      }
      break;
    case "visible":
      visible = m.visible;
      break;
  }
};
