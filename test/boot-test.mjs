// Boots Wasm Linux in headless Chrome and runs commands in its shell.
//   node test/boot-test.mjs [url] [chrome-path]
// Needs: npm install puppeteer-core (in test/), a server on the url (./build.sh serve).
import puppeteer from "puppeteer-core";

const url = process.argv[2] || "http://127.0.0.1:8000/";
const chrome = process.argv[3] || "/usr/bin/google-chrome";
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const steps = [
  // [command, text that must appear in the output, timeout ms]
  ["uname -a", "Linux", 20000],
  ["pkg doctor", "x86-64:", 20000],
  ["pkg list", "figlet", 20000],
  ["pkg install hello figlet 2048 sqlite hello-x86", "hello-x86 1.2 installed", 60000],
  ["hello Wasm", "native WebAssembly program", 30000],
  ["figlet Hello", "|", 30000],
  ["pkg mode /usr/bin/figlet", "native Wasm", 20000],
  ["pkg mode /usr/bin/hello-x86", "x86-64 Linux binary", 20000],
  ["pkg doctor", "x86 mode:  ready", 20000],
  ["hello-x86", "Hello from an x86-64 program", 120000],
  ["echo \"create table t(x); insert into t values(42); select x*2 from t;\" | sqlite3", "84", 60000],
  ["sqlite3 /root/test.db \"create table a(b); insert into a values('wl'); select b from a;\"", "wl", 60000],
  ["pkg installed", "sqlite", 20000],
  // Kernel features desktop software needs (threads, shared memory, sockets...); known gaps don't fail it.
  ["pkg install systest && systest > /tmp/systest.log 2>&1; echo systest-exit-$?", "systest-exit-0", 600000],
  ["pkg install cc", "cc 0.1 installed", 30000],
  ["printf '#include <stdio.h>\\nint main(void){puts(\"built on the device\");return 0;}\\n' > t.c && cc t.c -o t && ./t", "built on the device", 240000],
];

const browser = await puppeteer.launch({
  executablePath: chrome,
  headless: true,
  args: ["--no-sandbox", "--disable-dev-shm-usage", "--enable-features=SharedArrayBuffer"],
});
let failed = 0;
try {
  const page = await browser.newPage();
  let navigated = 0;
  page.on("console", (m) => { if (m.type() === "error") console.log("[page error]", m.text()); });
  page.on("pageerror", (e) => console.log("[page exception]", e.message));
  // A renderer crash (e.g. out of memory) shows up as "Execution context was destroyed" otherwise.
  page.on("error", (e) => console.log("[page crashed]", e.message));
  page.on("framenavigated", (f) => { if (f === page.mainFrame() && navigated++) console.log("[page navigated]", f.url()); });
  await page.goto(url, { waitUntil: "load" });

  const out = () => page.evaluate(() => window.wlTest.out);
  const waitFor = async (text, since, timeout) => {
    const t0 = Date.now();
    while (Date.now() - t0 < timeout) {
      const o = (await out()).slice(since);
      if (o.includes(text)) return o;
      await sleep(250);
    }
    return null;
  };

  const t0 = Date.now();
  const booted = await waitFor("pkg install figlet", 0, 120000);
  if (!booted) {
    console.log("BOOT FAILED. Output so far:\n" + (await out()));
    process.exit(1);
  }
  console.log(`booted in ${((Date.now() - t0) / 1000).toFixed(1)} s`);
  // BusyBox init may ask to press Enter to activate the console.
  await page.evaluate(() => window.wlTest.send("\r"));
  await sleep(1500);

  for (const [cmd, expect, timeout] of steps) {
    const since = (await out()).length;
    await page.evaluate((c) => window.wlTest.send(c + "\r"), cmd);
    const o = await waitFor(expect, since, timeout);
    await sleep(400);
    const shown = ((await out()).slice(since)).replace(/\x1b\[[0-9;?]*[a-zA-Z]/g, "");
    console.log(`\n$ ${cmd}\n${shown.trim()}`);
    if (o === null) {
      console.log(`  !! FAIL: expected "${expect}"`);
      failed++;
      // What the runtime said (crashes, panics, stalls), to tell a hang from a slow step.
      const log = await page.evaluate(() => window.wlTest.log).catch(() => "");
      console.log("  runtime log (last lines):\n    " + String(log).trim().split("\n").slice(-15).join("\n    "));
    } else console.log("  -> OK");
  }
} finally {
  await browser.close();
}
console.log(failed ? `\n${failed} step(s) failed` : "\nALL STEPS PASSED");
process.exit(failed ? 1 : 0);
