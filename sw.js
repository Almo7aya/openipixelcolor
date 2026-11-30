// The web app's service worker: it can be installed as an app, works offline, and updates as one piece.
// Every file of a version sits in that version's cache, so an old script is never mixed with a new page.
// The CI writes VERSION and FILES when it publishes the site (tools/ci/stamp_site.py). With "dev" (served
// from this computer) the page doesn't register it.
const VERSION = "d1c7ae4";
const FILES = ["./", "css/base.css?v=d1c7ae4", "css/components.css?v=d1c7ae4", "css/layout.css?v=d1c7ae4", "css/views.css?v=d1c7ae4", "favicon.ico", "icons/apple-touch-icon.png", "icons/favicon.svg", "icons/icon-192.png", "icons/icon-512.png", "icons/logo.svg", "index.html", "js/animpreview.js?v=d1c7ae4", "js/ble.js?v=d1c7ae4", "js/catalog.js?v=d1c7ae4", "js/core.js?v=d1c7ae4", "js/create/anim-codec.js?v=d1c7ae4", "js/create/animate.js?v=d1c7ae4", "js/create/draw.js?v=d1c7ae4", "js/create/generators.js?v=d1c7ae4", "js/create/illusions.js?v=d1c7ae4", "js/create/import.js?v=d1c7ae4", "js/create/picfx.js?v=d1c7ae4", "js/create/picture.js?v=d1c7ae4", "js/create/pixelcanvas.js?v=d1c7ae4", "js/create/scenes3d.js?v=d1c7ae4", "js/debug.js?v=d1c7ae4", "js/device.js?v=d1c7ae4", "js/dialog.js?v=d1c7ae4", "js/firmware.js?v=d1c7ae4", "js/font5x7.js?v=d1c7ae4", "js/idb.js?v=d1c7ae4", "js/jl/e1.js?v=d1c7ae4", "js/jlota.js?v=d1c7ae4", "js/jlufw.js?v=d1c7ae4", "js/led.js?v=d1c7ae4", "js/library.js?v=d1c7ae4", "js/log.js?v=d1c7ae4", "js/main.js?v=d1c7ae4", "js/mirror.js?v=d1c7ae4", "js/nav.js?v=d1c7ae4", "js/play.js?v=d1c7ae4", "js/protocol.js?v=d1c7ae4", "js/pullota.js?v=d1c7ae4", "js/pwa.js?v=d1c7ae4", "js/readback.js?v=d1c7ae4", "js/size.js?v=d1c7ae4", "js/toast.js?v=d1c7ae4", "js/views/device.js?v=d1c7ae4", "js/views/storage.js?v=d1c7ae4", "js/views/text.js?v=d1c7ae4", "js/views/textpreview.js?v=d1c7ae4", "js/virtual.js?v=d1c7ae4", "manifest.webmanifest", "package.json", "panel-192x32.wasm", "panel-32x16.wasm", "panel-48x24.wasm", "panel-64x32.wasm", "panel-96x16.wasm", "panel.wasm?v=d1c7ae4", "previews/clocks.json"];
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
