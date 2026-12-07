#pragma once
// ============================================================================
//  PWA: turn the dashboard into a web app installable to a phone home screen
//
//  Why not a native app: native requires Android Studio + signing + APK install,
//  which is risky at a live demo and takes too much time for a small team.
//  PWA needs no installer or signing, gives an icon and standalone window, and
//  can be wrapped with Capacitor later if needed (roadmap, not implemented).
//
//  Honesty note for the report: Service Workers only register over HTTPS or
//  localhost. On LAN http://192.168.4.1, browsers reject registration, so
//  offline caching is "code-ready, environment-unsupported" in this deployment.
// ============================================================================

static const char PWA_MANIFEST[] PROGMEM = R"JSON({
  "name": "Overheat Node",
  "short_name": "Overheat",
  "description": "Edge heat-stress monitor: multi-metric assessment + trend extrapolation + fail-safe",
  "start_url": "/",
  "scope": "/",
  "display": "standalone",
  "orientation": "portrait",
  "background_color": "#0b0f14",
  "theme_color": "#0b0f14",
  "icons": [
    { "src": "/icon.svg", "sizes": "any", "type": "image/svg+xml", "purpose": "any" },
    { "src": "/icon.svg", "sizes": "any", "type": "image/svg+xml", "purpose": "maskable" }
  ]
})JSON";

// Hand-crafted SVG icon: dark background + thermometer + upward trend line
static const char PWA_ICON[] PROGMEM = R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 192 192">
<rect width="192" height="192" rx="34" fill="#0b0f14"/>
<rect x="34" y="30" width="20" height="104" rx="10" fill="none" stroke="#4cc2ff" stroke-width="7"/>
<circle cx="44" cy="146" r="20" fill="#f85149"/>
<rect x="38" y="96" width="12" height="40" fill="#f85149"/>
<polyline points="76,132 106,104 126,116 158,66" fill="none" stroke="#3fb950" stroke-width="9"
          stroke-linecap="round" stroke-linejoin="round"/>
<polygon points="158,66 140,70 152,84" fill="#3fb950"/>
</svg>)SVG";

// Offline shell: cache page skeleton only; live data always comes from network
// (serving stale temperatures would be more dangerous than showing nothing)
static const char PWA_SW[] PROGMEM = R"JS(const CACHE='overheat-v1';
const SHELL=['/','/manifest.json','/icon.svg'];
self.addEventListener('install',e=>{self.skipWaiting();
  e.waitUntil(caches.open(CACHE).then(c=>c.addAll(SHELL).catch(()=>{})));});
self.addEventListener('activate',e=>{e.waitUntil(self.clients.claim());});
self.addEventListener('fetch',e=>{
  const u=new URL(e.request.url);
  if(u.pathname.startsWith('/data')||u.pathname.startsWith('/log')||u.pathname.startsWith('/mute')
     ||u.pathname.startsWith('/time')) return;           // Never cache real-time endpoints
  e.respondWith(fetch(e.request).catch(()=>caches.match(e.request)));
});
)JS";
