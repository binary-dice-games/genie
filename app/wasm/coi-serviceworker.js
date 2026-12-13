// MIT License (c) 2026 Binary Dice Games
//
// Service worker of the browser player (app/wasm/shell.html,
// docs/releases.md "The engine in the browser"). The player uses threads,
// i.e. SharedArrayBuffer, which browsers enable only on cross-origin-isolated
// pages. Hosts that cannot send the COOP/COEP headers (GitHub Pages) get
// them from here: the page registers this worker, reloads once it is in
// control, and every response it then receives carries the headers.
// Cross-origin responses keep their CORS checks: a game data file from
// another site still needs Access-Control-Allow-Origin.

self.addEventListener('install', () => self.skipWaiting());
self.addEventListener('activate', (event) => event.waitUntil(self.clients.claim()));

self.addEventListener('fetch', (event) => {
  const request = event.request;
  // Chrome throws on these (a devtools quirk); let the browser handle them.
  if (request.cache === 'only-if-cached' && request.mode !== 'same-origin') return;
  event.respondWith(fetch(request).then((response) => {
    if (response.status === 0) return response; // opaque: cannot be changed
    const headers = new Headers(response.headers);
    headers.set('Cross-Origin-Opener-Policy', 'same-origin');
    headers.set('Cross-Origin-Embedder-Policy', 'require-corp');
    if (!headers.has('Cross-Origin-Resource-Policy'))
      headers.set('Cross-Origin-Resource-Policy', 'cross-origin');
    return new Response(response.body, { status: response.status, statusText: response.statusText, headers });
  }));
});
