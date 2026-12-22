// ff.mjs out-prefix seconds cmd... : installs firefox-native, runs cmd under tinywl, screenshots
import puppeteer from "puppeteer-core";
const [shots, secs, cmd] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const b = await puppeteer.launch({ executablePath: "/usr/bin/google-chrome", headless: true, protocolTimeout: 120000,
  args: ["--no-sandbox", "--disable-dev-shm-usage", "--window-size=1400,900"], defaultViewport: { width: 1400, height: 900 } });
const page = await b.newPage();
page.on("console", (m) => { const t = m.args().map((a) => a.remoteObject().description || a.remoteObject().value).join(" "); if (!/Starting cpu/.test(t)) console.log("[console]", t.slice(0, 4000)); });
page.on("pageerror", (e) => console.log("[page exception]", e.message));
await page.goto("http://localhost:8000/", { waitUntil: "load" });
const out = () => page.evaluate(() => window.wlTest.out);
const wait = async (t, since, ms) => { for (const t0 = Date.now(); Date.now() - t0 < ms; await sleep(250)) { const o = (await out()).slice(since); if (o.includes(t)) return o; } return null; };
let n = 0;
const run = async (c, ms = 60000) => { const s = (await out()).length, k = ++n; await page.evaluate((c) => window.wlTest.send(c + "\r"), `${c}; echo END""${k}`); const o = await wait(`END${k}`, s, ms); return o ? o.slice(o.indexOf("\n") + 1, o.lastIndexOf(`END${k}`)) : "(timeout) " + (await out()).slice(s).slice(-1500); };
try {
  if (!(await wait("pkg install figlet", 0, 120000))) throw new Error("no boot");
  await page.evaluate(() => window.wlTest.send("\r")); await sleep(1000);
  await run("pkg install tinywl firefox-native > /dev/null 2>&1", 200000);
  await run("mkdir -p /tmp/h; export HOME=/tmp/h " + (process.env.GENV || "")); await page.click("#tab-screen");
  const t0 = Date.now();
  await run(`startwl '${cmd} > /tmp/ff.log 2>&1; echo exit $? >> /tmp/ff.log' > /tmp/wl.log 2>&1 &`, 10000);
  let last = "";
  while (Date.now() - t0 < secs * 1000) {
    await sleep(5000);
    const o = await run("cat /tmp/ff.log", 60000);
    if (o !== last) console.log(`--- ${((Date.now() - t0) / 1000).toFixed(0)} s\n` + (o.startsWith(last) ? o.slice(last.length) : o).slice(-6000));
    last = o;
    if (/^exit \d/m.test(o)) break;
    if (process.env.UI && /worker|sha256/.test(o)) { await sleep(6000); break; }
  }
  if (process.env.UI) {
    await page.screenshot({ path: shots + "-page.png" });
    const d = await page.evaluate(() => window.wlTest.display);
    const input = (dev, type, code, value) => page.evaluate((a) => window.wlTest.input(...a), [dev, type, code, value]);
    const click = async (px, py) => {
      const x = Math.round(px * 32767 / (d.width - 1)), y = Math.round(py * 32767 / (d.height - 1));
      for (const i of [3, 2, 1, 0]) { await input(1, 3, 0, x - i * 60); await input(1, 3, 1, y); await input(1, 0, 0, 0); await sleep(150); }
      for (const v of [1, 0]) { await input(1, 1, 0x110, v); await input(1, 0, 0, 0); await sleep(300); }
      await sleep(3000);
    };
    for (const xy of process.env.UI.split(" ")) {
      if (/,/.test(xy)) await click(...xy.split(",").map(Number));
      else for (const k of xy.split("+").map(Number)) { await input(0, 1, k, 1); await input(0, 0, 0, 0); await sleep(80); await input(0, 1, k, 0); await input(0, 0, 0, 0); await sleep(400); }
    }
    await sleep(4000);
    console.log("--- after input\n" + (await run("cat /tmp/ff.log")).slice(-800));
  }
  await page.screenshot({ path: shots + ".png" });
  console.log("=== ps\n" + await run("ps | tail -12; free -m; tail -5 /tmp/wl.log; dmesg | tail -4"));
} catch (e) { console.log("ERR", e.message); }
await b.close();
