#!/usr/bin/env node
// MIT License (c) 2026 Binary Dice Games
/**
 * Browser smoke test for the WebAssembly build of the genie app
 * (spec/20_webassembly/PLAN.md steps 6-7).
 *
 * Serves build-wasm/app/ with tools/wasm/serve.py (COOP/COEP headers),
 * opens genie.html in headless Chromium (WebGL2 via SwiftShader) and checks:
 *   1. the app client reports "[genie] project ready";
 *   2. nothing aborted and no uncaught page error was raised;
 *   3. the canvas shows more than the clear colour (something rendered);
 *   4. input reaches the app: a click resumes Web Audio (an AudioContext is
 *      "running"), and a key press does not crash it;
 *   5. a missing project data file is reported on the page;
 *   6. a data file on another site loads by URL when that site allows it
 *      (CORS), and is reported when it does not (docs/releases.md).
 *
 * The player build needs a packed project next to genie.html:
 *   python3 tools/wasm/pack_project.py projects/demo/build -o build-wasm/app/demo.data
 *
 * Usage: node tests/wasm/smoke_test.cjs [build-wasm/app] [--screenshot out.png]
 * Exit code 0 on success, 1 on failure, 77 (skip) when the build or project is
 * missing.
 * Needs the `playwright` npm package with a Chromium (preinstalled in the
 * cloud environment; otherwise `npm i -g playwright && npx playwright install chromium`).
 */
'use strict';

const { spawn, spawnSync } = require('child_process');
const fs = require('fs');
const path = require('path');

const repoRoot = path.resolve(__dirname, '..', '..');
const args = process.argv.slice(2);
const shotIdx = args.indexOf('--screenshot');
const screenshotPath = shotIdx >= 0 ? args.splice(shotIdx, 2)[1] : null;
const appDir = path.resolve(args[0] || path.join(repoRoot, 'build-wasm', 'app'));
const READY_LINE = '[genie] project ready';
const READY_TIMEOUT_MS = 180000;

function fail(msg) {
  console.error('FAIL: ' + msg);
  process.exitCode = 1;
}

function startServer(extraArgs = []) {
  return new Promise((resolve, reject) => {
    const proc = spawn('python3',
        [path.join(repoRoot, 'tools', 'wasm', 'serve.py'), appDir, '--port', '0', ...extraArgs],
        { stdio: ['ignore', 'pipe', 'pipe'] });
    let out = '';
    proc.stdout.on('data', (d) => {
      out += d;
      const m = out.match(/http:\/\/127\.0\.0\.1:(\d+)\//);
      if (m) resolve({ proc, port: Number(m[1]) });
    });
    proc.on('exit', (code) => reject(new Error('serve.py exited with ' + code + ': ' + out)));
    setTimeout(() => reject(new Error('serve.py did not start: ' + out)), 10000);
  });
}

async function main() {
  if (!fs.existsSync(path.join(appDir, 'genie.html'))) {
    console.log('SKIP: ' + path.join(appDir, 'genie.html') + ' not built');
    process.exit(77);
  }
  // demo.data: the player's packed project; genie.data: the full build's.
  if (!['demo.data', 'genie.data'].some((f) => fs.existsSync(path.join(appDir, f)))) {
    console.log('SKIP: no project data in ' + appDir + ' (tools/wasm/pack_project.py)');
    process.exit(77);
  }
  const { chromium } = require('playwright');
  const { proc, port } = await startServer();
  // Another origin (another port) that allows any site: a game's host.
  const cors = await startServer(['--cors']);
  const browser = await chromium.launch({
    args: ['--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist'],
  });
  try {
    const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
    const logs = [];
    const errors = [];
    page.on('console', (m) => {
      logs.push(m.text());
      if (process.env.GENIE_WASM_VERBOSE) console.log('[page] ' + m.text());
    });
    page.on('pageerror', (e) => errors.push(String(e)));

    // Record every AudioContext the page creates, independent of
    // miniaudio's own (Closure-minified in release builds) JS names.
    await page.addInitScript(() => {
      const Native = self.AudioContext;
      if (!Native) return;
      self.__genieAudioContexts = [];
      self.AudioContext = class extends Native {
        constructor(...a) {
          super(...a);
          self.__genieAudioContexts.push(this);
        }
      };
    });

    const ready = new Promise((resolve) => {
      page.on('console', (m) => { if (m.text().includes(READY_LINE)) resolve(true); });
    });
    await page.goto(`http://127.0.0.1:${port}/genie.html`);
    const isolated = await page.evaluate(() => self.crossOriginIsolated);
    if (!isolated) fail('page is not cross-origin isolated (COOP/COEP headers missing)');

    const gotReady = await Promise.race([
      ready,
      new Promise((r) => setTimeout(() => r(false), READY_TIMEOUT_MS)),
    ]);
    if (!gotReady) fail(`no "${READY_LINE}" within ${READY_TIMEOUT_MS / 1000}s`);

    // Let a few frames render after the scene was built.
    await page.waitForTimeout(3000);

    // Something other than the clear colour is on the canvas.
    const png = await page.locator('#canvas').screenshot();
    if (screenshotPath) fs.writeFileSync(screenshotPath, png);
    const distinct = await page.evaluate(async (b64) => {
      const img = new Image();
      img.src = 'data:image/png;base64,' + b64;
      await img.decode();
      const c = new OffscreenCanvas(img.width, img.height);
      const ctx = c.getContext('2d');
      ctx.drawImage(img, 0, 0);
      const d = ctx.getImageData(0, 0, img.width, img.height).data;
      const seen = new Set();
      for (let i = 0; i < d.length && seen.size < 64; i += 4 * 97)
        seen.add((d[i] >> 4) << 8 | (d[i + 1] >> 4) << 4 | (d[i + 2] >> 4));
      return seen.size;
    }, png.toString('base64'));
    if (distinct < 8) fail(`canvas looks blank (${distinct} distinct colours)`);

    // Input: a click and a key press reach the app without breaking it.
    await page.mouse.click(640, 360);
    await page.keyboard.press('KeyW');
    await page.waitForTimeout(1000);
    const audioState = await page.evaluate(() => {
      const ctxs = self.__genieAudioContexts || [];
      return ctxs.length ? ctxs.map((c) => c.state).join(',') : 'none';
    });
    if (!audioState.split(',').includes('running'))
      fail(`no running AudioContext after a click (state: ${audioState})`);

    const aborted = logs.filter((l) => /Aborted\(|RuntimeError|\[genie\] (render )?error/.test(l));
    if (aborted.length) fail('runtime errors in the console:\n  ' + aborted.join('\n  '));
    if (errors.length) fail('uncaught page errors:\n  ' + errors.join('\n  '));

    // The player says so when its project can't be loaded (the full build
    // has its project preloaded and ignores a missing one).
    if (fs.existsSync(path.join(appDir, 'demo.data'))) {
      const missing = await browser.newPage();
      await missing.goto(`http://127.0.0.1:${port}/genie.html?package=missing.data`);
      await missing.waitForFunction(() => document.getElementById('status').textContent.includes('cannot load'),
          null, { timeout: 30000 }).catch(() => fail('a missing data file is not reported'));
      await missing.close();

      // By URL from another site that allows this page: the game starts.
      const remote = await browser.newPage();
      const remoteReady = new Promise((resolve) => {
        remote.on('console', (m) => { if (m.text().includes(READY_LINE)) resolve(true); });
      });
      await remote.goto(`http://127.0.0.1:${port}/genie.html?package=http://127.0.0.1:${cors.port}/demo.data`);
      const remoteOk = await Promise.race([
        remoteReady,
        new Promise((r) => setTimeout(() => r(false), READY_TIMEOUT_MS)),
      ]);
      if (!remoteOk) fail('a data file on another site (with CORS) did not load');
      await remote.close();

      // From a site that does not allow it ("localhost" is another origin
      // than "127.0.0.1"): reported, naming CORS.
      const denied = await browser.newPage();
      await denied.goto(`http://127.0.0.1:${port}/genie.html?package=http://localhost:${port}/demo.data`);
      await denied.waitForFunction(
          () => document.getElementById('status').textContent.includes('Access-Control-Allow-Origin'),
          null, { timeout: 30000 }).catch(() => fail('a data file another site does not allow is not reported'));
      await denied.close();
    }

    console.log(`canvas colours: ${distinct}, audio: ${audioState}, console lines: ${logs.length}`);
    if (!process.exitCode) console.log('PASS');
  } finally {
    await browser.close();
    // On Windows `python3` may be a launcher whose child is the server.
    for (const p of [proc, cors.proc]) {
      if (process.platform === 'win32') spawnSync('taskkill', ['/T', '/F', '/PID', String(p.pid)]);
      else p.kill();
    }
  }
}

main().catch((e) => {
  console.error(e);
  process.exit(1);
});
