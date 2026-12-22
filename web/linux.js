// SPDX-License-Identifier: GPL-2.0-only

/// Create a Linux machine and run it.
const linux = async (worker_url, variant, vmlinux, boot_cmdline, initrd, log, console_write, ram_mb) => {
  const arch_bits = variant.startsWith("wasm32_") ? 32 : 64;
  const Ulong = (arch_bits == 32) ? Number : BigInt;

  /// Dict of online CPUs.
  const cpus = {};

  /// Dict of tasks.
  const tasks = {};
  // Separate memory per process (docs/MMU.md): mm (struct mm_struct *) -> that process's WebAssembly.Memory.
  const mm_memories = new Map();
  // And their compiled programs (WebAssembly.Module).
  const mm_modules = new Map();

  /// Input buffer (from keyboard to tty).
  let input_buffer = new ArrayBuffer(0);

  /// Wasm Linux: input events (struct wasm_input_event, 12 bytes each) go through a ring buffer in shared memory.
  /// The kernel's input driver reads it directly (wasm_driver_input_get), without waiting for this thread.
  /// Header: [0] = events written (by us), [1] = events read (by the kernel). Both wrap around.
  const INPUT_RING_EVENTS = 4096;  // power of two
  const input_ring = new SharedArrayBuffer(8 + INPUT_RING_EVENTS * 12);
  const input_ring_index = new Int32Array(input_ring, 0, 2);
  const input_ring_view = new DataView(input_ring, 8);

  const text_decoder = new TextDecoder("utf-8");
  const text_encoder = new TextEncoder();

  const lock_notify = (locks, lock, count) => {
    Atomics.store(locks._memory, locks[lock], 1);
    Atomics.notify(locks._memory, locks[lock], count || 1);
  };

  const lock_wait = (locks, lock) => {
    Atomics.wait(locks._memory, locks[lock], 0);
    Atomics.store(locks._memory, locks[lock], 0);
  };

  /// Callbacks from Web Workers (each one representing one task).
  const message_callbacks = {
    start_primary: (message) => {
      // CPU 0 has init_task which sits in static storage. After booting it becomes CPU 0's idle task. The runner will
      // in this special case tell us where it is so that we can register it.
      log("Starting cpu 0 with init_task " + message.init_task)
      tasks[message.init_task] = cpus[0];
    },

    start_secondary: (message) => {
      if (message.cpu <= 0) {
        throw new Error("Trying to start secondary cpu with ID <= 0");
      }

      log("Starting cpu " + message.cpu + " (" + message.idle_task + ")");
      make_cpu(message.cpu, message.idle_task);
    },

    stop_secondary: (message) => {
      if (message.cpu <= 0) {
        // If you arrive here, you probably got panic():ed with a broken stack.
        if (!confirm("Trying to stop secondary cpu with ID 0.\n\n" +
          "You probably got panic():ed with a broken stack. Continue?\n\n" +
          " (Say ok if you know what you are doing and want to catch the panic, otherwise cancel.)")) {
          throw new Error("Trying to stop secondary cpu with ID 0");
        }
      }

      if (cpus[message.cpu]) {
        log("[Main]: Stopping CPU " + message.cpu);
        cpus[message.cpu].worker.terminate();
        delete cpus[message.cpu];
      } else {
        log("[Main]: Tried to stop CPU " + message.cpu + " but it was already stopped (broken system)!");
      }
    },

    create_and_run_task: (message) => {
      // ret_from_fork will make sure the task switch finishes. A task of an isolated process (docs/MMU.md) runs in
      // that process's memory, which the worker that exec'd it registered (register_mm) before it could clone.
      // The same goes for its compiled program (register_module).
      const user_memory = message.mm ? mm_memories.get(message.mm) : null;
      const user_module = message.mm ? mm_modules.get(message.mm) : null;
      if (message.mm && (!user_memory || !user_module)) {
        // Messages from different workers can overtake each other: wait for the registration.
        message.tries = (message.tries || 0) + 1;
        if (message.tries < 5000) {
          setTimeout(() => message_callbacks.create_and_run_task(message), 1);
          return;
        }
        log("[Main]: no memory or program registered for mm " + message.mm + " (task " + message.new_task + ")");
      }
      make_task(message.prev_task, message.new_task, message.name, message.user_executable, user_memory, message.mm,
        user_module);
    },

    // Separate memory per process (docs/MMU.md): the memories of isolated processes, by mm.
    register_mm: (message) => {
      mm_memories.set(message.mm, message.memory);
    },

    register_module: (message) => {
      if (mm_memories.has(message.mm)) mm_modules.set(message.mm, message.module);
    },

    release_mm: (message) => {
      mm_memories.delete(message.mm);
      mm_modules.delete(message.mm);
    },

    // A task reads or writes another process's memory (/proc/PID/cmdline, ptrace); it waits on message.flag.
    user_access_remote: (message) => {
      let done = 0;
      const own = mm_memories.get(message.mm);
      if (own) {
        const u = new Uint8Array(own.buffer);
        const k = new Uint8Array(memory.buffer);
        done = Math.max(0, Math.min(message.len, u.length - message.uaddr));
        if (done > 0) {
          if (message.write) u.set(k.subarray(message.kaddr, message.kaddr + done), message.uaddr);
          else k.set(u.subarray(message.uaddr, message.uaddr + done), message.kaddr);
        }
      }
      Atomics.store(message.flag, 1, done);
      Atomics.store(message.flag, 0, 1);
      Atomics.notify(message.flag, 0);
    },

    release_task: (message) => {
      kill_task(message.dead_task);
    },

    serialize_tasks: (message) => {
      // next_task was previously suspended, wake it up.

      // Tell the next task where we switched from, so that it can finish the task switch.
      tasks[message.next_task].last_task[0] = message.prev_task;

      tasks[message.prev_task].running = false;
      tasks[message.next_task].running = true;

      // Release the above write of last_task and wake up the task.
      lock_notify(tasks[message.next_task].locks, "serialize");

      // In case the task was dying, we're now done. prev_task will wait in serialize_me() but never be scheduled again.
      if (tasks[message.prev_task].kill) {
        kill_task(message.prev_task);
      }
    },

    // Wasm Linux addition: user programs calling the page (see __wl_host_call in linux-worker.js). The page sets
    // globalThis.wl_host_call(op, input, out_cap) -> Promise<{ result, data? }>; data is copied to out_ptr.
    host_call: (message, worker) => {
      const finish = (result) => {
        Atomics.store(message.flag, 1, result | 0);
        Atomics.store(message.flag, 0, 1);
        Atomics.notify(message.flag, 0);
      };
      const handler = globalThis.wl_host_call;
      if (!handler) {
        finish(-38); // ENOSYS
        return;
      }
      Promise.resolve()
        .then(() => handler(message.op, message.input, message.out_cap))
        .then((out) => {
          if (out.data && out.data.length) {
            const n = Math.min(out.data.length, message.out_cap);
            new Uint8Array((message.memory || memory).buffer).set(out.data.subarray(0, n), message.out_ptr);
          }
          finish(out.result);
        })
        .catch((error) => {
          console.error("host_call failed", error);
          finish(-5); // EIO
        });
    },

    console_read: (message, worker) => {
      const memory_u8 = new Uint8Array(memory.buffer);
      const buffer = new Uint8Array(input_buffer);

      const used = buffer.slice(0, message.count);
      memory_u8.set(used, message.buffer);

      const unused = buffer.slice(message.count);
      input_buffer = unused.buffer;

      // Tell the Worker that asked for input how many bytes (perhaps 0) were actually written.
      Atomics.store(message.console_read_messenger, 0, used.length);
      Atomics.notify(message.console_read_messenger, 0, 1);
    },

    console_write: (message) => {
      console_write(message.message);
    },

    // Wasm Linux addition: the DRM driver tells us which buffer is on screen; the page draws it
    // (globalThis.wl_display(display, memory)). Input goes through input_ring instead (see input_event below).
    display_update: (message) => {
      const display = { addr: message.addr, width: message.width, height: message.height,
                        pitch: message.pitch, format: message.format };
      if (globalThis.wl_display) globalThis.wl_display(display, memory);
    },
    log: (message) => {
      log(message.message);
    },
  };

  /// Memory shared between all CPUs.
  // Guest RAM is controlled by the Memory *maximum*, not the initial size:
  // the kernel head grows memory towards CONFIG_BOOT_MEM_PAGES (0x7f00 pages
  // = 2032 MiB with kernel patch 0007, 0x2000 = 512 MiB before it) and stops
  // at the host maximum. Initial must stay small: everything allocated when
  // _start() runs (initial + initrd grow in the worker) is reserved as the
  // kernel break, so pre-allocating the full RAM left almost none usable
  // (512 MiB initial -> panic, 256 MiB initial -> only ~253 MiB usable).
  let ram_pages = ram_mb ? Math.max(30, ram_mb * 16) : 30;
  // wasm32: memblock only handles positive addresses (< 2 GiB), so cap at
  // 0x7f00 pages even though the address space allows 0x10000. wasm64 (not
  // built yet) allows the full 8 GB setting.
  if (arch_bits == 32) ram_pages = Math.min(0x7f00, ram_pages);
  // WORKAROUND until kernel patch 0008 is built: the current head.S grow
  // loop breaks out on the first failed memory.grow, so a maximum below
  // the 0x7f00-page target boots with only the initial pages and hangs.
  // Giving the full target as maximum makes the first grow succeed; the
  // guest then always gets ~2032 MiB regardless of the RAM setting.
  // Remove this once a kernel with patch 0008 is deployed.
  let max_pages = Math.max(ram_pages, 0x7f00);
  let memory = null;
  while (!memory) {
    try {
      memory = new WebAssembly.Memory({
        initial: Ulong(30),
        maximum: Ulong(max_pages),
        shared: true,
        address: 'i' + arch_bits,
      });
    } catch (e) {
      if (max_pages <= 30) throw e;
      max_pages = Math.max(30, max_pages >> 1);
      log("RAM allocation failed, retrying with maximum " + (max_pages >> 4) + " MB (below the kernel target this may hang until patch 0008)");
    }
  }
  log("RAM: " + (ram_pages >> 4) + " MB requested, kernel will grow to ~2032 MB (workaround until kernel patch 0008)");

  /**
   * Create and run one CPU in a background thread (a Web Worker).
   *
   * This will run boot code for the CPU, and then drop to run the idle task. For CPU 0 this involves booting the entire
   * system, including bringing up secondary CPUs at the end, while for secondary CPUs, this just means some
   * book-keeping before dropping into their own idle tasks.
   */
  const make_cpu = (cpu, idle_task) => {
    const options = {
      runner_type: (cpu == 0) ? "primary_cpu" : "secondary_cpu",
      idle_task: idle_task,
    };

    if (cpu == 0) {
      options.boot_cmdline = boot_cmdline;
      options.initrd = initrd;
      initrd = null;  // allow gc
    }

    // idle_task is undefined for cpu 0, we will know it first when start_primary notifies us.
    const name = "CPU " + cpu + " [boot+idle]" + (cpu != 0 ? " (" + idle_task + ")" : "");

    const runner = make_vmlinux_runner(name, options);
    cpus[cpu] = runner;
    if (cpu != 0) {
      tasks[idle_task] = runner; // For CPU 0, start_primary does this registration for us.
    }
  };

  /**
   * Create and run one task. This task has been switch_to():ed by the scheduler for the first time.
   *
   * In the beginning, all tasks are serialized and have to cooperate to schedule eachother, but after secondary CPUs
   * are brought up, they can run concurrently (and will effectively be managed by the Wasm host OS). While we are not
   * able to suspend them from JS, the host OS will do that.
   */
  const make_task = (prev_task, new_task, name, user_executable, user_memory, mm, user_module) => {
    const options = {
      runner_type: "task",
      prev_task: prev_task,
      new_task: new_task,
      user_executable: user_executable,
      user_memory: user_memory || null,
      user_module: user_module || null,
      mm: mm || 0,
    };
    tasks[new_task] = make_vmlinux_runner(name + " (" + new_task + ")", options);
  };

  const kill_task = (dead_task) => {
    const task = tasks[dead_task];
    if (task.running) {
      // Case 1: current task is killing itself => we know that the reaped task is currently running (probably kthread).
      //
      // We need to delay killing the worker as it's still running. There is still some code for it to run, and
      // importantly, it needs to notify the next task to run on the CPU in serialize_me(). If the worker was
      // terminated before it was scheduled out, the dead task could deadlock its CPU on tasks[???].locks["serialize"].
      task.kill = true;
    } else {
      // Case 2: current task reaped another task => we know that the reaped task is not running. (kill == false).
      // Case 3: we get here from Case 1 as it eventually scheduled out, calling serialize_me(). (kill == true).
      task.worker.terminate();
      delete tasks[dead_task];
    }
  };

  /// Create a runner for vmlinux. It will run in a Web Worker and execute some specified code.
  const make_vmlinux_runner = (name, options) => {
    // Note: SharedWorker does not seem to allow WebAssembly Module or Memory instances posted.
    const worker = new Worker(worker_url, { name: name });

    let locks = {
      serialize: 0,
    };
    locks._memory = new Int32Array(new SharedArrayBuffer(Object.keys(locks).length * 4));

    // Store for last task when wasm_serialize() returns in switch_to(). Needed for each task, both normal ones and each
    // CPUs idle tasks (first called init_task (PID 0), not to be confused with init (PID 1) which is a normal task).
    const last_task = new Uint32Array(new SharedArrayBuffer(4));

    worker.onerror = (error) => {
      log("Worker error in " + name + ": " + error.message + " (" + error.filename + ":" + error.lineno + ")");
      throw error;
    };

    worker.onmessage = (message_event) => {
      const data = message_event.data;
      message_callbacks[data.method](data, worker);
    };

    worker.onmessageerror = (error) => {
      throw error;
    };

    worker.postMessage({
      ...options,
      method: "init",
      variant: variant,
      vmlinux: vmlinux,
      memory: memory,
      input_ring: input_ring,
      locks: locks,
      last_task: last_task,
      runner_name: name,
    });

    return {
      worker: worker,
      locks: locks,
      last_task: last_task,
      running: true,
      kill: false,
    };
  };

  // Create the primary cpu, it will later on callback to us and we start secondaries.
  make_cpu(0);

  return {
    input_event: (dev, type, code, value) => {
      // struct wasm_input_event { u16 dev, type, code, pad; s32 value; }
      const written = Atomics.load(input_ring_index, 0);
      if (((written - Atomics.load(input_ring_index, 1)) | 0) >= INPUT_RING_EVENTS) return false;  // full: drop
      const slot = (written & (INPUT_RING_EVENTS - 1)) * 12;
      input_ring_view.setUint16(slot, dev, true);
      input_ring_view.setUint16(slot + 2, type, true);
      input_ring_view.setUint16(slot + 4, code, true);
      input_ring_view.setUint16(slot + 6, 0, true);
      input_ring_view.setInt32(slot + 8, value, true);
      Atomics.store(input_ring_index, 0, (written + 1) | 0);
      return true;
    },

    key_input: (data) => {
      const key_buffer = text_encoder.encode(data);  // Possibly UTF-8 (up to 16 bits).

      // Append key_buffer to the end of input_buffer.
      const old_size = input_buffer.byteLength;
      input_buffer = input_buffer.transfer(old_size + key_buffer.byteLength);
      (new Uint8Array(input_buffer)).set(key_buffer, old_size);
    }
  };
};
