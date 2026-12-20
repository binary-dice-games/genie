// MIT License
//
// Copyright (c) 2026 Binary Dice Games
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

/**
 * @file extension.ts
 * @brief VS Code side of genie's script debugger (spec/58_script_debugger).
 *
 * genie itself speaks the Debug Adapter Protocol on a TCP port
 * (--script_debug_port); this extension holds no debug logic. It only tells
 * VS Code where that port is and, for `launch`, starts genie first and
 * retries the connection until genie listens.
 */

import * as child_process from 'child_process';
import * as net from 'net';
import * as vscode from 'vscode';

const DEFAULT_HOST = '127.0.0.1';
const DEFAULT_PORT = 6110;
/** How long `launch` waits for genie to start listening. */
const CONNECT_TIMEOUT_MS = 30000;
const CONNECT_RETRY_MS = 200;

/** Connects to host:port, or fails. */
function connect(host: string, port: number): Promise<net.Socket> {
  return new Promise((resolve, reject) => {
    const socket = net.connect({host, port});
    socket.once('connect', () => {
      socket.removeAllListeners('error');
      resolve(socket);
    });
    socket.once('error', reject);
  });
}

/** Connects with retries while genie starts (genie serves one client). */
async function connectWithRetries(
    host: string, port: number, child?: child_process.ChildProcess): Promise<net.Socket> {
  const deadline = Date.now() + (child ? CONNECT_TIMEOUT_MS : 0);
  for (;;) {
    if (child && child.exitCode !== null) {
      throw new Error(`genie exited (code ${child.exitCode}) before its script debugger started`);
    }
    try {
      return await connect(host, port);
    } catch (e) {
      if (Date.now() >= deadline) {
        throw new Error(`cannot reach genie's script debugger at ${host}:${port} (${(e as Error).message})`);
      }
    }
    await new Promise((r) => setTimeout(r, CONNECT_RETRY_MS));
  }
}

/**
 * Relays DAP messages over an already connected socket (Content-Length
 * framing), so the connection the retries made is the session itself.
 */
class SocketAdapter implements vscode.DebugAdapter {
  private readonly emitter = new vscode.EventEmitter<vscode.DebugProtocolMessage>();
  readonly onDidSendMessage = this.emitter.event;
  private buffer = Buffer.alloc(0);

  constructor(private readonly socket: net.Socket) {
    socket.on('data', (data) => this.receive(data));
    socket.on('close', () => this.emitter.fire({type: 'event', event: 'terminated', seq: 0} as
        vscode.DebugProtocolMessage));
    socket.on('error', () => socket.destroy());
  }

  handleMessage(message: vscode.DebugProtocolMessage): void {
    const body = Buffer.from(JSON.stringify(message), 'utf8');
    this.socket.write(`Content-Length: ${body.length}\r\n\r\n`);
    this.socket.write(body);
  }

  dispose(): void {
    this.socket.destroy();
    this.emitter.dispose();
  }

  private receive(data: Buffer): void {
    this.buffer = Buffer.concat([this.buffer, data]);
    for (;;) {
      const end = this.buffer.indexOf('\r\n\r\n');
      if (end < 0) {
        return;
      }
      const match = /content-length:\s*(\d+)/i.exec(this.buffer.subarray(0, end).toString('ascii'));
      if (!match) {
        this.socket.destroy(); // genie never sends that
        return;
      }
      const length = Number(match[1]);
      if (this.buffer.length < end + 4 + length) {
        return;
      }
      const body = this.buffer.subarray(end + 4, end + 4 + length).toString('utf8');
      this.buffer = this.buffer.subarray(end + 4 + length);
      this.emitter.fire(JSON.parse(body));
    }
  }
}

class GenieAdapterFactory implements vscode.DebugAdapterDescriptorFactory {
  private readonly children = new Map<string, child_process.ChildProcess>();
  private readonly output = vscode.window.createOutputChannel('genie');

  async createDebugAdapterDescriptor(
      session: vscode.DebugSession): Promise<vscode.DebugAdapterDescriptor> {
    const config = session.configuration;
    const host: string = config.host ?? DEFAULT_HOST;
    const port: number = config.port ?? DEFAULT_PORT;
    let child: child_process.ChildProcess | undefined;
    if (config.request === 'launch') {
      const args: string[] = [...(config.args ?? []),
        `--script_debug_port=${port}`, '--script_debug_wait'];
      child = child_process.spawn(config.program, args, {cwd: config.cwd});
      child.stdout?.on('data', (d) => this.output.append(d.toString()));
      child.stderr?.on('data', (d) => this.output.append(d.toString()));
      child.on('error', (e) => this.output.appendLine(`[genie] ${e.message}`));
      this.children.set(session.id, child);
    }
    const socket = await connectWithRetries(host, port, child);
    return new vscode.DebugAdapterInlineImplementation(new SocketAdapter(socket));
  }

  /** Ends a launched genie that outlived its debug session. */
  sessionEnded(session: vscode.DebugSession): void {
    const child = this.children.get(session.id);
    this.children.delete(session.id);
    if (child && child.exitCode === null) {
      setTimeout(() => {
        if (child.exitCode === null) {
          child.kill();
        }
      }, 3000); // `terminate` normally quits it first
    }
  }

  dispose(): void {
    for (const child of this.children.values()) {
      child.kill();
    }
    this.output.dispose();
  }
}

/** Fills the defaults a launch.json-less F5 or the command needs. */
class GenieConfigurationProvider implements vscode.DebugConfigurationProvider {
  resolveDebugConfiguration(
      folder: vscode.WorkspaceFolder | undefined,
      config: vscode.DebugConfiguration): vscode.DebugConfiguration {
    if (!config.type && !config.request && !config.name) {
      config.type = 'genie';
      config.request = 'attach';
      config.name = 'Attach to genie scripts';
    }
    config.host ??= DEFAULT_HOST;
    config.port ??= DEFAULT_PORT;
    if (!config.projectRoot && folder) {
      config.projectRoot = folder.uri.fsPath;
    }
    return config;
  }
}

export function activate(context: vscode.ExtensionContext): void {
  const factory = new GenieAdapterFactory();
  context.subscriptions.push(
      factory,
      vscode.debug.registerDebugAdapterDescriptorFactory('genie', factory),
      vscode.debug.registerDebugConfigurationProvider('genie', new GenieConfigurationProvider()),
      vscode.debug.onDidTerminateDebugSession((s) => factory.sessionEnded(s)),
      vscode.commands.registerCommand('genie.attachScriptDebugger', async () => {
        const input = await vscode.window.showInputBox({
          prompt: 'genie script debugger port',
          value: String(DEFAULT_PORT),
          validateInput: (v) => /^\d+$/.test(v) ? undefined : 'a TCP port',
        });
        if (input === undefined) {
          return;
        }
        const folder = vscode.workspace.workspaceFolders?.[0];
        await vscode.debug.startDebugging(folder, {
          type: 'genie',
          request: 'attach',
          name: 'Attach to genie scripts',
          host: DEFAULT_HOST,
          port: Number(input),
          projectRoot: folder?.uri.fsPath,
        });
      }));
}

export function deactivate(): void {}
