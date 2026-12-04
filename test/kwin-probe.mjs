// KWin debugging: boot, install, start KWin (optionally with a program) and print logs.
//   node test/kwin-probe.mjs [url] [program] [seconds]
import puppeteer from "puppeteer-core";
const url = process.argv[2] || "http://127.0.0.1:8000/";
const prog = process.argv[3] || "true";
const secs = Number(process.argv[4] || 90);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const browser = await puppeteer.launch({ executablePath: process.env.CHROME || "/usr/bin/google-chrome", headless: true,
  args: ["--no-sandbox", "--disable-dev-shm-usage"] });
const page = await browser.newPage();
page.on("error", (e) => console.log("[page crashed]", e.message));
page.on("pageerror", (e) => console.log("[page exception]", e.message));
page.on("console", (m) => { const t = m.text(); if (/crash|Wasm|error|abort/i.test(t)) console.log("[console]", t.slice(0, 300)); });
await page.goto(url, { waitUntil: "load" });
const out = () => page.evaluate(() => window.wlTest.out);
let t0 = Date.now();
while (!(await out()).includes("pkg install figlet") && Date.now() - t0 < 120000) await sleep(250);
await page.evaluate(() => window.wlTest.send("\r"));
await sleep(1000);
let n = 0;
const run = async (cmd, timeout = 60000) => {
  const m = `END${++n}`; const since = (await out()).length;
  await page.evaluate((c) => window.wlTest.send(c + "\r"), `${cmd}; echo END""${n}`);
  const t = Date.now();
  while (Date.now() - t < timeout) { const o = (await out()).slice(since); if (o.includes(m + "\r")) return o.replace(/\x1b\[[0-9;?]*[a-zA-Z]/g, ""); await sleep(250); }
  return "(timeout) " + (await out()).slice(since);
};
console.log((await run("pkg install kwin qt-demo > /tmp/i.log 2>&1; tail -1 /tmp/i.log", 600000)).trim());
const d0 = await page.evaluate(() => window.wlTest.display);
await page.click("#tab-screen");
t0 = Date.now();
// VM_ENV="NAME=value ..." sets environment variables for startkwin (and so KWin).
await run(`${process.env.VM_ENV ? "env " + process.env.VM_ENV + " " : ""}startkwin '${prog}' > /tmp/sk.log 2>&1 &`, 10000);
let shown = null;
while (Date.now() - t0 < secs * 1000) {
  const d = await page.evaluate(() => window.wlTest.display).catch(() => null);
  if (d && d0 && d.addr !== d0.addr && !shown) { shown = d; console.log(`screen changed after ${((Date.now() - t0) / 1000).toFixed(1)} s: ${d.width}x${d.height}`); }
  await sleep(1000);
}
console.log((await run("cat /tmp/sk.log; tail -" + (process.env.KWIN_TAIL || 30) + " /tmp/kwin.log; echo ---qt; tail -15 /tmp/qt.log 2>/dev/null; ps | grep -E 'kwin|qt-demo|dbus' | grep -v grep; free", 60000)).trim());
const rlog = await page.evaluate(() => window.wlTest.log);
console.log("---- runtime log (tail)\n" + rlog.split("\n").slice(-Number(process.env.LOG_LINES || 60)).join("\n"));
if (process.env.SHOT) await page.screenshot({ path: process.env.SHOT });
await browser.close();
