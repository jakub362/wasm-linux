// Wayland test: boots Wasm Linux in headless Chrome, starts the tinywl compositor
// with the wl-demo client, and checks that the window is on screen and gets
// pointer and keyboard input.
//   node test/wayland-test.mjs [url] [chrome-path] [screenshot-prefix]
import puppeteer from "puppeteer-core";

const url = process.argv[2] || "http://127.0.0.1:8000/";
const chrome = process.argv[3] || "/usr/bin/google-chrome";
const shots = process.argv[4] || "";
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const browser = await puppeteer.launch({
  executablePath: chrome,
  headless: true,
  protocolTimeout: 600000,
  args: ["--no-sandbox", "--disable-dev-shm-usage", "--window-size=1400,900"],
  defaultViewport: { width: 1400, height: 900 },
});
let failed = 0;
const check = (ok, what, detail) => {
  console.log(`${ok ? "PASS" : "FAIL"} ${what}${detail ? ": " + detail : ""}`);
  if (!ok) failed++;
};
try {
  const page = await browser.newPage();
  let navigated = 0;
  page.on("dialog", (d) => { console.log("[dialog]", d.message().slice(0, 400)); d.dismiss(); });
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
  // Commands split their end marker with "" so the echoed command line doesn't match it.
  let n = 0;
  const run = async (cmd, timeout = 60000) => {
    const marker = `END${++n}`;
    const since = (await out()).length;
    await page.evaluate((c) => window.wlTest.send(c + "\r"), `${cmd}; echo END""${n}`);
    const o = await waitFor(marker + "\r", since, timeout) || await waitFor(marker, since, 1000);
    return o ? o.slice(o.indexOf("\n") + 1, o.lastIndexOf(marker)) : null;
  };
  const input = (dev, type, code, value) =>
    page.evaluate((a) => window.wlTest.input(...a), [dev, type, code, value]);

  if (!(await waitFor("pkg install figlet", 0, 120000))) {
    console.log("BOOT FAILED:\n" + (await out()));
    process.exit(1);
  }
  await page.evaluate(() => window.wlTest.send("\r"));
  await sleep(1000);

  let o = await run("pkg install tinywl wl-demo", 120000);
  check(o && o.includes("tinywl 0.20.2 installed") && o.includes("wl-demo 1.0 installed"), "pkg install tinywl wl-demo",
    o && o.trim().split("\n").slice(-3).join(" | "));

  const consoleDisplay = await page.evaluate(() => window.wlTest.display);
  await page.click("#tab-screen");
  const t0 = Date.now();
  await run("startwl 'wl-demo > /tmp/demo.log 2>&1' &", 10000);

  // The compositor takes over the screen (a new scanout buffer) and the window appears.
  let started = null;
  while (Date.now() - t0 < 180000) {
    const d = await page.evaluate(() => window.wlTest.display);
    if (d && consoleDisplay && d.addr !== consoleDisplay.addr) { started = d; break; }
    await sleep(500);
  }
  check(!!started, "tinywl is on screen", started ? `${started.width}x${started.height} after ${((Date.now() - t0) / 1000).toFixed(1)} s` : "no new scanout buffer");

  let demo = null;
  while (Date.now() - t0 < 240000) {
    demo = await run("cat /tmp/demo.log 2>/dev/null", 20000);
    if (demo && demo.includes("wl-demo: frame")) break;
    await sleep(2000);
  }
  check(demo && demo.includes("wl-demo: window is"), "wl-demo opened a window", demo && (demo.match(/window is \S+/) || [""])[0]);
  check(demo && demo.includes("wl-demo: frame"), "wl-demo gets frame callbacks (it's being drawn)");
  if (shots) await page.screenshot({ path: shots + "-window.png" });

  // The window is at the top left; move the pointer into it, click, type.
  if (started) {
    const at = (px, py) => [Math.round(px * 32767 / (started.width - 1)), Math.round(py * 32767 / (started.height - 1))];
    const [x, y] = at(320, 220);
    for (let i = 0; i < 5; i++) {
      await input(1, 3, 0, x - 40 + i * 10); await input(1, 3, 1, y); await input(1, 0, 0, 0);
      await sleep(150);
    }
    await sleep(1000);
    await input(1, 1, 0x110, 1); await input(1, 0, 0, 0);
    await sleep(1500);
    if (shots) await page.screenshot({ path: shots + "-click.png" });
    await input(1, 1, 0x110, 0); await input(1, 0, 0, 0);
    await sleep(500);
    await input(0, 1, 30, 1); await input(0, 0, 0, 0); await sleep(100); await input(0, 1, 30, 0); await input(0, 0, 0, 0);
    await sleep(3000);
  }
  demo = await run("cat /tmp/demo.log", 20000);
  check(demo && /pointer entered at/.test(demo), "pointer reaches the window", demo && (demo.match(/pointer entered at \S+/) || [""])[0]);
  check(demo && /button 272 pressed/.test(demo), "click reaches the window", demo && (demo.match(/button 272 pressed at \S+/) || [""])[0]);
  check(demo && /key 30 pressed/.test(demo), "key press reaches the window (KEY_A)");
  console.log("---- /tmp/demo.log\n" + (demo || "").trim().split("\n").slice(0, 25).join("\n"));
  const log = await run("grep -viE 'debug' /tmp/tinywl.log | tail -25", 20000);
  console.log("---- /tmp/tinywl.log (tail)\n" + (log || "").trim());
} finally {
  await browser.close();
}
console.log(failed ? `${failed} check(s) failed` : "all Wayland checks passed");
process.exit(failed ? 1 : 0);
