// Checks that std works on Wasm Linux (docs/RUST.md): prints one line per test, exits 1 if one fails.
use std::collections::HashMap;
use std::io::{Read, Write};
use std::sync::{mpsc, Arc, Condvar, Mutex};
use std::time::{Duration, Instant};
use std::{fs, thread};

fn main() {
    let mut fails = 0;
    let mut check = |name: &str, ok: bool| {
        println!("{} {}", if ok { "ok  " } else { "FAIL" }, name);
        fails += !ok as i32;
    };

    let args: Vec<String> = std::env::args().collect();
    check("args", args.len() == 3 && args[1] == "a" && args[2] == "b c");

    // Contended locks: this is what really reaches the futex syscall.
    let m = Arc::new(Mutex::new(0u64));
    let hs: Vec<_> = (0..4)
        .map(|_| {
            let m = m.clone();
            thread::spawn(move || (0..20000).for_each(|_| *m.lock().unwrap() += 1))
        })
        .collect();
    hs.into_iter().for_each(|h| h.join().unwrap());
    check("mutex, 4 threads", *m.lock().unwrap() == 80000);

    let pair = Arc::new((Mutex::new(false), Condvar::new()));
    let p2 = pair.clone();
    let h = thread::spawn(move || {
        thread::sleep(Duration::from_millis(100));
        *p2.0.lock().unwrap() = true;
        p2.1.notify_all();
    });
    let t = Instant::now();
    let g = pair.1.wait_while(pair.0.lock().unwrap(), |ready| !*ready).unwrap();
    check("condvar wakes", *g && t.elapsed() >= Duration::from_millis(90));
    let (_g, r) = pair.1.wait_timeout(g, Duration::from_millis(100)).unwrap();
    check("condvar timeout", r.timed_out() && t.elapsed() < Duration::from_secs(5));
    h.join().unwrap();

    let (tx, rx) = mpsc::channel();
    let h = thread::spawn(move || (0..1000u32).for_each(|i| tx.send(i).unwrap()));
    check("channel", rx.iter().sum::<u32>() == 499500);
    h.join().unwrap();

    let map: HashMap<String, usize> = (0..100).map(|i| (i.to_string(), i)).collect();
    check("hashmap (random seed)", map["42"] == 42);

    fs::create_dir_all("/tmp/rusttest/d").unwrap();
    fs::write("/tmp/rusttest/f", "0123456789").unwrap();
    let md = fs::metadata("/tmp/rusttest/f").unwrap();
    let age = md.modified().unwrap().elapsed().map(|d| d.as_secs()).unwrap_or(0);
    check("metadata", md.len() == 10 && md.is_file() && age < 60);
    let mut names: Vec<_> = fs::read_dir("/tmp/rusttest").unwrap().map(|e| e.unwrap().file_name()).collect();
    names.sort();
    check("read_dir", names == ["d", "f"]);
    check("io error", fs::read("/nope").unwrap_err().kind() == std::io::ErrorKind::NotFound);

    let l = std::os::unix::net::UnixListener::bind("/tmp/rusttest/s").unwrap();
    let h = thread::spawn(move || l.accept().unwrap().0.write_all(b"hey").unwrap());
    let mut s = String::new();
    std::os::unix::net::UnixStream::connect("/tmp/rusttest/s").unwrap().read_to_string(&mut s).unwrap();
    h.join().unwrap();
    check("unix socket", s == "hey");

    fs::remove_dir_all("/tmp/rusttest").unwrap();
    println!("rusttest: {}", if fails == 0 { "all ok".into() } else { format!("{fails} failed") });
    std::process::exit((fails != 0) as i32);
}
