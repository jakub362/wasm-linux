// GTK test: boots Wasm Linux in headless Chrome, runs gtktest (GTK 3) under tinywl, clicks its button, types into
// its text field, and checks what the program reports (docs/GTK.md).
//   node test/gtk-test.mjs [url] [chrome-path] [screenshot-prefix]
import puppeteer from "puppeteer-core";

const url = process.argv[2] || "http://127.0.0.1:8000/";
const chrome = process.argv[3] || "/usr/bin/google-chrome";
const shots = process.argv[4] || "";
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const browser = await puppeteer.launch({
  executablePath: chrome, headless: true, protocolTimeout: 60000,
  args: ["--no-sandbox", "--disable-dev-shm-usage", "--window-size=1400,900"],
  defaultViewport: { width: 1400, height: 900 },
});
let failed = 0;
const check = (ok, what, detail) => {
  console.log(`${ok ? "PASS" : "FAIL"} ${what}${detail ? ": " + detail : ""}`);
  if (!ok) failed++;
};
let page, last = "";
try {
  page = await browser.newPage();
  page.on("pageerror", (e) => console.log("[page exception]", e.message));
  page.on("console", (m) => {
    const t = m.args().map((a) => a.remoteObject().description || a.remoteObject().value).join(" ");
    if (/Error|panic|signature/.test(t)) console.log("[console]", t.slice(0, 2500));
  });
  await page.goto(url, { waitUntil: "load" });
  const out = async () => (last = await page.evaluate(() => window.wlTest.out));
  const waitFor = async (text, since, timeout) => {
    for (const t0 = Date.now(); Date.now() - t0 < timeout; await sleep(250)) {
      const o = (await out()).slice(since);
      if (o.includes(text)) return o;
    }
    return null;
  };
  let n = 0;
  const run = async (cmd, timeout = 60000) => {
    const marker = `END${++n}`, since = (await out()).length;
    await page.evaluate((c) => window.wlTest.send(c + "\r"), `${cmd}; echo END""${n}`);
    const o = await waitFor(marker, since, timeout);
    return o ? o.slice(o.indexOf("\n") + 1, o.lastIndexOf(marker)) : null;
  };
  const log = async (re, timeout) => {
    let o = "";
    for (const t0 = Date.now(); Date.now() - t0 < timeout; await sleep(1500)) {
      o = (await run("cat /tmp/gtk.log 2>/dev/null", 20000)) || o;
      if (re.test(o)) return [true, o];
    }
    return [false, o];
  };
  const input = (dev, type, code, value) => page.evaluate((a) => window.wlTest.input(...a), [dev, type, code, value]);

  if (!(await waitFor("pkg install figlet", 0, 120000))) throw new Error("no boot: " + last.slice(-1000));
  await page.evaluate(() => window.wlTest.send("\r"));
  await sleep(1000);
  const inst = await run("pkg install tinywl gtktest", 180000);
  check(inst && inst.includes("gtktest 1.0 installed"), "pkg install tinywl gtktest");
  await page.click("#tab-screen");
  const t0 = Date.now();
  await run("startwl 'gtktest > /tmp/gtk.log 2>&1; echo exit $? >> /tmp/gtk.log' &", 10000);
  let [ok, o] = await log(/window drawn|exit \d/, 120000);
  check(/window drawn/.test(o), "the window is drawn", `${((Date.now() - t0) / 1000).toFixed(1)} s`);
  await sleep(3000);
  if (shots) await page.screenshot({ path: shots + "-window.png" });
  const d = await page.evaluate(() => window.wlTest.display);
  if (/window drawn/.test(o) && d) {
    const move = async (px, py) => {
      const x = Math.round(px * 32767 / (d.width - 1)), y = Math.round(py * 32767 / (d.height - 1));
      for (const i of [3, 2, 1, 0]) { await input(1, 3, 0, x - i * 60); await input(1, 3, 1, y); await input(1, 0, 0, 0); await sleep(120); }
    };
    const click = async () => {
      for (const v of [1, 0]) { await input(1, 1, 0x110, v); await input(1, 0, 0, 0); await sleep(250); }
    };
    const [bx, by] = (process.env.BUTTON || "209,132").split(",").map(Number);
    const [ex, ey] = (process.env.ENTRY || "209,177").split(",").map(Number);
    await move(bx, by); await click(); await sleep(1200); await click();
    [ok, o] = await log(/clicked 2/, 15000);
    check(ok, "the button gets clicks", (o.match(/clicked \d/g) || []).join(" "));
    await move(ex, ey); await click();
    for (const k of [34, 20, 37]) {   // KEY_G KEY_T KEY_K
      await input(0, 1, k, 1); await input(0, 0, 0, 0); await sleep(60); await input(0, 1, k, 0); await input(0, 0, 0, 0); await sleep(200);
    }
    [ok, o] = await log(/text: gtk/, 15000);
    check(ok, "typing reaches the text field", (o.match(/text: .*/g) || []).pop());
    await sleep(1500);
    if (shots) await page.screenshot({ path: shots + "-used.png" });
  }
  console.log("---- /tmp/gtk.log\n" + o.trim().split("\n").slice(-25).join("\n"));
} catch (e) {
  console.log(String(e).slice(0, 300) + "\n---- terminal\n" + last.slice(-1500));
  failed++;
} finally {
  await browser.close();
}
console.log(failed ? `${failed} check(s) failed` : "all GTK checks passed");
process.exit(failed ? 1 : 0);
