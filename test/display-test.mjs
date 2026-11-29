// Display + input test: boots Wasm Linux in headless Chrome and checks the DRM/KMS
// display (/dev/dri/card0, painted on the page canvas) and evdev input.
//   node test/display-test.mjs [url] [chrome-path] [screenshot-prefix]
import puppeteer from "puppeteer-core";

const url = process.argv[2] || "http://127.0.0.1:8000/";
const chrome = process.argv[3] || "/usr/bin/google-chrome";
const shots = process.argv[4] || "";
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const browser = await puppeteer.launch({
  executablePath: chrome,
  headless: true,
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
  page.on("dialog", (d) => { console.log("[dialog]", d.message()); d.dismiss(); });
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
  // Runs a command; resolves with its output once `marker` shows up. Commands split their marker with ""
  // (echo END""1) so the echoed command line itself doesn't match.
  const run = async (cmd, marker, timeout = 30000) => {
    const since = (await out()).length;
    await page.evaluate((c) => window.wlTest.send(c + "\r"), cmd);
    const o = await waitFor(marker, since, timeout);
    return o;
  };
  const input = (dev, type, code, value) =>
    page.evaluate((a) => window.wlTest.input(...a), [dev, type, code, value]);

  const t0 = Date.now();
  if (!(await waitFor("pkg install figlet", 0, 120000))) {
    console.log("BOOT FAILED:\n" + (await out()));
    process.exit(1);
  }
  console.log(`booted in ${((Date.now() - t0) / 1000).toFixed(1)} s`);
  await page.evaluate(() => window.wlTest.send("\r"));
  await sleep(1000);

  let o = await run("dmesg | grep -iE 'drm|wasm|input|fb0|console \\[' ; echo END\"\"1", "END1");
  console.log(o.split("\n").filter((l) => !l.includes("echo END1")).join("\n").trim());
  o = await run("for f in /dev/dri/card0 /dev/input/event0 /dev/input/event1 /dev/fb0; do test -c $f && echo \"node:$f\"; done; echo END\"\"2", "END2");
  for (const f of ["/dev/dri/card0", "/dev/input/event0", "/dev/input/event1", "/dev/fb0"]) {
    check(o.includes("node:" + f), f + " is a character device");
  }

  const bootDisplay = await page.evaluate(() => window.wlTest.display);
  check(!!bootDisplay, "console framebuffer is on screen", JSON.stringify(bootDisplay));

  await page.click("#tab-screen");
  await sleep(500);
  if (shots) await page.screenshot({ path: shots + "-console.png" });

  o = await run("pkg install drmdemo", "drmdemo 1.0 installed", 60000);
  check(!!o, "pkg install drmdemo");

  // drmdemo takes over the screen; move the pointer and press the button while it runs.
  const since = (await out()).length;
  await page.evaluate(() => window.wlTest.send("drmdemo 6\r"));
  const started = await waitFor("buffer", since, 30000);
  check(!!started, "drmdemo started", started && started.split("\n").find((l) => l.includes("driver")));
  await sleep(1500);
  const demoDisplay = await page.evaluate(() => window.wlTest.display);
  check(demoDisplay && bootDisplay && demoDisplay.addr !== bootDisplay.addr, "drmdemo's buffer is on screen",
    JSON.stringify(demoDisplay));
  // Pointer to (25%, 25%) and press: the square under it turns red.
  // The first input after boot can be slow (the browser is still compiling the kernel's input paths).
  if (demoDisplay) {
    const px = Math.round((demoDisplay.width - 1) * 8191 / 32767);
    const py = Math.round((demoDisplay.height - 1) * 8191 / 32767);
    const t1 = Date.now();
    await input(1, 3, 0, 8191); await input(1, 3, 1, 8191); await input(1, 1, 0x110, 1); await input(1, 0, 0, 0);
    let p = -1;
    while (Date.now() - t1 < 5000) {
      p = await page.evaluate((x, y) => window.wlTest.pixel(x, y), px, py);
      if (p === 0xff3030) break;
      await sleep(10);
    }
    check(p === 0xff3030, "pointer moved the square and the click turned it red",
      p === 0xff3030 ? `${Date.now() - t1} ms from click to screen` : "pixel " + p.toString(16));
  }
  if (shots) await page.screenshot({ path: shots + "-drmdemo.png" });
  await input(1, 1, 0x110, 0); await input(1, 0, 0, 0);
  const done = await waitFor("fps", since, 30000);
  check(!!done, "drmdemo finished", done && done.split("\n").find((l) => l.includes("fps")));
  await sleep(1000);
  const after = await page.evaluate(() => window.wlTest.display);
  check(after && bootDisplay && after.addr === bootDisplay.addr, "console is back on screen after drmdemo exits");

  // Raw evdev events, typed on the "canvas" (keyboard: device 0, pointer: device 1).
  const since2 = (await out()).length;
  await page.evaluate(() => window.wlTest.send("evdump 4\r"));
  await waitFor("Linux/Wasm pointer", since2, 20000);
  await sleep(1000);
  await input(0, 1, 30, 1); await input(0, 0, 0, 0); await input(0, 1, 30, 0); await input(0, 0, 0, 0); // KEY_A
  await input(1, 3, 0, 16383); await input(1, 0, 0, 0);
  const ev = await waitFor("evdump:", since2, 30000);
  check(ev && ev.includes("type=1 code=30 value=1"), "key press reaches /dev/input (KEY_A)");
  check(ev && ev.includes("type=3 code=0 value=16383"), "pointer motion reaches /dev/input (ABS_X)");
  if (ev) console.log(ev.split("\n").filter((l) => /event:|evdump:|\/dev\/input/.test(l)).join("\n"));
} finally {
  await browser.close();
}
console.log(failed ? `${failed} check(s) failed` : "all display/input checks passed");
process.exit(failed ? 1 : 0);
