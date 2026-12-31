#!/usr/bin/env node
// MIT License (c) 2026 Binary Dice Games
/**
 * Browser test of the games site (tools/wasm/build_site.py), as GitHub Pages
 * serves it: under a sub-path and without the COOP/COEP headers, which
 * coi-serviceworker.js must add. For every game the index page links to, a
 * first-time visitor clicks the link and the test checks:
 *   1. the client reports "[genie] project ready";
 *   2. something is drawn and nothing aborted;
 * then that quitting a game with music shows the page's "game has ended" links
 * instead of hanging.
 *
 * Usage: node tests/wasm/games_test.cjs <site> [--screenshots]
 * --screenshots writes <site>/games/<id>.jpg, the pictures of the index page.
 * Needs the `playwright` npm package with a Chromium, like smoke_test.cjs.
 */
'use strict';

const fs = require('fs');
const http = require('http');
const path = require('path');
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const screenshots = args.includes('--screenshots');
const site = path.resolve(args.find((a) => !a.startsWith('--')) || 'site');
const READY_TIMEOUT_MS = 120000;
// The Quit button of a game's first scene, in a 1280x720 view. One game is
// enough; choose one that plays music, whose release froze the page once.
const QUIT = { game: 'chess', x: 640, y: 565 };
const TYPES = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.wasm': 'application/wasm',
                '.jpg': 'image/jpeg' };

function fail(msg) {
  console.error('FAIL: ' + msg);
  process.exitCode = 1;
}

/** Serves the site at /genie/ with no isolation headers. */
function serve() {
  const server = http.createServer((request, response) => {
    const url = new URL(request.url, 'http://localhost').pathname;
    const file = path.join(site, url.replace(/^\/genie\//, '/').replace(/\/$/, '/index.html'));
    if (!url.startsWith('/genie/') || !file.startsWith(site + path.sep) || !fs.existsSync(file)) {
      response.writeHead(404).end();
      return;
    }
    response.writeHead(200, { 'content-type': TYPES[path.extname(file)] || 'application/octet-stream' });
    fs.createReadStream(file).pipe(response);
  });
  return new Promise((resolve) => server.listen(0, '127.0.0.1', () => resolve(server)));
}

function countColours(page, png) {
  return page.evaluate(async (b64) => {
    const img = new Image();
    img.src = 'data:image/png;base64,' + b64;
    await img.decode();
    const ctx = new OffscreenCanvas(img.width, img.height).getContext('2d');
    ctx.drawImage(img, 0, 0);
    const d = ctx.getImageData(0, 0, img.width, img.height).data;
    const seen = new Set();
    for (let i = 0; i < d.length; i += 4 * 97) seen.add((d[i] >> 4) << 8 | (d[i + 1] >> 4) << 4 | (d[i + 2] >> 4));
    return seen.size;
  }, png.toString('base64'));
}

async function testGame(browser, index, href) {
  const id = path.basename(new URL(href, index).searchParams.get('package'), '.data');
  const context = await browser.newContext({ viewport: { width: 1280, height: 720 } }); // a first visit
  try {
    const page = await context.newPage();
    const logs = [];
    page.on('console', (m) => logs.push(m.text()));
    await page.goto(index);
    await page.click(`h2 a[href="${href}"]`);
    for (const end = Date.now() + READY_TIMEOUT_MS; Date.now() < end; await page.waitForTimeout(100))
      if (logs.some((l) => l.includes('[genie] project ready'))) break;
    if (!logs.some((l) => l.includes('[genie] project ready'))) {
      const status = await page.textContent('#status');
      return fail(`${id}: not ready (${status})\n  ` + logs.slice(-10).join('\n  '));
    }
    await page.waitForTimeout(3000); // let the first scene appear
    const colours = await countColours(page, await page.locator('#canvas').screenshot());
    if (colours < 8) fail(`${id}: the canvas looks blank (${colours} colours)`);
    if (screenshots) await page.screenshot({ path: path.join(site, 'games', id + '.jpg'), quality: 80 });
    if (id === QUIT.game) {
      await page.mouse.move(QUIT.x, QUIT.y);
      await page.waitForTimeout(200);
      await page.mouse.click(QUIT.x, QUIT.y, { delay: 80 });
      await page.waitForSelector('#ended:not([hidden]) a[href="./"]', { timeout: 20000 })
          .catch(() => fail(`${id}: Quit does not end the game (or its button moved: see QUIT)`));
    }
    const bad = logs.filter((l) => /Aborted\(|RuntimeError|\[genie\] (render )?error/.test(l));
    if (bad.length) fail(`${id}: errors in the console:\n  ` + bad.join('\n  '));
    console.log(`${id}: ${colours} colours`);
  } finally {
    await context.close();
  }
}

async function main() {
  const server = await serve();
  const index = `http://127.0.0.1:${server.address().port}/genie/`;
  const browser = await chromium.launch({
    args: ['--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist'],
  });
  try {
    const page = await browser.newPage();
    await page.goto(index);
    const games = await page.$$eval('h2 a', (links) => links.map((a) => a.getAttribute('href')));
    if (!games.length) fail('the index page lists no games');
    await page.goto(index + '?package=missing.data');
    await page.waitForFunction(() => document.getElementById('status')?.textContent.includes('cannot load'), null,
        { timeout: 30000 }).catch(() => fail('?package= on the index page does not open the player'));
    await page.close();
    if (!games.includes(`genie.html?package=games/${QUIT.game}.data`)) fail(`the index page does not list ${QUIT.game}`);
    for (const href of games) await testGame(browser, index, href);
    if (!process.exitCode) console.log('PASS');
  } finally {
    await browser.close();
    server.close();
  }
}

main().catch((e) => {
  console.error(e);
  process.exit(1);
});
