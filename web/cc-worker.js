// On-device compiler for Wasm Linux.
//
// Runs YoWASP clang/lld (LLVM compiled to WebAssembly) in a module worker next to the Linux VM. The `cc` command inside
// the VM (hostcc) sends a request blob through __wl_host_call; the page forwards it here and returns the result blob.
//
// Request (little endian): "WLC1", u32 argc, argc x (u32 len, bytes), then files: (u32 pathlen, path, u32 len, data)
//   repeated, ended by pathlen 0.
// Result: "WLR1", i32 exit code, u32 len + stdout, u32 len + stderr, then files: (u32 pathlen, path, u32 mode, u32 len,
//   data) repeated, ended by pathlen 0. Only files the tool created or changed are returned.

const base = new URL("./toolchain/", self.location.href);
const compressed = new Set(["llvm.core.wasm", "llvm.core2.wasm", "llvm.core3.wasm", "llvm.core4.wasm", "llvm-resources.tar"]);
const SYSROOT = "__wlsys";

// The toolchain files are stored gzipped (Cloudflare Pages has a 25 MiB file limit). YoWASP fetches them by name, so
// serve the decompressed versions from here. This has to be in place before the bundle is imported.
const realFetch = globalThis.fetch.bind(globalThis);
globalThis.fetch = async (url, options) => {
  const name = new URL(url, self.location.href).pathname.split("/").pop();
  if (compressed.has(name)) {
    progress(`downloading ${name}...`);
    const response = await realFetch(new URL(name + ".gz", base));
    if (!response.ok) throw new Error(`cannot fetch ${name}.gz: ${response.status}`);
    const body = response.body.pipeThrough(new DecompressionStream("gzip"));
    const type = name.endsWith(".wasm") ? "application/wasm" : "application/octet-stream";
    return new Response(body, { headers: { "content-type": type } });
  }
  return realFetch(url, options);
};

const progress = (text) => self.postMessage({ type: "progress", text });

let toolchain = null;
const loadToolchain = () => {
  if (!toolchain) {
    toolchain = (async () => {
      progress("loading clang (first time only, about 26 MB)...");
      const yowasp = await import(new URL("bundle.js", base).href);
      const tar = await realFetch(new URL("wl-sysroot.tar.gz", base));
      if (!tar.ok) throw new Error(`cannot fetch wl-sysroot.tar.gz: ${tar.status}`);
      const sysroot = untar(await new Response(tar.body.pipeThrough(new DecompressionStream("gzip"))).arrayBuffer());
      return { yowasp, sysroot };
    })();
  }
  return toolchain;
};

// Minimal ustar reader -> YoWASP tree.
function untar(buffer) {
  const bytes = new Uint8Array(buffer);
  const text = new TextDecoder();
  const root = {};
  const str = (off, len) => {
    let end = off;
    while (end < off + len && bytes[end]) end++;
    return text.decode(bytes.subarray(off, end));
  };
  for (let off = 0; off + 512 <= bytes.length;) {
    const name = str(off, 100);
    if (!name) break;
    const prefix = str(off + 345, 155);
    const size = parseInt(str(off + 124, 12).trim() || "0", 8);
    const type = String.fromCharCode(bytes[off + 156] || 48);
    const path = (prefix ? prefix + "/" : "") + name;
    const parts = path.replace(/^\.\//, "").split("/").filter(Boolean);
    let dir = root;
    for (const p of parts.slice(0, -1)) dir = dir[p] ??= {};
    const leaf = parts[parts.length - 1];
    if (leaf) {
      if (type === "5") dir[leaf] ??= {};
      else if (type === "0" || type === "\0") dir[leaf] = bytes.slice(off + 512, off + 512 + size);
    }
    off += 512 + Math.ceil(size / 512) * 512;
  }
  return root;
}

function parseRequest(buf) {
  const view = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
  const text = new TextDecoder();
  let off = 0;
  const u32 = () => { const v = view.getUint32(off, true); off += 4; return v; };
  const bytes = (n) => { const b = buf.subarray(off, off + n); off += n; return b; };
  if (text.decode(bytes(4)) !== "WLC1") throw new Error("bad request magic");
  const args = [];
  for (let argc = u32(); argc > 0; argc--) args.push(text.decode(bytes(u32())));
  const files = new Map();
  for (;;) {
    const plen = u32();
    if (plen === 0) break;
    const path = text.decode(bytes(plen));
    files.set(path, bytes(u32()).slice());
  }
  return { args, files };
}

function toTree(files, sysroot) {
  const root = { [SYSROOT]: sysroot };
  for (const [path, data] of files) {
    const parts = path.split("/").filter(Boolean);
    let dir = root;
    for (const p of parts.slice(0, -1)) dir = dir[p] ??= {};
    dir[parts[parts.length - 1]] = data;
  }
  return root;
}

function flatten(tree, prefix, out) {
  for (const [name, value] of Object.entries(tree || {})) {
    const path = prefix ? prefix + "/" + name : name;
    if (value instanceof Uint8Array) out.set(path, value);
    else if (typeof value === "string") out.set(path, new TextEncoder().encode(value));
    else flatten(value, path, out);
  }
  return out;
}

const same = (a, b) => a && b && a.length === b.length && a.every((v, i) => v === b[i]);

function isExecutable(data) {
  // A linked Wasm Linux program starts with a "dylink.0" custom section (objects have "linking" instead).
  if (data.length < 20 || data[0] !== 0 || data[1] !== 0x61 || data[2] !== 0x73 || data[3] !== 0x6d) return false;
  return new TextDecoder().decode(data.subarray(8, 32)).includes("dylink.0");
}

function encodeResult(code, stdout, stderr, files) {
  const enc = new TextEncoder();
  const parts = [];
  let size = 0;
  const push = (b) => { parts.push(b); size += b.length; };
  const u32 = (v) => { const b = new Uint8Array(4); new DataView(b.buffer).setUint32(0, v >>> 0, true); push(b); };
  push(enc.encode("WLR1"));
  u32(code);
  u32(stdout.length); push(stdout);
  u32(stderr.length); push(stderr);
  for (const [path, data] of files) {
    const p = enc.encode(path);
    u32(p.length); push(p);
    u32(isExecutable(data) ? 0o755 : 0o644);
    u32(data.length); push(data);
  }
  u32(0);
  const out = new Uint8Array(size);
  let off = 0;
  for (const b of parts) { out.set(b, off); off += b.length; }
  return out;
}

// Drop wasm-ld's harmless "main" signature warning: crt1.o's main(argc, argv, envp) calls clang's
// main(argc, argv) wrapper on purpose (see pkgtools/rt/main_void.c).
const quietLinker = (text) => text.replace(
  /wasm-ld: warning: function signature mismatch: main\n(>>> defined as [^\n]*\n){2}/g, "");

const concat = (chunks, isStderr) => {
  if (isStderr) {
    const text = new TextDecoder().decode(concat(chunks));
    return new TextEncoder().encode(quietLinker(text));
  }
  const out = new Uint8Array(chunks.reduce((n, c) => n + c.length, 0));
  let off = 0;
  for (const c of chunks) { out.set(c, off); off += c.length; }
  return out;
};

async function run(request) {
  const { args, files } = parseRequest(request);
  const { yowasp, sysroot } = await loadToolchain();
  const stdout = [], stderr = [];
  const options = {
    stdout: (b) => { if (b) stdout.push(b.slice()); },
    stderr: (b) => { if (b) stderr.push(b.slice()); },
    decodeASCII: false,
  };
  const tree = toTree(files, sysroot);
  let code = 0, outTree;
  try {
    outTree = (args[0] === "clang" || args[0] === "clang++")
      ? await yowasp.runClang(args, tree, options)
      : await yowasp.runLLVM(args, tree, options);
  } catch (e) {
    if (typeof e.code === "number") {
      code = e.code;
      outTree = e.files;
    } else {
      code = 1;
      stderr.push(new TextEncoder().encode(`cc: toolchain error: ${e && e.message || e}\n`));
    }
  }
  // Send back new or changed files, but only inside folders the request had (plus new top-level files such as
  // a.out), so nothing the toolchain mounts for itself (sysroot, resources) leaks into the user's folder.
  const topDirs = new Set([...files.keys()].filter((p) => p.includes("/")).map((p) => p.split("/")[0]));
  const oIndex = args.indexOf("-o");
  const outPath = oIndex >= 0 ? (args[oIndex + 1] || "").replace(/^\.\//, "") : null;
  const changed = new Map();
  for (const [path, data] of flatten(outTree, "", new Map())) {
    const top = path.split("/")[0];
    if (top === SYSROOT) continue;
    if (path.includes("/") && !topDirs.has(top) && path !== outPath) continue;
    if (!same(files.get(path), data)) changed.set(path, data);
  }
  return encodeResult(code, concat(stdout), concat(stderr, true), changed);
}

self.onmessage = async (event) => {
  const { id, request } = event.data;
  try {
    const result = await run(request);
    self.postMessage({ type: "result", id, result }, [result.buffer]);
  } catch (e) {
    self.postMessage({ type: "error", id, message: String(e && e.message || e) });
  }
};
