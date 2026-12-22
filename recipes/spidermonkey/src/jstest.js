// A quick check of SpiderMonkey on Wasm Linux: js /usr/share/js/jstest.js
let fails = 0;
function check(name, ok) { print(ok ? "ok  " : "FAIL", name); if (!ok) fails++; }
check("closures, map", [1, 2, 3].map(x => x * x).join() === "1,4,9");
check("BigInt", 2n ** 100n === 1267650600228229401496703205376n);
check("JSON, Unicode", JSON.parse(JSON.stringify({ a: "zażółć" })).a === "zażółć");
check("regular expressions", "a1b22".replace(/(\d+)/g, "<$1>") === "a<1>b<22>");
let done = false;
(async () => { await null; done = true; })();
drainJobQueue();
check("async functions", done);
function* gen() { yield* [1, 2]; }
check("generators, spread", [...gen()].length === 2);
let caught = "";
try { (function r() { r(); })(); } catch (e) { caught = e.message; }
check("endless recursion is caught", caught === "too much recursion");
let keep = [];
for (let i = 0; i < 300000; i++) { let o = { i, s: "x" + i }; if (i % 1000 === 0) keep.push(o); }
gc();
check("garbage collection", keep.length === 300 && keep[299].s === "x299000");
check("Intl", new Intl.NumberFormat("pl-PL", { style: "currency", currency: "PLN" }).format(1234.5).replace(/\s/g, " ") === "1234,50 zł");
let buf = new Float64Array(4);
buf[1] = Math.PI;
check("typed arrays", new Uint8Array(buf.buffer)[15] === 0x40);
function fib(n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
let t = Date.now();
check("fib(24)", fib(24) === 46368);
print("fib(24):", Date.now() - t, "ms");
print(fails ? fails + " failed" : "jstest: all ok");
quit(fails ? 1 : 0);
