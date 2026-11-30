// The web app's service worker: it can be installed as an app, works offline, and updates as one piece.
// Every file of a version sits in that version's cache, so an old script is never mixed with a new page.
// The CI writes VERSION and FILES when it publishes the site (tools/ci/stamp_site.py). With "dev" (served
// from this computer) the page doesn't register it.
const VERSION = "3d8b9ab";
const FILES = ["./", "css/base.css?v=3d8b9ab", "css/components.css?v=3d8b9ab", "css/layout.css?v=3d8b9ab", "css/views.css?v=3d8b9ab", "favicon.ico", "icons/apple-touch-icon.png", "icons/favicon.svg", "icons/icon-192.png", "icons/icon-512.png", "icons/logo.svg", "index.html", "js/animpreview.js?v=3d8b9ab", "js/ble.js?v=3d8b9ab", "js/catalog.js?v=3d8b9ab", "js/core.js?v=3d8b9ab", "js/create/anim-codec.js?v=3d8b9ab", "js/create/animate.js?v=3d8b9ab", "js/create/draw.js?v=3d8b9ab", "js/create/generators.js?v=3d8b9ab", "js/create/illusions.js?v=3d8b9ab", "js/create/import.js?v=3d8b9ab", "js/create/picfx.js?v=3d8b9ab", "js/create/picture.js?v=3d8b9ab", "js/create/pixelcanvas.js?v=3d8b9ab", "js/create/scenes3d.js?v=3d8b9ab", "js/debug.js?v=3d8b9ab", "js/device.js?v=3d8b9ab", "js/dialog.js?v=3d8b9ab", "js/firmware.js?v=3d8b9ab", "js/font5x7.js?v=3d8b9ab", "js/idb.js?v=3d8b9ab", "js/jl/e1.js?v=3d8b9ab", "js/jlota.js?v=3d8b9ab", "js/jlufw.js?v=3d8b9ab", "js/led.js?v=3d8b9ab", "js/library.js?v=3d8b9ab", "js/log.js?v=3d8b9ab", "js/main.js?v=3d8b9ab", "js/mirror.js?v=3d8b9ab", "js/nav.js?v=3d8b9ab", "js/play.js?v=3d8b9ab", "js/protocol.js?v=3d8b9ab", "js/pullota.js?v=3d8b9ab", "js/pwa.js?v=3d8b9ab", "js/readback.js?v=3d8b9ab", "js/size.js?v=3d8b9ab", "js/toast.js?v=3d8b9ab", "js/views/device.js?v=3d8b9ab", "js/views/storage.js?v=3d8b9ab", "js/views/text.js?v=3d8b9ab", "js/views/textpreview.js?v=3d8b9ab", "js/virtual.js?v=3d8b9ab", "manifest.webmanifest", "package.json", "panel-192x32.wasm", "panel-32x16.wasm", "panel-48x24.wasm", "panel-64x32.wasm", "panel-96x16.wasm", "panel.wasm?v=3d8b9ab", "previews/clocks.json"];
const CACHE = `oipc-${VERSION}`;
// the effect and clock previews (2 MB of GIFs) aren't in FILES: they're kept across versions in their own
// cache, each one stored when the page first shows it and refreshed in the background after that
const PREVIEWS = "oipc-previews";

self.addEventListener("install", (e) => {
  // straight from the server, not from the browser's HTTP cache (which may hold the last version)
  e.waitUntil(caches.open(CACHE).then((c) => c.addAll(FILES.map((f) => new Request(f, { cache: "reload" })))));
});

self.addEventListener("activate", (e) => {
  e.waitUntil(caches.keys()
    .then((keys) => Promise.all(keys.filter((k) => k.startsWith("oipc-") && k !== CACHE && k !== PREVIEWS).map((k) => caches.delete(k))))
    .then(() => self.clients.claim()));
});

// the page's "Reload" on the update notice: this version takes over
self.addEventListener("message", (e) => { if (e.data === "skip-waiting") self.skipWaiting(); });

self.addEventListener("fetch", (e) => {
  const req = e.request;
  if (req.method !== "GET") return;
  const url = new URL(req.url);
  if (url.origin !== location.origin) return;                       // fonts: the network
  if (url.pathname.includes("/firmware/")) return;                  // releases: always fresh
  if (req.mode === "navigate") {                                    // the page itself, any #view
    e.respondWith(caches.match("./", { cacheName: CACHE }).then((r) => r || fetch(req)));
    return;
  }
  if (/\/previews\/[^/]+\.(gif|png)$/.test(url.pathname)) {         // stored copy now, a fresh one for next time
    const net = caches.open(PREVIEWS).then((c) => fetch(req).then((r) => { if (r.ok) c.put(req, r.clone()); return r; }));
    e.respondWith(caches.match(req, { cacheName: PREVIEWS }).then((hit) => hit || net));
    e.waitUntil(net.catch(() => {}));
    return;
  }
  e.respondWith(caches.match(req, { cacheName: CACHE }).then((r) => r || fetch(req)));
});
