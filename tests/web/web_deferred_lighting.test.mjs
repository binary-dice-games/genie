// MIT License © 2026 Binary Dice Games
/**
 * @file web_deferred_lighting.test.mjs
 * @brief Regression test: web_deferred_renderer's deferred lighting pass
 *        lights the demo scene's quads nearest the light.
 *
 * The browser counterpart of tests/test_demo_lighting.cpp (which covers
 * sdl3_gl/sdl3_gpu): launches the `genie` app with `--renderer web_deferred`,
 * screenshots it in headless Chromium and samples the composited pixels. The
 * demo's point light sits at world (0, -220), the top of the screen, so the
 * top "Character" quad must come out lit and the bottom "BinaryDice" quad,
 * beyond the light's range, black (spec/07_rendering/DESIGN.md's
 * "Clip-space orientation").
 *
 * Node + Playwright rather than Python's wish.automation.AutomationClient:
 * under this renderer's per-frame load the page's main thread rarely yields,
 * so page.evaluate() (AutomationClient's `ready`/get_tree()) stalls, and
 * Python Playwright's driver was seen to stall on any call once the stream
 * starts (docs/known-issues.md). Node's page.screenshot() is unaffected.
 *
 * Opt-in (needs Playwright + a Chromium it can launch): skipped unless
 * GENIE_WEB_AUTOMATION_TEST=1. Build the app, then from the repository root:
 *
 *   cmake --build build --target genie
 *   GENIE_WEB_AUTOMATION_TEST=1 node --test tests/web/*.test.mjs
 *
 * GENIE_APP overrides the app path (default build/app/genie).
 */
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { createRequire } from 'node:module';
import net from 'node:net';
import path from 'node:path';
import test from 'node:test';
import { fileURLToPath } from 'node:url';
import zlib from 'node:zlib';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const GENIE = process.env.GENIE_APP || path.join(ROOT, 'build', 'app', 'genie');

// The demo window's rect, from app/demo_client.cpp's kDemoWindowTemplate
// (pos 20,110, 840x680). Its 800x600 Viewport fills it but for the title bar
// and padding, so the window's center is within a few pixels of world (0, 0)
// at the default camera.
const CENTER_X = 20 + 840 / 2;
const CENTER_Y = 110 + 680 / 2;

// ── Helpers ──────────────────────────────────────────────────────────────

/** Decodes an 8-bit RGB/RGBA non-interlaced PNG (what Chromium emits). */
function decodePng(buf) {
  let pos = 8;
  let width = 0, height = 0, channels = 0;
  const idat = [];
  while (pos < buf.length) {
    const len = buf.readUInt32BE(pos);
    const type = buf.toString('latin1', pos + 4, pos + 8);
    const data = buf.subarray(pos + 8, pos + 8 + len);
    if (type === 'IHDR') {
      width = data.readUInt32BE(0);
      height = data.readUInt32BE(4);
      assert.equal(data[8], 8, 'only 8-bit PNGs are supported');
      channels = { 2: 3, 6: 4 }[data[9]];
      assert.ok(channels, `unsupported PNG color type ${data[9]}`);
    } else if (type === 'IDAT') {
      idat.push(data);
    }
    pos += 12 + len;
  }
  const raw = zlib.inflateSync(Buffer.concat(idat));
  const stride = width * channels;
  const px = Buffer.alloc(stride * height);
  for (let y = 0; y < height; ++y) {
    const filter = raw[y * (stride + 1)];
    const line = raw.subarray(y * (stride + 1) + 1, (y + 1) * (stride + 1));
    for (let x = 0; x < stride; ++x) {
      const a = x >= channels ? px[y * stride + x - channels] : 0;
      const b = y > 0 ? px[(y - 1) * stride + x] : 0;
      const c = x >= channels && y > 0 ? px[(y - 1) * stride + x - channels] : 0;
      let pred = 0;
      if (filter === 1) pred = a;
      else if (filter === 2) pred = b;
      else if (filter === 3) pred = (a + b) >> 1;
      else if (filter === 4) {
        const p = a + b - c, pa = Math.abs(p - a), pb = Math.abs(p - b), pc = Math.abs(p - c);
        pred = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
      }
      px[y * stride + x] = (line[x] + pred) & 0xff;
    }
  }
  return { width, height, channels, px };
}

/** Brightest RGB channel within a (2r+1)^2 box centered on (cx, cy). */
function brightest(img, cx, cy, r) {
  let best = 0;
  for (let y = Math.max(0, Math.round(cy - r)); y <= Math.min(img.height - 1, Math.round(cy + r)); ++y)
    for (let x = Math.max(0, Math.round(cx - r)); x <= Math.min(img.width - 1, Math.round(cx + r)); ++x)
      for (let ch = 0; ch < 3; ++ch) best = Math.max(best, img.px[(y * img.width + x) * img.channels + ch]);
  return best;
}

function freePort() {
  return new Promise((resolve, reject) => {
    const srv = net.createServer();
    srv.once('error', reject);
    srv.listen(0, '127.0.0.1', () => {
      const { port } = srv.address();
      srv.close(() => resolve(port));
    });
  });
}

async function waitForPort(port, timeoutMs) {
  const deadline = Date.now() + timeoutMs;
  for (;;) {
    const ok = await new Promise((resolve) => {
      const s = net.connect(port, '127.0.0.1', () => { s.destroy(); resolve(true); });
      s.once('error', () => resolve(false));
    });
    if (ok) return;
    if (Date.now() > deadline) throw new Error(`genie never listened on port ${port}`);
    await new Promise((r) => setTimeout(r, 100));
  }
}

// ── Test ─────────────────────────────────────────────────────────────────

test('web_deferred: light at top lights top quad, not bottom quad',
    { skip: process.env.GENIE_WEB_AUTOMATION_TEST !== '1' && 'set GENIE_WEB_AUTOMATION_TEST=1 to run' },
    async () => {
      // Resolved from the working directory so a global/NODE_PATH install works.
      const { chromium } = createRequire(path.join(process.cwd(), 'noop.js'))('playwright');
      const port = await freePort();
      const server = spawn(GENIE, ['--renderer', 'web_deferred', '--web_port', String(port)],
          { env: { ...process.env, SDL_VIDEODRIVER: 'dummy', SDL_AUDIODRIVER: 'dummy' }, stdio: 'ignore' });
      let browser;
      try {
        await waitForPort(port, 15000);
        browser = await chromium.launch({
          args: ['--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader'],
        });
        const page = await browser.newPage({ viewport: { width: 1280, height: 900 } });
        await page.goto(`http://127.0.0.1:${port}`);

        // Texture uploads stream in over a few frames: poll until the top
        // quad has content, then judge that frame.
        let top = 0, bottom = 0;
        const deadline = Date.now() + 30000;
        for (;;) {
          const img = decodePng(await page.screenshot());
          top = brightest(img, CENTER_X, CENTER_Y - 220, 20); // Character, (0, -220)
          bottom = brightest(img, CENTER_X + 80, CENTER_Y + 80, 40); // BinaryDice, (80, 80)
          if (top > 100 || Date.now() > deadline) break;
          await page.waitForTimeout(500);
        }
        assert.ok(top > 100, `top quad (next to the light) is not lit (max channel ${top})`);
        assert.ok(bottom < 60, `bottom quad (out of the light's range) is lit (max channel ${bottom})`);
      } finally {
        if (browser) await browser.close();
        server.kill('SIGKILL');
      }
    });
