// KWin test: boots Wasm Linux in headless Chrome, checks Mesa's software
// OpenGL ES (gltest), starts KWin (KDE's Wayland compositor, no Plasma, OpenGL
// compositing on Mesa) with qt-demo in it and checks that KWin takes over the
// screen, that the Qt window is composited onto it, and that clicks and keys go
// through KWin's input handling to the widgets.
//   node test/kwin-test.mjs [url] [chrome-path] [screenshot-prefix]
import puppeteer from "puppeteer-core";

const url = process.argv[2] || "http://127.0.0.1:8000/";
const chrome = process.argv[3] || "/usr/bin/google-chrome";
const shots = process.argv[4] || "";
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const browser = await puppeteer.launch({
  executablePath: chrome,
  headless: true,
  protocolTimeout: 900000,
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
  const pixel = (x, y) => page.evaluate((a) => window.wlTest.pixel(...a), [x, y]);

  if (!(await waitFor("pkg install figlet", 0, 120000))) {
    console.log("BOOT FAILED:\n" + (await out()));
    process.exit(1);
  }
  await page.evaluate(() => window.wlTest.send("\r"));
  await sleep(1000);

  // Mesa: EGL on GBM, OpenGL ES in software (softpipe), a triangle drawn and read back.
  let o = await run("pkg install gltest > /dev/null && gltest", 300000);
  check(o && /GL_RENDERER softpipe/.test(o) && /triangle OK/.test(o), "OpenGL ES works (Mesa softpipe, gltest)",
    o && ((o.match(/GL_VERSION [^\n]*/) || [""])[0] + " " + (o.match(/[\d.]+ Mpixel\/s/) || [""])[0]).trim());

  o = await run("pkg install kwin qt-demo", 600000);
  check(o && o.includes("qt-demo 1.0 installed") && /kwin [\d.]+ installed/.test(o) && o.includes("dbus"),
    "pkg install kwin qt-demo (pulls in dbus, fonts...)", o && o.trim().split("\n").slice(-3).join(" | "));
  // Put new windows in the top left corner, so the test knows where the button is.
  await run("mkdir -p ~/.config && printf '[Windows]\\nPlacement=ZeroCornered\\n' > ~/.config/kwinrc", 10000);

  const consoleDisplay = await page.evaluate(() => window.wlTest.display);
  await page.click("#tab-screen");
  const t0 = Date.now();
  await run("startkwin 'qt-demo > /tmp/qt.log 2>&1' > /tmp/startkwin.log 2>&1 &", 10000);

  let started = null;
  while (Date.now() - t0 < 180000) {
    const d = await page.evaluate(() => window.wlTest.display);
    if (d && consoleDisplay && d.addr !== consoleDisplay.addr) { started = d; break; }
    await sleep(500);
  }
  check(!!started, "KWin is on screen", started ? `${started.width}x${started.height}` : "no new scanout buffer");

  let log = null;
  while (Date.now() - t0 < 900000) {
    log = await run("cat /tmp/qt.log 2>/dev/null", 20000);
    if (log && log.includes("button center")) break;
    await sleep(3000);
  }
  const secs = ((Date.now() - t0) / 1000).toFixed(1);
  check(log && /platform wayland/.test(log), "Qt starts on its Wayland platform plugin", log && (log.match(/Qt [\d.]+, platform \S+/) || [""])[0]);
  const fonts = log && log.match(/(\d+) font families: ([^\n]*)/);
  check(fonts && Number(fonts[1]) > 0 && /DejaVu Sans/.test(fonts[2]), "Qt finds the DejaVu fonts", fonts ? fonts[0].trim() : "");
  const shown = log && log.match(/window shown (\d+)x(\d+), frame margins (\d+),(\d+), button center (\d+),(\d+)/);
  check(!!shown, "the window is shown", shown ? `${shown[0]} (${secs} s after startkwin)` : "");
  check(log && /frame \d+ painted/.test(log), "the animated widget paints frames");

  // Qt draws a blue gradient and a yellow ball; look for them on the screen.
  let sky = 0, ball = 0;
  if (started) {
    await sleep(2000);
    // KWin makes the window bigger than tinywl does: sample the whole screen (in the page, one call).
    [sky, ball] = await page.evaluate((w, h) => {
      let sky = 0, ball = 0;
      for (let y = 0; y < h; y += 8) {
        for (let x = 0; x < w; x += 8) {
          const p = window.wlTest.pixel(x, y);
          const r = p >> 16, g = (p >> 8) & 255, b = p & 255;
          if (r < 0x40 && g >= 0x30 && g <= 0x80 && b >= 0x68) sky++;
          if (r > 0xe0 && g > 0xa0 && g < 0xe0 && b < 0x40) ball++;
        }
      }
      return [sky, ball];
    }, started.width, started.height);
  }
  check(sky > 100, "Qt's drawing is on the screen (gradient)", `${sky} sampled pixels`);
  check(ball > 0, "the yellow ball is on the screen", `${ball} sampled pixels`);
  if (shots) await page.screenshot({ path: shots + "-window.png" });

  // Type into the text field (it has the focus), then click the button.
  if (started && shown) {
    for (const key of [35, 18, 38, 38, 24]) { // h e l l o
      await input(0, 1, key, 1); await input(0, 0, 0, 0); await sleep(80);
      await input(0, 1, key, 0); await input(0, 0, 0, 0); await sleep(150);
    }
    await sleep(3000);
    if (shots) await page.screenshot({ path: shots + "-typed.png" });
    const at = (px, py) => [Math.round(px * 32767 / (started.width - 1)), Math.round(py * 32767 / (started.height - 1))];
    // qt-demo reports the button again when KWin resizes the window: use the last report.
    const reports = [...((await run("cat /tmp/qt.log", 20000)) || "").matchAll(/window shown \d+x\d+, frame margins \d+,\d+, button center (\d+),(\d+)/g)];
    const last = reports.length ? reports[reports.length - 1] : [null, shown[5], shown[6]];
    // KWin draws the Breeze title bar above the client area (36 px at scale 1), and Qt, a Wayland client,
    // reports the button relative to its own surface (frame margins 0,0): add the title bar to get screen coordinates.
    const TITLE_BAR = 36;
    const [x, y] = at(Number(last[1]), Number(last[2]) + TITLE_BAR);
    for (let i = 0; i < 5; i++) {
      await input(1, 3, 0, x - 20 + i * 5); await input(1, 3, 1, y); await input(1, 0, 0, 0);
      await sleep(200);
    }
    await sleep(1000);
    await input(1, 1, 0x110, 1); await input(1, 0, 0, 0);
    await sleep(300);
    await input(1, 1, 0x110, 0); await input(1, 0, 0, 0);
    await sleep(4000);
    if (shots) await page.screenshot({ path: shots + "-click.png" });
  }
  log = await run("cat /tmp/qt.log", 20000);
  check(log && /mouse press on QPushButton/.test(log), "the click reaches the QPushButton", log && (log.match(/mouse press on \S+ at \S+/) || [""])[0]);
  check(log && /button clicked 1/.test(log), "the button's clicked() signal fires");
  check(log && /key press \d+ text 'h'/.test(log), "key presses reach Qt (xkbcommon keymap)");
  check(log && /text is now '[^']*hello'/.test(log), "typing goes into the QLineEdit", log && (log.match(/text is now '[^']*'(?![\s\S]*text is now)/) || [""])[0]);
  console.log("---- /tmp/qt.log\n" + (log || "").trim().split("\n").filter((l) => !/frame \d+ painted/.test(l)).slice(0, 30).join("\n"));
  const kl = await run("cat /tmp/startkwin.log; tail -25 /tmp/kwin.log", 20000);
  console.log("---- startkwin + /tmp/kwin.log (tail)\n" + (kl || "").trim());
} finally {
  await browser.close();
}
console.log(failed ? `${failed} check(s) failed` : "all KWin checks passed");
process.exit(failed ? 1 : 0);
