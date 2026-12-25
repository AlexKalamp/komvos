// Keeps the whole site on the device, so that it opens without a connection.
// build.mjs puts two constants above this line:
//   VERSION  changes whenever any file does
//   FILES    every file of the site, with its SHA-256

const CACHE = `komvos-${VERSION}`;
const STATE = "komvos-state"; // remembers which version was in use

// Save every file of this version, or nothing. The checksums make sure that all
// of them belong together: while a new version is being published, a server can
// hand out a mixture. Then this fails, and the browser tries again later.
self.addEventListener("install", (event) => event.waitUntil((async () => {
  try {
    const cache = await caches.open(CACHE);
    await cache.addAll(Object.entries(FILES).map(([path, integrity]) => new Request(path, { integrity, cache: "no-cache" })));
  } catch (error) {
    await caches.delete(CACHE);
    throw error;
  }
})()));

// A new version waits until the user asks for it, or until every tab is closed.
self.addEventListener("message", ({ data }) => {
  if (data === "activate") self.skipWaiting();
});

self.addEventListener("activate", (event) => event.waitUntil((async () => {
  // Keep the version used until now as well: other tabs may still be running it.
  const state = await caches.open(STATE);
  const previous = await (await state.match("active"))?.text();
  await state.put("active", new Response(CACHE));
  const old = (await caches.keys()).filter((name) => name.startsWith("komvos-") && ![CACHE, STATE, previous].includes(name));
  await Promise.all(old.map((name) => caches.delete(name)));
  await self.clients.claim();
})()));

self.addEventListener("fetch", (event) => {
  const { request } = event;
  const url = new URL(request.url), home = new URL("./", self.location);
  if (request.method !== "GET" || url.origin !== home.origin) return;
  if (request.mode === "navigate" && ![home.pathname, `${home.pathname}index.html`].includes(url.pathname)) return;
  event.respondWith((async () => {
    const cache = await caches.open(CACHE);
    if (request.mode === "navigate") return await cache.match("index.html") ?? fetch(request);
    // File names contain a checksum, so one from the version before is still right.
    return await cache.match(request) ?? await caches.match(request) ?? fetch(request);
  })());
});
