// Firefox on Wasm Linux: everything in one process, drawing in software.
pref("browser.tabs.remote.autostart", false);
pref("fission.autostart", false);
pref("dom.ipc.forkserver.enable", false);
pref("extensions.webextensions.remote", false);
pref("network.process.enabled", false);
pref("media.rdd-process.enabled", false);
pref("media.utility-process.enabled", false);
pref("media.gmp-manager.updateEnabled", false);
pref("layers.gpu-process.enabled", false);
pref("gfx.webrender.software", true);
pref("gfx.canvas.accelerated", false);
pref("webgl.disabled", true);
pref("widget.dmabuf.enabled", false);
// No crash recovery, telemetry, updates and first-run pages: each costs start-up time.
pref("browser.shell.checkDefaultBrowser", false);
pref("browser.aboutwelcome.enabled", false);
pref("browser.startup.homepage_override.mstone", "ignore");
pref("datareporting.policy.dataSubmissionEnabled", false);
pref("datareporting.healthreport.uploadEnabled", false);
pref("toolkit.telemetry.enabled", false);
pref("app.normandy.enabled", false);
pref("extensions.getAddons.cache.enabled", false);
pref("extensions.systemAddon.update.enabled", false);
pref("browser.safebrowsing.malware.enabled", false);
pref("browser.safebrowsing.phishing.enabled", false);
