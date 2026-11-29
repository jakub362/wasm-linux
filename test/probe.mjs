// Boot and run arbitrary shell commands, printing the output of each.
//   node test/probe.mjs <url> "cmd1" "cmd2" ...
import puppeteer from "puppeteer-core";

const [url, ...cmds] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const browser = await puppeteer.launch({
  executablePath: process.env.CHROME || "/usr/bin/google-chrome",
  headless: true,
  args: ["--no-sandbox", "--disable-dev-shm-usage"],
});
try {
  const page = await browser.newPage();
  page.on("pageerror", (e) => console.log("[page exception]", e.message));
  await page.goto(url, { waitUntil: "load" });
  const out = () => page.evaluate(() => window.wlTest.out);
  const t0 = Date.now();
  while (!(await out()).includes("pkg doctor") && Date.now() - t0 < 120000) await sleep(250);
  await page.evaluate(() => window.wlTest.send("\r"));
  await sleep(1500);
  for (const cmd of cmds) {
    const since = (await out()).length;
    await page.evaluate((c) => window.wlTest.send(c + "; echo __D\"\"ONE__ $?\r"), cmd);
    // Wait for the end marker (the quotes keep the echoed command line from matching).
    const t1 = Date.now();
    while (!(await out()).slice(since).includes("__DONE__") && Date.now() - t1 < (Number(process.env.STEP_MS) || 60000)) {
      await sleep(250);
    }
    const shown = (await out()).slice(since).replace(/\x1b\[[0-9;?]*[a-zA-Z]/g, "");
    console.log(`----- ${cmd}\n${shown.trim()}`);
  }
  if (process.env.PROBE_LOG) {
    const re = new RegExp(process.env.PROBE_LOG);
    const log = await page.evaluate(() => window.wlTest.log);
    console.log("----- runtime log (" + process.env.PROBE_LOG + ")\n" + log.split("\n").filter((l) => re.test(l) || /^  /.test(l)).slice(-(Number(process.env.PROBE_LOG_MAX) || 400)).join("\n"));
  }
} finally {
  await browser.close();
}
