// Plasma debugging: boot, install plasma, seed files, start Plasma, wait, dump logs + screenshot.
//   node plasma-probe.mjs [url] [seconds]
// Env: PREP="shell cmds before startplasma", VM_ENV="NAME=value ..." (for plasmashell via startplasma),
//      MID="cmd" MID_AT=s (MID_FG=1: wait for it and print its output), CLICKS="right:x,y;left:x,y",
//      LOG_TIMEOUT=ms, STACKS=regex (call stacks of the matching Web Workers, e.g. '^(sh|plasmashell) '),
//      SHOT=path.png, AFTER="shell cmds after the wait", LOG_LINES=n
import puppeteer from "puppeteer-core";
const url = process.argv[2] || "http://127.0.0.1:8000/";
const secs = Number(process.argv[3] || 240);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const browser = await puppeteer.launch({ executablePath: process.env.CHROME || "/usr/bin/google-chrome", headless: true,
  protocolTimeout: 600000,
  args: ["--no-sandbox", "--disable-dev-shm-usage", "--enable-features=SharedArrayBuffer"] });
const page = await browser.newPage();
await page.setViewport({ width: 1400, height: 1000 });
page.on("error", (e) => console.log("[page crashed]", e.message));
page.on("pageerror", (e) => console.log("[page exception]", e.message));
page.on("console", (m) => { const t = m.text(); if (/crash|Wasm|abort/i.test(t)) console.log("[console]", t.slice(0, 300)); });
await page.goto(url, { waitUntil: "load" });
const out = () => page.evaluate(() => window.wlTest.out);
let t0 = Date.now();
while (!(await out()).includes("pkg install figlet") && Date.now() - t0 < 180000) await sleep(500);
console.log(`booted in ${((Date.now() - t0) / 1000).toFixed(1)} s`);
await page.evaluate(() => window.wlTest.send("\r"));
await sleep(1000);
let n = 0;
const run = async (cmd, timeout = 60000) => {
  const m = `END${++n}`; const since = (await out()).length;
  await page.evaluate((c) => window.wlTest.send(c + "\r"), `${cmd}; echo END""${n}`);
  const t = Date.now(); let lastp = Date.now();
  while (Date.now() - t < timeout) { const o = (await out()).slice(since); if (o.includes(m + "\r")) return o.replace(/\x1b\[[0-9;?]*[a-zA-Z]/g, "");
    if (Date.now() - lastp > 60000) { lastp = Date.now(); console.log(`[${((Date.now() - t) / 1000).toFixed(0)} s] ` + JSON.stringify(o.slice(-300))); }
    await sleep(500); }
  return "(timeout) " + (await out()).slice(since);
};
t0 = Date.now();
console.log((await run("pkg install plasma", 2400000)).trim());
console.log(`installed in ${((Date.now() - t0) / 1000).toFixed(1)} s`);
if (process.env.PREP) console.log((await run(process.env.PREP, 60000)).trim());
await page.click("#tab-screen");
t0 = Date.now();
await run(`${process.env.VM_ENV ? "env " + process.env.VM_ENV + " " : ""}startplasma > /tmp/sp.log 2>&1 &`, 10000);
const shots = (process.env.SHOTS || "").split(",").filter(Boolean).map(Number);
let si = 0;
let midDone = !process.env.MID;
while (Date.now() - t0 < secs * 1000) {
  await sleep(5000);
  const el = (Date.now() - t0) / 1000;
  // MID="cmd" MID_AT=seconds: run a shell command during the session (e.g. open a window)
  if (!midDone && el >= Number(process.env.MID_AT || 150)) { midDone = true;
    const fg = !!process.env.MID_FG;
    console.log("mid: " + (await run(process.env.MID + (fg ? "" : " &"), fg ? 120000 : 15000)).trim().slice(fg ? -20000 : -300)); }
  if (si < shots.length && el >= shots[si]) {
    await page.screenshot({ path: `./shot-${shots[si]}.png` }).catch(() => {});
    console.log(`shot at ${el.toFixed(0)} s`);
    si++;
  }
}
// STACKS=regex: pause every Web Worker whose name matches (CDP), print its call stack (wasm offsets), resume.
if (process.env.STACKS) {
  const re = new RegExp(process.env.STACKS);
  const bs = await browser.target().createCDPSession();
  const { targetInfos } = await bs.send("Target.getTargets");
  const all = targetInfos.filter((t) => t.type === "worker");
  console.log("workers: " + all.map((t) => t.title).join(","));
  for (const t of all.filter((t) => re.test(t.title))) {
    try {
      const { sessionId } = await bs.send("Target.attachToTarget", { targetId: t.targetId, flatten: true });
      const s = bs.connection().session(sessionId);
      const scripts = {};
      s.on("Debugger.scriptParsed", (e) => { scripts[e.scriptId] = { url: e.url, len: e.length }; });
      const paused = new Promise((r) => s.once("Debugger.paused", r));
      await Promise.race([s.send("Debugger.enable"), sleep(60000)]);
      await Promise.race([s.send("Debugger.pause"), sleep(30000)]);
      const ev = await Promise.race([paused, sleep(60000).then(() => null)]);
      if (!ev) { console.log(`STACK ${t.title} (no pause)`); continue; }
      console.log(`STACK ${t.title} ${ev.callFrames.length} frames`);
      for (const f of ev.callFrames) { const sc = scripts[f.location.scriptId] || {};
        console.log(`FRAME|${t.title}|${f.functionName}|${f.location.columnNumber}|${sc.url}|${sc.len}`); }
      await s.send("Debugger.resume").catch(() => {});
      await s.send("Debugger.disable").catch(() => {});
      await bs.send("Target.detachFromTarget", { sessionId }).catch(() => {});
    } catch (e) { console.log(`STACK ${t.title} error ${e.message}`); }
  }
}
await page.screenshot({ path: process.env.SHOT || "./shot.png" }).catch((e) => console.log("shot failed", e.message));
// CLICKS="right:700,500;left:33,875" -> each click, 20 s, screenshot click-<n>.png, Escape
for (const [k, c] of (process.env.CLICKS || "").split(";").filter(Boolean).entries()) {
  const [btn, xy] = c.split(":"); const [x, y] = xy.split(",").map(Number);
  await page.mouse.click(x, y, { button: btn });
  await sleep(20000);
  await page.screenshot({ path: `./click-${k}.png` }).catch(() => {});
  console.log(`click ${c} done`);
  await page.keyboard.press("Escape"); await sleep(4000);
}
await page.click("#tab-terminal").catch(() => {});
const tail = process.env.LOG_LINES || 200;
console.log((await run(`cat /tmp/sp.log; echo ---plasma; tail -${tail} /tmp/plasmashell.log; echo ---kwin; tail -20 /tmp/kwin.log; ${process.env.AFTER || "true"}; ps | grep -E 'kwin|plasma|dbus' | grep -v grep; free`, Number(process.env.LOG_TIMEOUT || 120000))).trim());
const rlog = await page.evaluate(() => window.wlTest.log);
console.log("---- runtime log (tail)\n" + rlog.split("\n").slice(-60).join("\n"));
await browser.close();
