const cacheName = "mini-skidi-shell-13";
const scope = self.registration.scope;
const index = new URL("index.html", scope).href;
const urls = new Set([
  "./", "style.css", "app.mjs", "ble.mjs",
  "manifest.webmanifest", "icon-192.png", "icon-512.png",
].map((path) => new URL(path, scope).href));

self.addEventListener("install", (event) => {
  self.skipWaiting();
  event.waitUntil(caches.open(cacheName).then((cache) =>
    cache.addAll([...urls].map((url) => new Request(url, { cache: "reload" })))));
});

self.addEventListener("activate", (event) => {
  event.waitUntil(self.clients.claim().then(() => caches.keys()).then((keys) => Promise.all(keys
    .filter((key) => key.startsWith("mini-skidi-shell-") && key !== cacheName)
    .map((key) => caches.delete(key)))));
});

self.addEventListener("fetch", (event) => {
  if (event.request.method !== "GET") return;
  const url = new URL(event.request.url);
  url.search = "";
  const navigation = event.request.mode === "navigate" && (url.href === scope || url.href === index);
  if (navigation || urls.has(event.request.url)) {
    event.respondWith(caches.open(cacheName).then(async (cache) =>
      (await cache.match(navigation ? scope : event.request)) || fetch(event.request)));
  }
});
