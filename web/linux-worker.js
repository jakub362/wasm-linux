// SPDX-License-Identifier: GPL-2.0-only

(function (console) {
  let port = self;
  let variant;
  let arch_bits;
  let Ulong;
  let memory = null;  // Note: memory.buffer has to be re-accessed after growing the memory!

  // Separate memory per process (docs/MMU.md). user_memory is the memory the current task's program runs in: its
  // own WebAssembly.Memory when the process is isolated (kernel.wasm_isolate), else the kernel's memory (nommu: all
  // processes share it). The kernel reaches an isolated process's memory only through the wasm_user_* callbacks.
  let user_memory = null;
  let user_mm = 0;  // the mm (struct mm_struct *) user_memory belongs to, when isolated
  const user_mem = () => user_memory || memory;
  // Shared mappings in isolated processes (docs/MMU.md, phase 2): the three-way merge module and its instances.
  const SYNC_WASM = "AGFzbQEAAAABEAJgA39/fwF/YAR/f39/AX8CGQIDZW52AXUCAwGAgAQDZW52AWsCAwGAgAQDAwIAAQcIAQRzeW5jAAEK0QECUgEDfiAAKQMAIQMgAilDAQAhBCADIARSBEAgASADN0MBACACIAM3QwEAQQEPCyABKUMBACEFIAUgBFIEQCAAIAU3AwAgAiAFN0MBAEEBDwtBAAt8AQJ/IAAgA2ohBAJAA0AgACAETw0BIAD9AAQAIAL9AEQBAP0j/WMgAf0ARAEAIAL9AEQBAP0j/WNxRQRAIAUgACABIAIQAGohBSAFIABBCGogAUEIaiACQQhqEABqIQULIABBEGohACABQRBqIQEgAkEQaiECDAALCyAFCw==";
  let sync_module = null;
  const sync_instances = new WeakMap();
  let user_u8_cache = null;
  const user_u8 = () => {
    const buffer = user_mem().buffer;
    if (!user_u8_cache || user_u8_cache.buffer !== buffer) user_u8_cache = new Uint8Array(buffer);
    return user_u8_cache;
  };
  let kernel_u8_cache = null;
  const kernel_u8 = () => {
    const buffer = memory.buffer;
    if (!kernel_u8_cache || kernel_u8_cache.buffer !== buffer) kernel_u8_cache = new Uint8Array(buffer);
    return kernel_u8_cache;
  };
  let locks = null;
  let input_ring = null;  // Wasm Linux: shared input event ring (see linux.js).
  const text_decoder = new TextDecoder("utf-8");
  const text_encoder = new TextEncoder();

  /// A string denoting the runner name (same as Worker name), useful for debugging.
  let runner_name = "[Unknown]";

  /// SAB-backed storage for last process in switch_to (when it returns back from another task).
  let switch_to_last_task = null;

  /// The vmlinux instance, to handle boot, idle, kthreads and syscalls etc.
  let vmlinux_instance = null;

  /// The user executable (if any) to run when we're not in vmlinux.
  let user_executable = null;
  /// The same once it is compiled, and an exec'd program's bytes while they arrive (wasm_user_image).
  let user_module = null;
  let user_image = null;
  let user_executable_params = null;

  /// The user executabe instance, or null. Try using the instance variable in the promise over this one if possible.
  let user_executable_instance = null;
  let user_executable_imports = null;

  /// Flag that a clone callback should be called instead of _start().
  let should_call_clone_callback = false;

  /// A fork() in progress: the program asked for it and is unwinding its call stack (see fork_driver).
  let fork_request = null;

  /// A messenger to synchronize with the main thread, as well as communicate how many bytes were read on the console.
  let console_read_messenger = new Int32Array(new SharedArrayBuffer(4));

  /// An exception type used to abort part of execution (useful for collapsing the call stack of user code).
  class Trap extends Error {
    constructor(kind) {
      super("This exception should be ignored. It is part of Linux/Wasm host glue.");
      Error.captureStackTrace && Error.captureStackTrace(this, Trap);
      this.name = "Trap";
      this.kind = kind;
    }
  }

  // A thrown JS exception is caught by Wasm exception handling: C++ built with -fwasm-exceptions catches it in every
  // noexcept function (and catch (...)) and calls std::terminate(). exec() from such code (Qt's QProcess child,
  // between clone(CLONE_VM | CLONE_VFORK) and execve()) then died with "libc++abi: terminating" instead of running the
  // new program. A Wasm trap can't be caught by Wasm code, so collapse the user stack with one: remember the Trap,
  // execute `unreachable`, and turn the RuntimeError back into the Trap where it is caught (user_executable_error).
  const trap_instance = new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array([
    0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,     // magic, version
    0x01, 0x04, 0x01, 0x60, 0x00, 0x00,                 // type 0: () -> ()
    0x03, 0x02, 0x01, 0x00,                             // func 0: type 0
    0x07, 0x08, 0x01, 0x04, 0x74, 0x72, 0x61, 0x70, 0x00, 0x00, // export "trap" = func 0
    0x0a, 0x05, 0x01, 0x03, 0x00, 0x00, 0x0b,           // func 0: unreachable
  ])));
  let pending_trap = null;
  const host_trap = (kind) => {
    pending_trap = new Trap(kind);
    trap_instance.exports.trap();
    throw pending_trap; // not reached
  };
  const take_trap = (error) => {
    if (pending_trap && error instanceof WebAssembly.RuntimeError) {
      error = pending_trap;
      pending_trap = null;
    }
    return error;
  };

  const log = (message) => {
    port.postMessage({
      method: "log",
      message: "[Runner " + runner_name + "]: " + message,
    });
  };

  /// The dylink.0 section of a module (WASM_DYLINK_MEM_INFO: memory size, memory alignment, table size, table
  /// alignment, both alignments as powers of two).
  const dylink_info = (module) => {
    const info = { mem: 0, memalign: 0, table: 0, tablealign: 0 };
    const sections = WebAssembly.Module.customSections(module, "dylink.0");
    if (sections.length) {
      const b = new Uint8Array(sections[0]);
      let p = 0;
      const uleb = () => {
        let r = 0, shift = 0, c;
        do { c = b[p++]; r += (c & 0x7f) * 2 ** shift; shift += 7; } while (c & 0x80);
        return r;
      };
      while (p < b.length) {
        const type = b[p++], end = uleb() + p;
        if (type === 1) { info.mem = uleb(); info.memalign = uleb(); info.table = uleb(); info.tablealign = uleb(); break; }
        p = end;
      }
    }
    return info;
  };

  /// Wasm Linux: the function table a program needs. It used to be a fixed 4096, and a Qt program needs more than
  /// 20,000.
  const program_table_size = (module, table_base) => {
    return Math.max(4096, table_base + dylink_info(module).table + 16);
  };

  /// Get a JS string object from a (nul-terminated) C-string in a Uint8Array.
  const get_cstring = (memory, index) => {
    const memory_u8 = new Uint8Array(memory.buffer);
    let end;
    for (end = index; memory_u8[end]; ++end); // Find terminating nul-character.
    return text_decoder.decode(memory_u8.slice(index, end));
  };

  const lock_notify = (lock, count) => {
    Atomics.store(locks._memory, locks[lock], 1);
    Atomics.notify(locks._memory, locks[lock], count || 1);
  };

  const lock_wait = (lock) => {
    Atomics.wait(locks._memory, locks[lock], 0);
    Atomics.store(locks._memory, locks[lock], 0);
  };

  const serialize_me = () => {
    // Wait for some other task or CPU to wake us up.
    lock_wait("serialize");
    return switch_to_last_task[0];  // last_task was written by the caller just prior to waking.
  };

  /// Modules loaded while a program runs (dlopen, JIT; docs/JIT.md). The C side (rt/wlmod.c) keeps a log of what is
  /// loaded in the process's shared memory; every thread (Worker) has its own function table, so each one replays the
  /// log (at start, and when the program calls __wl_module_sync) and ends up with the same table indices.
  ///   log: u32 lock, count, table_next, 0; then entries of 6 u32 (kind, id, a, b, c, d) at offset 16:
  ///     1 load: bytes, len, memory_base, table_base      2 bind: name, table index (a function of module id)
  ///     3 gotfunc: name, table index (a function of the program or a module that others take the address of)
  let module_mods = new Map();      // id -> { instance, memory_base }
  let module_gotfunc = new Map();   // name -> table index
  let module_replayed = 0;
  let module_table0 = 0;            // The initial table length (before anything was loaded).
  const MODLOG_ENTRIES = 16;

  const module_api = {
    reset: () => { module_mods = new Map(); module_gotfunc = new Map(); module_replayed = 0; module_table0 = 0; },

    table: () => user_executable_imports.env.__indirect_function_table,

    /// A symbol of the program or of a loaded module: { fn } or { addr } (data addresses are relative to the
    /// module's __memory_base in its exports).
    find: (name) => {
      const sources = [];
      if (user_executable_instance) sources.push([user_executable_instance.exports, Number(user_executable_params.data_start)]);
      for (const m of module_mods.values()) sources.push([m.instance.exports, m.memory_base]);
      for (const [exports, base] of sources) {
        const v = exports[name];
        if (v === undefined) continue;
        if (typeof v === "function") return { fn: v };
        if (v instanceof WebAssembly.Global) return { addr: Number(v.value) + base };
      }
      return null;
    },

    set_slot: (index, fn) => {
      const table = module_api.table();
      if (index >= table.length) table.grow(index + 1 - table.length);
      table.set(index, fn);
    },

    /// Check a module and say what the loader needs: out = { memory size, memory align (log2), table size,
    /// table align (log2), initial table length }, then the names of the functions it takes the address of
    /// (GOT.func), nul-separated, ending with an empty name. Fails with -ENOENT if a symbol is missing.
    info: (bytes, len, out) => {
      try {
        const module = new WebAssembly.Module(user_u8().slice(bytes, bytes + len));
        const d = dylink_info(module);
        if (!module_table0) module_table0 = module_api.table().length;
        const names = [];
        for (const i of WebAssembly.Module.imports(module)) {
          if (i.module == "env" && /^(memory|__indirect_function_table|__stack_pointer|__memory_base|__table_base|__table_base32|__wasm_.*|__wl_.*)$/.test(i.name)) continue;
          if (i.module == "env") {
            const f = module_api.find(i.name);
            if (!f || !f.fn) { log("module: undefined function " + i.name); return -2; }
          } else if (i.module == "GOT.mem") {
            const f = module_api.find(i.name);
            if (!f || f.addr === undefined) { log("module: undefined variable " + i.name); return -2; }
          } else if (i.module == "GOT.func") {
            const f = module_api.find(i.name);
            if (!f || !f.fn) { log("module: undefined function " + i.name); return -2; }
            names.push(i.name);
          } else {
            return -38;
          }
        }
        const encoded = text_encoder.encode(names.join("\0") + "\0\0");
        if (encoded.length > 8192) return -12;
        const u32 = new Uint32Array(user_mem().buffer);
        u32[out >> 2] = d.mem; u32[(out >> 2) + 1] = d.memalign; u32[(out >> 2) + 2] = d.table;
        u32[(out >> 2) + 3] = d.tablealign; u32[(out >> 2) + 4] = module_table0;
        new Uint8Array(user_mem().buffer).set(encoded, out + 20);
        return 0;
      } catch (e) {
        log("module: " + e);
        return -22;
      }
    },

    load: (bytes, len, memory_base, table_base, id, replay) => {
      try {
        const module = new WebAssembly.Module(user_u8().slice(bytes, bytes + len));
        const d = dylink_info(module);
        const env = Object.assign({}, user_executable_imports.env, {
          __memory_base: new WebAssembly.Global({ value: 'i' + arch_bits, mutable: false }, Ulong(memory_base)),
          __table_base: new WebAssembly.Global({ value: 'i' + arch_bits, mutable: false }, Ulong(table_base)),
          __table_base32: new WebAssembly.Global({ value: 'i32', mutable: false }, table_base),
        });
        const got_mem = {}, got_func = {};
        for (const i of WebAssembly.Module.imports(module)) {
          if (i.module == "env" && env[i.name] === undefined) {
            const f = module_api.find(i.name);
            if (!f || !f.fn) throw new Error("undefined function " + i.name);
            env[i.name] = f.fn;
          } else if (i.module == "GOT.mem") {
            const f = module_api.find(i.name);
            if (!f || f.addr === undefined) throw new Error("undefined variable " + i.name);
            got_mem[i.name] = new WebAssembly.Global({ value: 'i32', mutable: true }, f.addr);
          } else if (i.module == "GOT.func") {
            const slot = module_gotfunc.get(i.name);
            if (slot === undefined) throw new Error("no table slot for " + i.name);
            got_func[i.name] = new WebAssembly.Global({ value: 'i32', mutable: true }, slot);
          }
        }
        const table = module_api.table();
        if (table_base + d.table > table.length) table.grow(table_base + d.table - table.length);
        const instance = new WebAssembly.Instance(module, { env, "GOT.mem": got_mem, "GOT.func": got_func });
        module_mods.set(id, { instance, memory_base, table_base, table_size: d.table });
        if (!replay) {
          if (instance.exports.__wasm_apply_data_relocs) instance.exports.__wasm_apply_data_relocs();
          if (instance.exports.__wasm_call_ctors) instance.exports.__wasm_call_ctors();
        }
        return 0;
      } catch (e) {
        log("__wl_module_load: " + e);
        return -22;
      }
    },

    /// Where a function already is in the table (the module's own element segment holds the functions whose
    /// address its code takes), so that a pointer the module stored in its data equals what dlsym returns. 0: not there.
    existing_slot: (fn, from, count) => {
      const table = module_api.table();
      for (let i = from; i < from + count && i < table.length; i++) if (table.get(i) === fn) return i;
      return 0;
    },

    lookup: (id, name, out) => {
      const view = new Uint32Array(user_mem().buffer);
      if (id === 0xffffffff) {  // The program and every module.
        const key = get_cstring(user_mem(), name);
        const f = module_api.find(key);
        if (!f) return -1;
        if (f.fn) {
          let slot = module_api.existing_slot(f.fn, Number(user_executable_params.table_start), module_table0 || 1 << 16);
          for (const m of module_mods.values()) if (!slot) slot = module_api.existing_slot(f.fn, m.table_base, m.table_size);
          view[out >> 2] = slot;
          return 0;
        }
        view[out >> 2] = f.addr;
        return 1;
      }
      const m = module_mods.get(id);
      if (!m) return -1;
      const v = m.instance.exports[get_cstring(user_mem(), name)];
      if (typeof v === "function") {
        view[out >> 2] = module_api.existing_slot(v, m.table_base, m.table_size);
        return 0;
      }
      if (v instanceof WebAssembly.Global) {
        view[out >> 2] = Number(v.value) + m.memory_base;
        return 1;
      }
      return -1;
    },

    bind: (id, name, index) => {
      const m = module_mods.get(id);
      const v = m && m.instance.exports[get_cstring(user_mem(), name)];
      if (typeof v !== "function") return -2;
      module_api.set_slot(index, v);
      return 0;
    },

    /// Apply the log entries this thread hasn't seen yet. Returns 0 or the first error.
    sync: (log_addr) => {
      if (!log_addr) return 0;
      const u32 = new Uint32Array(user_mem().buffer);
      const count = Atomics.load(u32, (log_addr >> 2) + 1);
      let result = 0;
      for (; module_replayed < count; module_replayed++) {
        const e = (log_addr >> 2) + MODLOG_ENTRIES + module_replayed * 6;
        const kind = u32[e], id = u32[e + 1], a = u32[e + 2], b = u32[e + 3], c = u32[e + 4], d = u32[e + 5];
        let r = 0;
        if (kind == 1) {
          r = module_api.load(a, b, c, d, id, true);
          // The thread that logged the load runs the module's initialization (relocations, constructors) once:
          // C asks for it with a second call, __wl_module_init (see rt/wlmod.c).
        } else if (kind == 2) {
          r = module_api.bind(id, a, b);
        } else if (kind == 3) {
          const f = module_api.find(get_cstring(user_mem(), a));
          if (f && f.fn) module_api.set_slot(b, f.fn); else r = -2;
          module_gotfunc.set(get_cstring(user_mem(), a), b);
        }
        if (r && !result) result = r;
      }
      return result;
    },

    /// Run a freshly loaded module's relocations and constructors (once, in the thread that loaded it).
    init: (id) => {
      const m = module_mods.get(id);
      if (!m) return -22;
      try {
        if (m.instance.exports.__wasm_apply_data_relocs) m.instance.exports.__wasm_apply_data_relocs();
        if (m.instance.exports.__wasm_call_ctors) m.instance.exports.__wasm_call_ctors();
        return 0;
      } catch (e) {
        log("__wl_module_init: " + e);
        return -22;
      }
    },
  };

  /// Callbacks from within Linux/Wasm out to our host code (cpu is not neccessarily ours).
  const host_callbacks = {
    /// Start secondary CPU.
    wasm_start_cpu: (cpu, idle_task) => {
      // New web workers cannot be spawned from within a Worker in most browsers. It can currently not be spawned from
      // within a SharedWorker in any browser. Do it on the main thread instead.
      port.postMessage({ method: "start_secondary", cpu: cpu, idle_task: idle_task });
    },

    /// Stop secondary CPU (rather abruptly).
    wasm_stop_cpu: (cpu) => {
      port.postMessage({ method: "stop_secondary", cpu: cpu });
    },

    /// Creation of tasks on our end. Runs them too.
    wasm_create_and_run_task: (prev_task, new_task, name, bin_start, bin_end, data_start, table_start, mm, isolated) => {
      // Tell main to create the new task, and then run it for the first time!
      port.postMessage({
        method: "create_and_run_task",
        prev_task: prev_task,
        new_task: new_task,
        name: get_cstring(memory, name),

        // For user tasks, there is user code to load first before trying to run it.
        user_executable: bin_start ? {
          bin_start: bin_start,
          bin_end: bin_end,
          data_start: data_start,
          table_start: table_start,
        } : null,
        // An isolated process's threads (and a vfork child before exec) run in its memory (main keeps them by mm).
        mm: isolated ? Number(mm) : 0,
      });

      // Serialize this (old) task.
      return serialize_me();
    },

    /// Remove a task created by wasm_create_and_run_task().
    wasm_release_task: (dead_task) => {
      port.postMessage({
        method: "release_task",
        dead_task: dead_task,
      });
    },

    /// Serialization of tasks (idle tasks and before SMP is started).
    wasm_serialize_tasks: (prev_task, next_task) => {
      // Notify the next task that it can run again.
      port.postMessage({
        method: "serialize_tasks",
        prev_task: prev_task,
        next_task: next_task,
      });

      // Serialize this (old) task.
      return serialize_me();
    },

    /// Kernel panic. We can't proceed.
    wasm_panic: (msg) => {
      const message = "Kernel panic: " + get_cstring(memory, msg);
      console.error(message);
      log(message);

      // This will stop execution of the current task.
      host_trap("panic");
    },

    /// Dump a stack trace into a text buffer. (The exact format is implementation-defined and varies by browser.)
    wasm_dump_stacktrace: (stack_trace, max_size) => {
      try {
        throw new Error();
      } catch (error) {
        const memory_u8 = new Uint8Array(memory.buffer);
        const encoded = text_encoder.encode(error.stack).slice(0, max_size - 1);
        memory_u8.set(encoded, stack_trace);
        memory_u8[stack_trace + encoded.length] = 0;
      }
    },

    // Separate memory per process (docs/MMU.md, kernel arch/wasm/include/asm/wasm.h).

    /// exec made mm the current task's address space: give it a memory of its own if asked and possible.
    wasm_user_activate: (mm, isolated) => {
      user_image = null;
      if (isolated) {
        try {
          // Addresses up to 2 GiB (WASM_USER_LIMIT in mm/nommu.c); the kernel grows it with wasm_user_reserve().
          const own = new WebAssembly.Memory({ initial: 1, maximum: 32768, shared: true });
          user_memory = own;
          user_mm = Number(mm);
          port.postMessage({ method: "register_mm", mm: user_mm, memory: own });
          return 1;
        } catch (error) {
          // The browser allows only so many memories (about 124 in Chrome): fall back to the kernel's.
          log("No memory of its own for a new process (" + error.message + "); it shares the kernel's.");
        }
      }
      user_memory = null;
      user_mm = 0;
      return 0;
    },

    /// exec of an isolated process: the next piece of the program file. It is compiled by wasm_load_executable().
    wasm_user_image: (kaddr, n, at, total) => {
      try {
        if (!Number(at)) user_image = new Uint8Array(Number(total));
        user_image.set(kernel_u8().subarray(Number(kaddr), Number(kaddr) + Number(n)), Number(at));
        return 0;
      } catch (error) {
        log("exec: no memory for the program (" + error.message + ")");
        user_image = null;
        return -12; // ENOMEM
      }
    },

    /// fork(): the new mm gets a memory that is a byte copy of the current task's (docs/MMU.md, phase 4).
    wasm_user_dup: (old_mm, new_mm) => {
      try {
        const src = user_mem();
        const pages = src.buffer.byteLength / 65536;
        const own = new WebAssembly.Memory({ initial: pages, maximum: 32768, shared: true });
        new Uint8Array(own.buffer).set(new Uint8Array(src.buffer));
        port.postMessage({ method: "register_mm", mm: Number(new_mm), memory: own });
        port.postMessage({ method: "register_module", mm: Number(new_mm), module: user_module });
        return 0;
      } catch (error) {
        log("fork: no memory for the child (" + error.message + ")");
        return -12; // ENOMEM
      }
    },

    /// mm is gone; main can forget its memory (the garbage collector frees it).
    wasm_user_release: (mm) => {
      port.postMessage({ method: "release_mm", mm: Number(mm) });
    },

    wasm_user_copy: (kaddr, uaddr, n, to_user) => {
      const u = user_u8();
      const k = kernel_u8();
      const user = Number(uaddr), kernel = Number(kaddr), count = Number(n);
      const ok = Math.max(0, Math.min(count, u.length - user));
      if (ok > 0) {
        if (to_user) u.set(k.subarray(kernel, kernel + ok), user);
        else k.set(u.subarray(user, user + ok), kernel);
      }
      return count - ok;
    },

    /// Merge a shared mapping's process copy, kernel object and shadow (see wasm_user_sync() in asm/wasm.h).
    /// The three-way merge is a small multi-memory Wasm module (source: docs/sync.wat; assembled with wabt, multi-memory and SIMD).
    wasm_user_sync: (uaddr, kaddr, saddr, n) => {
      const own = user_mem();
      let sync = sync_instances.get(own);
      if (!sync) {
        sync_module ||= new WebAssembly.Module(Uint8Array.from(atob(SYNC_WASM), (c) => c.charCodeAt(0)));
        sync = new WebAssembly.Instance(sync_module, { env: { u: own, k: memory } }).exports.sync;
        sync_instances.set(own, sync);
      }
      return sync(Number(uaddr), Number(kaddr), Number(saddr), Number(n));
    },

    wasm_user_clear: (uaddr, n) => {
      const u = user_u8();
      const user = Number(uaddr), count = Number(n);
      const ok = Math.max(0, Math.min(count, u.length - user));
      if (ok > 0) u.fill(0, user, user + ok);
      return count - ok;
    },

    wasm_user_move: (dst, src, n) => {
      const u = user_u8();
      const d = Number(dst), from = Number(src), count = Number(n);
      if (d + count > u.length || from + count > u.length) return count;
      u.copyWithin(d, from, from + count);
      return 0;
    },

    wasm_user_reserve: (end) => {
      const own = user_mem();
      const pages = Math.ceil(Number(end) / 0x10000);
      const have = own.buffer.byteLength / 0x10000;
      if (pages > have) {
        try {
          own.grow(pages - have);
        } catch (error) {
          return -12;  // ENOMEM
        }
      }
      return 0;
    },

    /// Futex atomics on the u32 at uaddr (see asm/futex.h): returns the old value through oval (kernel memory).
    wasm_user_atomic: (op, oparg, oval, uaddr) => {
      const user = Number(uaddr);
      const u32 = new Int32Array(user_mem().buffer);
      if (user & 3 || user + 4 > u32.length * 4) return -14;  // EFAULT
      const i = user >> 2, arg = oparg | 0;
      const k = new DataView(memory.buffer);
      let old;
      switch (op) {
        case 0: old = Atomics.exchange(u32, i, arg); break;     // FUTEX_OP_SET
        case 1: old = Atomics.add(u32, i, arg); break;          // FUTEX_OP_ADD
        case 2: old = Atomics.or(u32, i, arg); break;           // FUTEX_OP_OR
        case 3: old = Atomics.and(u32, i, ~arg); break;         // FUTEX_OP_ANDN
        case 4: old = Atomics.xor(u32, i, arg); break;          // FUTEX_OP_XOR
        case 100: old = Atomics.compareExchange(u32, i, k.getInt32(Number(oval), true), arg); break;  // cmpxchg
        default: return -38;  // ENOSYS
      }
      k.setInt32(Number(oval), old, true);
      return 0;
    },

    /// Copy between kernel memory and the memory of mm, maybe another process's (/proc/PID/cmdline, ptrace).
    wasm_user_access_remote: (mm, uaddr, kaddr, len, write) => {
      if (user_mm && Number(mm) == user_mm) {
        const left = host_callbacks.wasm_user_copy(kaddr, uaddr, len, write);
        return Number(len) - Number(left);
      }
      // Only main knows every process's memory: ask it, and wait (like console reads).
      const flag = new Int32Array(new SharedArrayBuffer(8));
      port.postMessage({ method: "user_access_remote", mm: Number(mm), uaddr: Number(uaddr), kaddr: Number(kaddr),
                         len: Number(len), write: write, flag: flag });
      Atomics.wait(flag, 0, 0);
      return Atomics.load(flag, 1);
    },

    /// Replace the currently executing image (kthread spawning init, or user process) with a new user process image.
    wasm_load_executable: (bin_start, bin_end, data_start, table_start) => {
      user_module = null;
      const mm = user_mm, image = user_image;
      user_image = null;
      // An isolated process's program is compiled once: main keeps it by mm, for new threads and fork children.
      user_executable = WebAssembly.compile(image || new Uint8Array(memory.buffer).slice(bin_start, bin_end))
        .then((module) => {
          user_module = module;
          if (image) port.postMessage({ method: "register_module", mm: mm, module: module });
          return module;
        });
      user_executable_params = {
        data_start: data_start,
        table_start: table_start,
      };

      // We release our reference already, just to be sure. The promise chain will still have a reference until the
      // kernel exits back to userland, which will termintate the user executable with a Trap.
      user_executable_instance = null;
      user_executable_imports = null;
      module_api.reset();
    },

    /// Handle user mode return (e.g. from syscall) that should not proceed normally. (Not called on normal returns.)
    wasm_user_mode_tail: (flow) => {
      if (flow == -1) {
        // Exec has been called and we should not return from the syscall. Trap() to collapse the call stack of the user
        // executable. When swallowed, run the new user executable that was already preloaded by wasm_load_executable().
        // This takes precedence of signal handlers or signal return - no reason to run any old user code!
        host_trap("reload_program");
      } else if (flow >= 1 && flow <= 3) {
        // First, handle any signal (possibly stacked). Then, handle any signal return (happens after stacked signals).
        // If exec() happens, we will slip out in the catch-else clause, ensuring the sigreturn does not proceed.
        if (flow & 1) {
          try {
            if (user_executable_instance.exports.__libc_handle_signal) {
              // Setup signal frame...
              user_executable_imports.env.__stack_pointer.value = vmlinux_instance.exports.get_user_stack_pointer();
              user_executable_instance.exports.__set_tls_base(vmlinux_instance.exports.get_user_tls_base());

              user_executable_instance.exports.__libc_handle_signal();
              throw new Error("Wasm function __libc_handle_signal() returned (it should never return)!");
            } else {
              throw new Error("Wasm function __libc_handle_signal() not defined!");
            }
          } catch (error) {
            // signal_return is a thrown Trap (only libc's assembly is on the stack); anything else, including the
            // RuntimeError of an exec() from a signal handler (host_trap), goes on up unchanged.
            if (error instanceof Trap && error.kind == "signal_return") {
              // ...restore signal frame.
              user_executable_imports.env.__stack_pointer.value = vmlinux_instance.exports.get_user_stack_pointer();
              user_executable_instance.exports.__set_tls_base(vmlinux_instance.exports.get_user_tls_base());
            } else {
              // Either a genuine error, or a Trap() from exec() (signal handlers are allowed to call exec()).
              throw error;
            }
          }
        }

        if (flow & 2) {
          throw new Trap("signal_return");
        }
      } else {
        throw new Error("wasm_syscall_tail called with unknown kind");
      }
    },

    // After this line follows host callbacks used by various drivers. In the future, we may make drivers more
    // modularized and allow them to allocate certain resources, like host callbacks, IRQ numbers, even syscalls...

    // Host callbacks by the Wasm-default clocksource.

    wasm_cpu_clock_get_monotonic: () => {
      // Convert this double in ms to u64 in us.
      // Modern browsers can on good days reach 5us accuracy, given that the platform supports it.
      return BigInt(Math.round(1000 * (performance.timeOrigin + performance.now()))) * 1000n;
    },

    // Host callbacks by the Wasm-default random number generator.
    wasm_random_get_bytes: (buffer, count) => {
      if (count > 0x10000) {
        return -1;
      }

      const data = new Uint8Array(count);
      crypto.getRandomValues(data);
      new Uint8Array(memory.buffer).set(data, buffer);

      return count;
    },

    // Host callbacks used by the Wasm-default console driver.

    wasm_driver_hvc_put: (buffer, count) => {
      const memory_u8 = new Uint8Array(memory.buffer);

      port.postMessage({
        method: "console_write",
        message: text_decoder.decode(memory_u8.slice(buffer, buffer + count)),
      });

      return count;
    },

    wasm_driver_hvc_get: (buffer, count) => {
      // Reset lock. Using .store() for the memory barrier.
      Atomics.store(console_read_messenger, 0, -1);

      // Tell the main thread to write any input into memory, up to count bytes.
      port.postMessage({
        method: "console_read",
        buffer: buffer,
        count: count,
        console_read_messenger: console_read_messenger,
      });

      // Wait for a response from the main thread about how many bytes were actually written, could be 0.
      Atomics.wait(console_read_messenger, 0, -1);
      let console_read_count = Atomics.load(console_read_messenger, 0);
      return console_read_count;
    },

    // Wasm Linux additions: display (drivers/gpu/drm/tiny/wasmdrm.c) and input (drivers/input/misc/wasm_input.c).

    wasm_driver_display_update: (addr, width, height, pitch, format) => {
      port.postMessage({
        method: "display_update",
        addr: Number(addr),
        width: width,
        height: height,
        pitch: pitch,
        format: format,
      });
    },

    wasm_driver_input_get: (buffer, count) => {
      // Read whole events from the shared ring the page writes to (see input_event in linux.js).
      const index = new Int32Array(input_ring, 0, 2);
      const events = Math.floor((input_ring.byteLength - 8) / 12);
      const read = Atomics.load(index, 1);
      const n = Math.min((Atomics.load(index, 0) - read) | 0, Math.floor(count / 12));
      if (n <= 0) return 0;
      const ring = new Uint8Array(input_ring, 8);
      const memory_u8 = new Uint8Array(memory.buffer);
      const base = Number(buffer);
      for (let i = 0; i < n; i++) {
        const slot = ((read + i) & (events - 1)) * 12;
        memory_u8.set(ring.subarray(slot, slot + 12), base + i * 12);
      }
      Atomics.store(index, 1, (read + n) | 0);
      return n * 12;
    },
  };

  /// Callbacks from the main thread.
  const message_callbacks = {
    init: (message) => {
      variant = message.variant;
      arch_bits = variant.startsWith("wasm32_") ? 32 : 64;
      Ulong = (arch_bits == 32) ? Number : BigInt;

      if (arch_bits == 64) {
        // Quick hack that truncates parameters to 32-bit Number, then upsamples them to BigInt. Ugly but works in practice for memories <4G.
        for (const method in host_callbacks) {
          const original = host_callbacks[method];
          host_callbacks[method] = function (...args) {
            const result = original(...args.map(Number));
            if (typeof result !== "undefined") {
              return BigInt(result);
            }
          };
        }
      }

      runner_name = message.runner_name;
      memory = message.memory;
      user_memory = message.user_memory || null;  // the process's own memory, for a task of an isolated process
      user_mm = message.user_memory ? message.mm : 0;
      input_ring = message.input_ring;
      locks = message.locks;
      switch_to_last_task = message.last_task; // Only defined for tasks and CPU 0 (init task).

      if (message.user_executable) {
        // We are in a new runner that should duplicate the user executable. Happens when someone calls clone().
        if (message.user_module) {
          user_module = message.user_module;
          user_executable = Promise.resolve(user_module);
          user_executable_params = {
            data_start: message.user_executable.data_start,
            table_start: message.user_executable.table_start,
          };
        } else {
          host_callbacks.wasm_load_executable(
            message.user_executable.bin_start,
            message.user_executable.bin_end,
            message.user_executable.data_start,
            message.user_executable.table_start);
        }
      }

      let import_object = {
        env: {
          ...host_callbacks,
          memory: message.memory,
        },
      };

      // This is a global error handler that is used when calling Wasm code.
      const wasm_error = (error) => {
        log("Wasm crash: " + error.toString());
        // The top of the Wasm stack, one frame per line (function names come from the name section).
        if (error && error.stack) {
          const frames = String(error.stack).split("\n").filter((l) => /wasm-function|\.wasm/.test(l)).slice(0, 24);
          if (frames.length) log("  " + frames.map((l) => l.trim().replace(/^at /, "")).join("\n  "));
        }
        console.error(error);

        if (vmlinux_instance) {
          vmlinux_instance.exports.raise_exception();
          throw new Error("raise_exception() returned");
        } else {
          // Only log stack if vmlinux is not up already - it will dump stacks itself.
          log(error.stack);
          throw error;
        }
      };

      const vmlinux_setup = () => {
        // Instantiate a vmlinux Wasm Module. This will implicitly run __wasm_init_memory, which will effectively:
        // * Copy all passive data segments into their (static) position.
        // * Clear BSS (in its static position).
        // * Drop all passive data segments.
        // An in-memory atomic flag ensures this only happens the first time vmlinux is instantiated on the main memory.
        return WebAssembly.instantiate(message.vmlinux, import_object).then((instance) => {
          vmlinux_instance = instance;
        });
      };

      const vmlinux_run = () => {
        if (message.runner_type == "primary_cpu") {
          // Notify the main thread about init task so that it knows where it resides in memory.
          port.postMessage({
            method: "start_primary",
            init_task: vmlinux_instance.exports.init_task.value,
          });

          // Setup the boot command line. We have the luxury to be able to write to it directly. The maximum length is
          // not set here but is set by COMMAND_LINE_SIZE (defaults to 512 bytes).
          const cmdline = message.boot_cmdline + "\0";
          const cmdline_buffer = Number(vmlinux_instance.exports.boot_command_line.value);
          new Uint8Array(memory.buffer).set(text_encoder.encode(cmdline), cmdline_buffer);

          // Grow the memory to fit initrd and copy it.
          //
          // All typed arrays and views on memory.buffer become invalid by growing and need to be re-created. grow()
          // will return the old size, which becomes our base address for initrd.
          if (arch_bits == 64) {
            const initrd_start = memory.grow(BigInt(((message.initrd.byteLength + 0xFFFF) / 0x10000) | 0)) * 0x10000n;
            const initrd_end = initrd_start + BigInt(message.initrd.byteLength);
            new Uint8Array(memory.buffer).set(new Uint8Array(message.initrd), Number(initrd_start));
            new DataView(memory.buffer).setBigUint64(Number(vmlinux_instance.exports.initrd_start.value), initrd_start, true);
            new DataView(memory.buffer).setBigUint64(Number(vmlinux_instance.exports.initrd_end.value), initrd_end, true);
          } else {
            const initrd_start = memory.grow(((message.initrd.byteLength + 0xFFFF) / 0x10000) | 0) * 0x10000;
            const initrd_end = initrd_start + message.initrd.byteLength;
            new Uint8Array(memory.buffer).set(new Uint8Array(message.initrd), initrd_start);
            new DataView(memory.buffer).setUint32(vmlinux_instance.exports.initrd_start.value, initrd_start, true);
            new DataView(memory.buffer).setUint32(vmlinux_instance.exports.initrd_end.value, initrd_end, true);
          }

          // This will boot the maching on the primary CPU. Later on, it will boot secondaries...
          //
          // _start sets up the Wasm global __stack_pointer to init_stack and calls start_kernel(). Note that this will
          // grow the memory and thus all views on memory.buffer become invalid.
          vmlinux_instance.exports._start();

          // _start() will never return, unless it fails to allocate all memoy it wants to.
          throw new Error("_start did not even succeed in allocating 16 pages of RAM, aborting...");
        } else if (message.runner_type == "secondary_cpu") {
          // start_secondary() will never return. It can be killed by terminate() on this Worker.
          vmlinux_instance.exports._start_secondary(Ulong(message.idle_task));

          throw new Error("start_secondary returned");
        } else if (message.runner_type == "task") {
          // A fresh task, possibly serialized on CPU 0 before secondaries are brought up.
          should_call_clone_callback = vmlinux_instance.exports.ret_from_fork(Ulong(message.prev_task), Ulong(message.new_task));

          // Two cases exist when we reach here:
          // 1. The kthread that spawned init retuned.
          // The code will already have been loaded, just execute it.
          //
          // 2. Someone called clone.
          // We should call the clone callback on the user executable, which has already been loaded.
          //
          // Notably, we don't end up here after exec() syscalls. Instead, the user instance is reloaded directly.
          return;
        } else {
          throw new Error("Unknown runner_type: " + message.runner_type);
        }
      };

      const user_executable_setup = () => {
        const stack_pointer = vmlinux_instance.exports.get_user_stack_pointer();
        const tls_base = vmlinux_instance.exports.get_user_tls_base();

        user_executable_imports = {
          env: {
            memory: user_mem(),
            __memory_base: new WebAssembly.Global({ value: 'i' + arch_bits, mutable: false }, Ulong(user_executable_params.data_start)),
            __stack_pointer: new WebAssembly.Global({ value: 'i' + arch_bits, mutable: true }, stack_pointer),
            // (__indirect_function_table is added below, sized for the program.)
            __table_base: new WebAssembly.Global({ value: 'i' + arch_bits, mutable: false }, Ulong(user_executable_params.table_start)),
            __table_base32: new WebAssembly.Global({ value: 'i32', mutable: false }, Number(user_executable_params.table_start)),

            // To be correct, we should save AND restore these globals between the user instance and vmlinux instance:
            // __stack_pointer <-> __user_stack_pointer
            // __tls_base <-> __user_tls_base
            // The kernel interacts with them in the following ways:
            // * Diagnostics (reading them and displaying them in informational messages).
            // * ret_from_fork: writes stack and tls. We have to deal with it, but not here, as this is not a syscall!
            // * syscall exec: tls should be kept even if the process image is replaced (probably has no real use case).
            // * syscall clone: stack and tls should be transfered to the new instance, unless overridden.
            // * signal handlers: also not a syscall - vmlinux calls the host, perhaps during syscall return!
            // The kernel never modifies neither of them for the task that makes a syscall.
            //
            // To make syscalls faster (allowing them to not go through a slow JavaScript wrapper), we skip transferring
            // them back to the user instance. They always have to be transferred to vmlinux at syscall sites, as a
            // signal being handled in its return path would need to save (and restore) them on its signal stack.
            __wasm_syscall_0: vmlinux_instance.exports.wasm_syscall_0,
            __wasm_syscall_1: vmlinux_instance.exports.wasm_syscall_1,
            __wasm_syscall_2: vmlinux_instance.exports.wasm_syscall_2,
            __wasm_syscall_3: vmlinux_instance.exports.wasm_syscall_3,
            __wasm_syscall_4: vmlinux_instance.exports.wasm_syscall_4,
            __wasm_syscall_5: vmlinux_instance.exports.wasm_syscall_5,
            __wasm_syscall_6: vmlinux_instance.exports.wasm_syscall_6,

            __wasm_abort: () => {
              debugger
              throw WebAssembly.RuntimeError('abort');
            },

            // fork() without exec (docs/MMU.md): the program is built with Asyncify (WL_FORK=1), which lets the host
            // unwind its call stack into a buffer in its memory, copy the memory for the child, and rewind both. See
            // fork_driver() below and pkgtools/rt/fork.c.
            __wl_fork: (ctl) => {
              ctl = Number(ctl);
              const ex = user_executable_instance && user_executable_instance.exports;
              if (!ex || !ex.asyncify_get_state) return -38; // ENOSYS: not built for fork
              const w = user_executable_imports && new Int32Array(user_mem().buffer);
              if (ex.asyncify_get_state() === 2) {
                ex.asyncify_stop_rewind();
                return w[(ctl >> 2) + 1];
              }
              const buf = w[(ctl >> 2) + 5], size = w[(ctl >> 2) + 6];
              w[buf >> 2] = buf + 8;
              w[(buf >> 2) + 1] = buf + size;
              fork_request = { ctl, buf };
              ex.asyncify_start_unwind(buf);
              return 0;
            },
            __wl_module_info: (bytes, len, out) => module_api.info(Number(bytes), Number(len), Number(out)),
            __wl_module_load: (bytes, len, memory_base, table_base, id) => module_api.load(Number(bytes), Number(len), Number(memory_base), Number(table_base), Number(id)),
            __wl_module_lookup: (id, name, out) => module_api.lookup(Number(id) >>> 0, Number(name), Number(out)),
            __wl_module_bind: (id, name, index) => module_api.bind(Number(id), Number(name), Number(index)),
            __wl_module_sync: (log) => module_api.sync(Number(log)),
            __wl_module_init: (id) => module_api.init(Number(id)),

            // Wasm Linux addition: a synchronous call from a user program to the page (host). Used by the
            // on-device compiler bridge (hostcc). The main thread does the work and wakes us up via `flag`.
            __wl_host_call: (op, in_ptr, in_len, out_ptr, out_cap) => {
              if (op == 0x57ac) {
                // Debugging: log where this thread is (the Wasm frames of the calling program).
                const frames = String(new Error().stack).split("\n").filter((l) => /wasm-function|\.wasm/.test(l));
                log("stack (" + frames.length + " frames):\n  " + frames.slice(0, 60).map((l) => l.trim().replace(/^at /, "")).join("\n  "));
                return 0;
              }
              const start = Number(in_ptr);
              const input = user_u8().slice(start, start + Number(in_len));
              const flag = new Int32Array(new SharedArrayBuffer(8));
              port.postMessage({
                method: "host_call",
                op: op,
                input: input,
                out_ptr: Number(out_ptr),
                out_cap: Number(out_cap),
                memory: user_mem(),
                flag: flag,
              });
              Atomics.wait(flag, 0, 0);
              return Atomics.load(flag, 1);
            },
          },
        };

        // Instantiate a user Wasm Module. This will implicitly run __wasm_init_memory, which will effectively:
        // * Initialize the TLS pointer (to a data_start-relocated static area, for the first thread).
        // * Copy all passive data segments into their (data_start-relocated) position.
        // * Clear BSS (data_start-relocated).
        // * Drop all passive data segments (except the TLS region, which is saved, but unused in the musl case).
        // An atomic flag ensures this only happens for the first thread to be started (using instantiate).
        //
        // The TLS pointer will be initialized in the following way ways:
        // * kthread-returns-to-init: __user_tls_base would be 0 as it's zero-initialized on the kthreads switch_stack.
        //   (We are ignoring it.) __wasm_init_memory() would initialize it to the static area as described above.
        //
        // * exec: __user_tls_base should have been the value of the process calling exec (during the syscall). However,
        //   we would want to restore it as part of initializing the runtime, which is exactly what __wasm_init_memory()
        //   does. This also means that whatever value the task calling exec() supplied for tls is ignored.
        //
        // * clone: clone explicitly passes its tls pointer to the kernel as part of the syscall. Unless the tls pointer
        //   has been overridden with CLONE_SETTLS, it will be copied from the old task to the new one. This is mostly
        //   useful when CLONE_VFORK is used, in which case the new task can borrow the TLS until it calls exec or exit.
        let woken = user_executable.then((user_module) => {
          user_executable_imports.env.__indirect_function_table = new WebAssembly.Table({
            initial: program_table_size(user_module, Number(user_executable_params.table_start)),
            element: "anyfunc",
          });
          return WebAssembly.instantiate(user_module, user_executable_imports);
        });

        woken = woken.then((instance) => {
          // Wasm Linux: relocate the program's data once, for the program's first instance. A clone (a thread, or a
          // vfork child before exec) runs on the same, already relocated memory: relocating again would reset every
          // pointer variable the program has changed since it started.
          if (!should_call_clone_callback) {
            instance.exports.__wasm_apply_data_relocs();
          }
          if (should_call_clone_callback) {
            // A new thread has an empty function table: load again what the process has loaded (dlopen, JIT).
            const modlog = instance.exports.__wl_modlog;
            if (modlog instanceof WebAssembly.Global) {
              user_executable_instance = instance;
              module_api.sync(Number(modlog.value) + Number(user_executable_params.data_start));
            }
            // Note: __wasm_init_tls cannot be used as it would also re-initilize the _Thread_local variables' data. But
            // on a clone(), it is none of our business to do that. It's up to the libc to do that as part of pthreads.
            // Indeed, for example on a clone with CLONE_VFORK, the right thing to do may be to borrow the parent's TLS.
            // Unfortunately, LLVM does not export __tls_base directly on dynamic libraries, so we go through a wrapper.
            instance.exports.__set_tls_base(tls_base);
          }
          user_executable_instance = instance;
          return instance;
        });

        return woken;
      };

      /// Run the program's entry function. It returns only to let us fork: the call stack has been unwound into the
      /// Asyncify buffer. We make the child (a copy of the memory, started by the kernel's clone), then rewind this
      /// process so that fork() returns the child's pid.
      const fork_driver = (instance, entry) => {
        const ex = instance.exports;
        for (;;) {
          ex[entry]();
          if (!fork_request) throw new Error("Wasm function " + entry + "() returned (it should never return)!");
          const req = fork_request;
          fork_request = null;
          ex.asyncify_stop_unwind();
          const sp = user_executable_imports.env.__stack_pointer.value;
          const tls = vmlinux_instance.exports.get_user_tls_base();
          let w = new Int32Array(user_mem().buffer);
          const c = req.ctl >> 2;
          w[c] = 1;  // the child's copy of the memory says: you are the child, rewind
          w[c + 1] = 0;
          w[c + 2] = Number(sp);
          w[c + 4] = entry === "_start" ? 0 : 1;
          const pid = Number(vmlinux_instance.exports.wasm_syscall_5(
            Ulong(sp), Ulong(tls), Ulong(220), Ulong(17), Ulong(0), Ulong(0), Ulong(0), Ulong(0)));
          w = new Int32Array(user_mem().buffer);
          w[c] = 0;
          w[c + 1] = pid;  // a negative errno if the kernel refused
          ex.asyncify_start_rewind(req.buf);
        }
      };

      const user_executable_run = (instance) => {
        // A fork child: its memory says so (fork_driver wrote that before the kernel copied it).
        const ctl_global = instance.exports.__wl_fork_ctl;
        if (ctl_global instanceof WebAssembly.Global) {
          const c = (Number(ctl_global.value) + Number(user_executable_params.data_start)) >> 2;
          const w = new Int32Array(user_mem().buffer);
          if (w[c] === 1) {
            w[c] = 0;
            should_call_clone_callback = false;
            instance.exports.asyncify_start_rewind(w[c + 5]);
            return fork_driver(instance, w[c + 4] ? "__libc_clone_callback" : "_start");
          }
        }
        if (should_call_clone_callback) {
          // We have to reset this state, because if the clone callback calls exec, we have to run _start() instead!
          should_call_clone_callback = false;

          if (instance.exports.__libc_clone_callback) {
            fork_driver(instance, "__libc_clone_callback");
          } else {
            throw new Error("Wasm function __libc_clone_callback() not defined!");
          }
        } else {
          if (instance.exports._start) {
            // Ideally libc would do this instead of the usual __init_array stuff (e.g. override __libc_start_init in
            // musl). However, a reference to __wasm_call_ctors becomes a GOT import in -fPIC code, perhaps rightfully
            // so with the current implementation and use case on LLVM. Anyway, we do it here, slightly early on...
            //
            // Wasm Linux: programs built with libwlrt run their constructors from libc's startup instead (after
            // libc is set up, see pkgtools/rt/start_init.c); they say so by exporting __wl_ctors_in_libc.
            if (instance.exports.__wasm_call_ctors && !instance.exports.__wl_ctors_in_libc) {
              instance.exports.__wasm_call_ctors();
            }

            // TLS: somewhat incorrectly contains 0 instead of the TP before exec(). Since we will anyway not care about
            // its value (__wasm_apply_data_relocs() called would have overwritten it in this case) it does not matter.
            fork_driver(instance, "_start");
          } else {
            throw new Error("Wasm function _start() not defined!");
          }
        }
      };

      const user_executable_error = (error) => {
        error = take_trap(error);
        if (error instanceof Trap) {
          if (error.kind == "reload_program") {
            // Someone called exec and the currently executing code should stop. We should run the new user code already
            // loaded by wasm_load_executable().
            return user_executable_chain();
          } else if (error.kind == "panic") {
            // This has already been handled - just swallow it. This Worker will be done - but kept for later debugging.
          } else {
            throw new Error("Unexpected Wasm host Trap " + error.kind);
          }
        } else {
          wasm_error(error);
        }
      };

      const user_executable_chain = () => {
        // user_executable_error() may deal with an exec() trap and recursively call run_chain() again.
        return user_executable_setup().then(user_executable_run).catch(user_executable_error);
      };

      // All tasks start in the kernel, some return to userland, where they should never return. If they return, we
      // handle this as an error and wait. Our life ends when the kernel kills us by terminating the whole Worker. Oh,
      // and exex() can trap us, in which case we have to circle back to loading new user code and executing it agian.
      vmlinux_setup().then(vmlinux_run).catch(wasm_error).then(user_executable_chain);
    },
  };

  self.onmessage = (message_event) => {
    const data = message_event.data;
    message_callbacks[data.method](data);
  };

  self.onmessageerror = (error) => {
    throw error;
  };

  // A failure while a CPU starts (e.g. instantiating vmlinux) is a rejected promise, which never reaches the main
  // thread's worker.onerror: report it, so it shows up in the terminal.
  self.addEventListener("unhandledrejection", (event) => {
    const reason = event.reason;
    self.postMessage({ method: "log", message: "Worker " + self.name + ": " + ((reason && reason.stack) || reason) });
  });
})(console);
