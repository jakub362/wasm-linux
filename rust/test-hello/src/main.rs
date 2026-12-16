#![no_main]
use std::thread;

// musl's Wasm crt1 calls __main_argc_argv(argc, argv); Rust's own `main` symbol is not what it looks for.
#[no_mangle]
pub extern "C" fn __main_argc_argv(argc: i32, argv: *const *const u8) -> i32 {
    let cargs: Vec<String> = (0..argc as usize).map(|i| unsafe { std::ffi::CStr::from_ptr(*argv.add(i) as *const _) }.to_string_lossy().into_owned()).collect();
    let h = thread::spawn(|| (1..=10u64).sum::<u64>());
    let args: Vec<String> = std::env::args().collect();
    println!("rust sizes: stat={} timespec={} sockaddr_storage={} dirent={} termios={} pthread_mutex={}", core::mem::size_of::<libc::stat>(), core::mem::size_of::<libc::timespec>(), core::mem::size_of::<libc::sockaddr_storage>(), core::mem::size_of::<libc::dirent>(), core::mem::size_of::<libc::termios>(), core::mem::size_of::<libc::pthread_mutex_t>());
    println!("hello from rust on wasm linux, sum={} args={:?} cargs={:?}", h.join().unwrap(), args, cargs);
    0
}
