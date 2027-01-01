#!/usr/bin/env node
// MIT License (c) 2026 Binary Dice Games
/**
 * Sound of the browser build (spec/10_audio/DESIGN.md, "Browser (WebAssembly)
 * build"): records what the page sends to the speakers while its main thread
 * is kept busy, and fails on dropouts. The project must play music
 * from its startup scene on.
 *
 * Usage: node tests/wasm/audio_test.cjs <app dir> [package, default demo.data]
 * Exit code 0 on success, 1 on failure, 77 (skip) when the build or the
 * package is missing. Needs Playwright, as smoke_test.cjs does.
 */
'use strict';

const { spawn } = require('child_process');
const fs = require('fs');
const path = require('path');

const repoRoot = path.resolve(__dirname, '..', '..');
const appDir = path.resolve(process.argv[2] || path.join(repoRoot, 'build-wasm', 'app'));
const pkg = process.argv[3] || 'demo.data';
const SECONDS = 8;
const BUSY_MS = 120;  // each stall of the main thread, as a slow frame makes

function serve() {
  return new Promise((resolve, reject) => {
    const proc = spawn('python3', [path.join(repoRoot, 'tools', 'wasm', 'serve.py'), appDir, '--port', '0'],
        { stdio: ['ignore', 'pipe', 'pipe'] });
    let out = '';
    proc.stdout.on('data', (d) => {
      out += d;
      const m = out.match(/http:\/\/127\.0\.0\.1:(\d+)\//);
      if (m) resolve({ proc, port: Number(m[1]) });
    });
    setTimeout(() => reject(new Error('serve.py did not start: ' + out)), 10000);
  });
}

// In the page: copies everything connected to the speakers into __heard.
function listen() {
  self.__heard = [];
  const source = `registerProcessor('listen', class extends AudioWorkletProcessor {
    constructor() { super(); this.block = new Float32Array(12800); this.at = 0; }
    process(inputs) {
      const x = inputs[0][0];
      for (let i = 0; i < 128; ++i) this.block[this.at++] = x ? x[i] : 0;
      if (this.at === this.block.length) { this.port.postMessage(this.block.slice()); this.at = 0; }
      return true;
    }
  });`;
  const connect = AudioNode.prototype.connect;
  AudioNode.prototype.connect = function (to, ...rest) {
    if (to instanceof AudioDestinationNode) {
      const context = this.context;
      self.__rate = context.sampleRate;
      const url = URL.createObjectURL(new Blob([source], { type: 'text/javascript' }));
      context.audioWorklet.addModule(url).then(() => {
        const node = new AudioWorkletNode(context, 'listen');
        node.port.onmessage = (e) => self.__heard.push(e.data);
        connect.call(this, node);
      });
    }
    return connect.call(this, to, ...rest);
  };
}

// In the page: the silences since block `from` that cut the sound off. A rest
// of the music is silent too, but fades into it and is short.
function silences(from) {
  const found = [];
  const shortest = 128, longest = self.__rate * 0.15;
  let run = 0, before = 0, peak = 0, frames = 0;
  const end = () => { if (run >= longest || (run >= shortest && before > 0.005)) found.push(Math.round(run * 1000 / self.__rate)); };
  for (const block of self.__heard.slice(from)) {
    for (const v of block) {
      ++frames;
      peak = Math.max(peak, Math.abs(v));
      if (v === 0) { ++run; continue; }
      end();
      run = 0;
      before = Math.abs(v);
    }
  }
  end();
  return { found, peak, seconds: frames / self.__rate };
}

async function main() {
  if (!['genie.html', pkg].every((f) => fs.existsSync(path.join(appDir, f)))) {
    console.log('SKIP: no genie.html or ' + pkg + ' in ' + appDir);
    process.exit(77);
  }
  const { chromium } = require('playwright');
  const { proc, port } = await serve();
  const browser = await chromium.launch({
    args: ['--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist'],
  });
  try {
    const page = await browser.newPage({ viewport: { width: 480, height: 270 } });
    await page.addInitScript(listen);
    const ready = new Promise((resolve, reject) => {
      page.on('console', (m) => { if (m.text().includes('[genie] project ready')) resolve(); });
      setTimeout(() => reject(new Error('the project did not start')), 60000);
    });
    await page.goto(`http://127.0.0.1:${port}/genie.html?package=${pkg}`);
    await ready;
    await page.waitForTimeout(1000);
    await page.mouse.click(2, 2); // browsers allow sound after a touch
    await page.waitForFunction(() => self.__heard.some((b) => b.some((v) => v !== 0)), null, { timeout: 15000 });
    await page.waitForTimeout(2000); // the music fades in
    const from = await page.evaluate((ms) => {
      setInterval(() => { for (const end = performance.now() + ms; performance.now() < end;); }, ms + 30);
      return self.__heard.length;
    }, BUSY_MS);
    await page.waitForTimeout(SECONDS * 1000);
    const { found, peak, seconds } = await page.evaluate(silences, from);
    console.log(`${seconds.toFixed(1)} s heard, peak ${peak.toFixed(2)}, dropouts (ms): ${found.join(' ') || 'none'}`);
    // One is allowed: the output mixes further ahead after it.
    if (seconds < SECONDS / 2 || peak < 0.01 || found.length > 1) {
      console.error('FAIL: the sound is interrupted');
      process.exitCode = 1;
    } else {
      console.log('PASS');
    }
  } finally {
    await browser.close();
    proc.kill();
  }
}

main().then(() => process.exit(), (e) => {
  console.error(e);
  process.exit(1);
});
