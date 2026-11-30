// The library against the real app: yq-data's ArduinoReceiver and its transports
// on one end, the library compiled for the desktop (test/harness.cpp and
// test/ble_harness.cpp) on the other. Only the serial port and the radio are
// replaced, by the in-memory ones yq-data's own tests use. test_library.py bundles
// and runs this, and it needs a yq-data checkout with its dependencies installed.
//
//   usage: node bundle.js <full harness> <avr harness> <ble harness>
//
// Prints one JSON line per check: {"name": ..., "error": null | "..."}.

import assert from "node:assert/strict";
import { ChildProcess, spawn } from "node:child_process";
import { createInterface } from "node:readline";

import { ArduinoOptions, ArduinoReceiver } from "yq-data/src/receiver/devices/arduino";
import { BluetoothTransport } from "yq-data/src/transport/bluetooth";
import { SerialTransport } from "yq-data/src/transport/serial";
import { SimulatedSerialPort } from "yq-data/src/transport/simulated_arduino";
import { SimulatedBluetoothDevice } from "yq-data/src/transport/simulated_bluetooth";

const [fullBinary, avrBinary, bleBinary] = process.argv.slice(2);

const toHex = (bytes: Uint8Array) => Buffer.from(bytes).toString("hex");

async function until(condition: () => boolean, what: string, timeout = 3000) {
  const deadline = Date.now() + timeout;
  while (!condition()) {
    if (Date.now() > deadline) throw new Error(`timed out waiting for ${what}`);
    await new Promise((resolve) => setTimeout(resolve, 2));
  }
}

interface SketchOptions {
  /** Milliseconds the board ignores input after the port opens, as a reset does. */
  bootMs?: number;
  /** Bytes it prints before setup() runs, as an ESP32's ROM bootloader does. */
  bootNoise?: string;
}

/** A compiled board on the far end of an in-memory serial port. */
class Sketch {
  readonly port = new SimulatedSerialPort();
  private readonly child: ChildProcess;
  private readonly replies: Array<(line: string) => void> = [];
  private booted = false;

  constructor(binary: string, scenario: string, private readonly options: SketchOptions = {}) {
    this.child = spawn(binary, [scenario], { stdio: ["pipe", "pipe", "inherit"] });
    createInterface({ input: this.child.stdout! }).on("line", (line) => {
      this.replies.shift()?.(line.trim());
    });
    this.port.onOpen = () => void this.boot();
    this.port.onWrite = (bytes) => {
      if (this.booted) void this.receive(bytes);
    };
  }

  /** One harness command. Commands run in the order they are issued. */
  cmd(line: string): Promise<string> {
    return new Promise((resolve) => {
      this.replies.push(resolve);
      this.child.stdin!.write(line + "\n");
    });
  }

  /** Runs `line`, then delivers whatever the board wrote to the app. */
  async run(line: string): Promise<string> {
    const reply = await this.cmd(line);
    await this.deliver();
    return reply;
  }

  push(stream: string, ...values: number[]) {
    return this.run(`push ${stream} ${values.join(" ")}`);
  }

  async streaming(): Promise<boolean> {
    return (await this.cmd("state")).split(" ")[1] === "1";
  }

  async dropped(): Promise<number> {
    return Number((await this.cmd("state")).split(" ")[2]);
  }

  async read(stream: string, count: number): Promise<number[]> {
    const out: number[] = [];
    for (let i = 0; i < count; i++) out.push(Number((await this.cmd(`read ${stream}`)).split(" ")[1]));
    return out;
  }

  close() {
    this.child.stdin!.end();
  }

  private async boot() {
    if (this.booted) return; // reopened without a reset
    const { bootMs = 0, bootNoise } = this.options;
    if (bootMs) await new Promise((resolve) => setTimeout(resolve, bootMs));
    if (bootNoise) this.port.push(new TextEncoder().encode(bootNoise));
    this.booted = true;
    await this.run("begin");
  }

  private async receive(bytes: Uint8Array) {
    this.cmd(`rx ${toHex(bytes)}`);
    await this.run("poll");
  }

  private async deliver() {
    const hex = (await this.cmd("tx")).slice(3);
    if (hex) this.port.push(Uint8Array.from(Buffer.from(hex, "hex")));
  }
}

/**
 * The Esp32Ble sketch on the far end of an in-memory radio. Each notification
 * YQBleStream sends arrives as one, cut off at the MTU if it did not fit.
 */
class BleSketch {
  readonly device: SimulatedBluetoothDevice;
  private readonly child: ChildProcess;
  private readonly replies: Array<(line: string) => void> = [];

  constructor(mtu: number) {
    this.device = new SimulatedBluetoothDevice({ name: "YQ ESP32", mtu });
    this.child = spawn(bleBinary, [], { stdio: ["pipe", "pipe", "inherit"] });
    createInterface({ input: this.child.stdout! }).on("line", (line) => {
      this.replies.shift()?.(line.trim());
    });
    this.device.onOpen = () => {
      this.cmd("connect");
      this.cmd(`mtu ${mtu}`);
    };
    this.device.onClose = () => {
      this.cmd("disconnect");
      this.cmd("loop");
    };
    this.device.onWrite = (bytes) => {
      this.cmd(`write ${toHex(bytes)}`);
      void this.run("loop");
    };
    this.cmd("begin");
  }

  cmd(line: string): Promise<string> {
    return new Promise((resolve) => {
      this.replies.push(resolve);
      this.child.stdin!.write(line + "\n");
    });
  }

  async run(line: string): Promise<string> {
    const reply = await this.cmd(line);
    const notes = (await this.cmd("notes")).split(" ").slice(1);
    for (const hex of notes) this.device.notify(Uint8Array.from(Buffer.from(hex, "hex")));
    return reply;
  }

  async streaming(): Promise<boolean> {
    return (await this.cmd("state")).split(" ")[1] === "1";
  }

  async read(stream: string, count: number): Promise<number[]> {
    const out: number[] = [];
    for (let i = 0; i < count; i++) out.push(Number((await this.cmd(`read ${stream}`)).split(" ")[1]));
    return out;
  }

  close() {
    this.child.stdin!.end();
  }
}

interface Rig {
  sketch: { close(): void };
  transport: SerialTransport | BluetoothTransport;
  board: ArduinoReceiver;
  packets: Array<{ streamID: string; data: Float32Array; deviceTime?: number; labels?: string[] }>;
}

const open: Rig[] = [];

function attach(sketch: Sketch, options: ArduinoOptions = {}): Rig & { sketch: Sketch; transport: SerialTransport } {
  const transport = new SerialTransport(sketch.port);
  const board = new ArduinoReceiver(transport, options);
  const rig = { sketch, transport, board, packets: [] as Rig["packets"] };
  board.data.subscribe((packet: any) => rig.packets.push(packet));
  open.push(rig);
  return rig;
}

function attachBle(mtu: number, options: ArduinoOptions = {}) {
  const sketch = new BleSketch(mtu);
  const transport = new BluetoothTransport(sketch.device);
  const board = new ArduinoReceiver(transport, options);
  const rig = { sketch, transport, board, packets: [] as Rig["packets"] };
  board.data.subscribe((packet: any) => rig.packets.push(packet));
  open.push(rig);
  return rig;
}

async function connected(binary: string, scenario: string, options: SketchOptions = {}) {
  const rig = attach(new Sketch(binary, scenario, options));
  await rig.board.connect();
  return rig;
}

const framesDropped = (transport: Rig["transport"]) =>
  Object.values(transport.stats.dropped).reduce((a, b) => a + b, 0);

function close(actual: ArrayLike<number>, expected: number[]) {
  assert.equal(actual.length, expected.length);
  expected.forEach((v, i) => assert.ok(Math.abs(actual[i] - v) < 1e-3, `${actual[i]} is not ${v}`));
}

// `await board.ping()` is the barrier below: the link is FIFO, so once the pong is
// back the board has handled everything the app sent before it.
const checks: Record<string, () => Promise<void>> = {
  async "the board and its streams are announced"() {
    const { board } = await connected(fullBinary, "io");
    assert.deepEqual(board.protocol.board, {
      version: 1,
      id: "esp32_1",
      timeUnit: "us",
      maxFrame: 254,
      streamCount: 5,
      name: "Lab ESP32",
      firmware: "0.1.0",
    });
    assert.deepEqual(board.sources.map((s) => s.name), ["acc", "btn", "tmp"]);
    assert.deepEqual(board.sinks.map((s) => s.name), ["led", "servo"]);
    assert.deepEqual(board.discoveredStreams, [
      "esp32_1:accelerometer:raw:acc",
      "esp32_1:event_marker:raw:btn",
      "esp32_1:unknown:raw:tmp",
    ]);

    const acc = board.streamMeta.get("esp32_1:accelerometer:raw:acc" as any)!;
    assert.equal(acc.channelCount, 3);
    assert.equal(acc.samplingRate, 100);
    assert.deepEqual(acc.channelInfo!.map((c) => [c.label, c.unit]), [["x", "g"], ["y", "g"], ["z", "g"]]);

    const btn = board.streamMeta.get("esp32_1:event_marker:raw:btn" as any)!;
    assert.equal(btn.valueType, "categorical");
    assert.equal(btn.samplingRate, undefined);
  },

  async "connect survives a reset and boot noise on the line"() {
    const noise = "ets Jul 29 2019 12:21:46\r\nrst:0x1 (POWERON_RESET),boot:0x13\r\n";
    const { board, transport } = await connected(avrBinary, "spec", { bootMs: 1200, bootNoise: noise });
    assert.equal(board.protocol.board!.maxFrame, 64);
    assert.deepEqual(board.sources.map((s) => s.name), ["pot"]);
    assert.ok(framesDropped(transport) >= 1, "the noise should be dropped as a bad frame");
  },

  async "a board that cannot describe itself fails the handshake"() {
    const { board } = attach(new Sketch(avrBinary, "longid"), { handshakeTimeout: 200, helloInterval: 50 });
    await assert.rejects(board.connect(), /did not describe itself/);
  },

  async "samples arrive scaled, with the board's clock"() {
    const { sketch, board, packets, transport } = await connected(fullBinary, "io");
    board.startStream();
    await board.ping();
    await sketch.cmd("time 10");
    await sketch.cmd("step 10000 3"); // three channels at 100 Hz
    await sketch.push("acc", ...Array.from({ length: 15 }, (_, i) => i));
    await until(() => packets.length === 1, "a packet");
    assert.equal(packets[0].streamID, "esp32_1:accelerometer:raw:acc");
    close(packets[0].data, Array.from({ length: 15 }, (_, i) => i * 0.5 - 1));
    assert.equal(packets[0].deviceTime, 10); // microseconds on the wire, ms in the app
    assert.equal(framesDropped(transport), 0);
    assert.equal(board.protocol.stats.badPayload, 0);
  },

  async "nothing is sent until start or after stop"() {
    const { sketch, board, packets } = await connected(fullBinary, "io");
    assert.equal(await sketch.push("btn", 1), "push 0");
    board.startStream();
    await board.ping();
    assert.equal(await sketch.push("btn", 1), "push 1");
    await until(() => packets.length === 1, "a packet");
    board.stopStream();
    await board.ping();
    assert.equal(await sketch.push("btn", 1), "push 0");
  },

  async "a categorical stream becomes labelled markers"() {
    const { sketch, board, packets } = await connected(fullBinary, "io");
    board.startStream();
    await board.ping();
    await sketch.push("btn", 1);
    await sketch.push("btn", 0);
    await until(() => packets.length === 2, "two packets");
    assert.deepEqual(packets.map((p) => Array.from(p.data)), [[2], [1]]); // codes start at 1
    assert.deepEqual(packets.map((p) => p.labels), [["pressed"], ["released"]]);
  },

  async "a categorical stream declared with channels and a rate still reads correctly"() {
    const { sketch, board, packets } = await connected(fullBinary, "cat");
    assert.equal(board.sources[0].channels, 1);
    board.startStream();
    await board.ping();
    await sketch.push("btn", 1);
    await until(() => packets.length === 1, "a packet");
    assert.deepEqual(packets[0].labels, ["pressed"]);
    assert.equal(board.protocol.stats.badPayload, 0);
  },

  async "the largest sensor frames decode at both frame sizes"() {
    for (const [binary, perFrame] of [[fullBinary, 120], [avrBinary, 16]] as const) {
      const { sketch, board, packets, transport } = await connected(binary, "fast");
      board.startStream();
      await board.ping();
      await sketch.cmd("step 200"); // 5000 Hz
      await sketch.push("s", ...Array.from({ length: perFrame * 2 }, (_, i) => i - 8));
      await until(() => packets.length === 2, "two packets");
      assert.deepEqual(Array.from(packets[0].data).slice(0, 3), [-8, -7, -6]);
      assert.equal(packets[0].data.length, perFrame);
      assert.equal(framesDropped(transport), 0);
    }
  },

  async "actuators receive quantised values"() {
    const { sketch, board } = await connected(fullBinary, "io");
    board.write("led", [1, 2, 300]); // clamped to uint8
    board.write("servo", 96); // (96 - 90) / 0.1
    await board.ping();
    assert.deepEqual(await sketch.read("led", 3), [1, 2, 255]);
    assert.deepEqual(await sketch.read("servo", 1), [60]);
    assert.equal(await sketch.dropped(), 0);
  },

  async "a long write is split to fit a small board's frames"() {
    const { sketch, board } = await connected(avrBinary, "io");
    board.write("led", Array.from({ length: 100 }, (_, i) => i + 1));
    await board.ping();
    assert.equal(await sketch.dropped(), 0);
    assert.equal(await sketch.cmd("avail led"), "avail 32");
    assert.deepEqual(await sketch.read("led", 2), [69, 70]); // the newest 32 of 100
  },

  async "an overflowing multi-channel actuator stays aligned"() {
    const { sketch, board } = await connected(avrBinary, "rgb");
    board.write("rgb", Array.from({ length: 40 }, (_, i) => [i * 3, i * 3 + 1, i * 3 + 2]).flat());
    await board.ping();
    assert.equal(await sketch.dropped(), 0);
    assert.equal(await sketch.cmd("avail rgb"), "avail 30");
    assert.deepEqual(await sketch.read("rgb", 3), [90, 91, 92]); // the newest 10 of 40
  },

  async "ping returns the board's clock"() {
    const { sketch, board } = await connected(fullBinary, "io");
    await sketch.cmd("time 5");
    const { deviceTime } = await board.ping();
    assert.equal(deviceTime, 5);
  },

  async "disconnecting stops the board"() {
    const { sketch, board, transport } = await connected(fullBinary, "io");
    board.startStream();
    await board.ping();
    assert.equal(await sketch.streaming(), true);
    await board.disconnect();
    await transport.closed;
    assert.equal(await sketch.streaming(), false);
  },

  async "a new session on a board that was not reset starts from hello"() {
    const first = await connected(fullBinary, "io");
    first.board.startStream();
    await first.board.ping();

    // The link goes away with no `stop`, so the board carries on streaming.
    first.transport.close();
    await first.transport.closed;
    assert.equal(await first.sketch.streaming(), true);

    const second = attach(first.sketch);
    await second.board.connect();
    assert.equal(await first.sketch.streaming(), false, "hello should reset the board to idle");
    assert.deepEqual(second.board.sinks.map((s) => s.name), ["led", "servo"]);
  },

  // Over Bluetooth Low Energy: YQBleStream compiled against the mock radio, and
  // yq-data's BluetoothTransport. MTU 23 is the smallest there is, 185 is what a
  // desktop often negotiates, and 247 fits this library's largest frame whole.
  ...Object.fromEntries(
    [23, 185, 247].map((mtu) => [
      `Bluetooth at MTU ${mtu}: describes itself, streams and takes writes`,
      async () => {
        const { sketch, board, packets, transport } = attachBle(mtu);
        await board.connect();
        assert.deepEqual(board.sources.map((s) => s.name), ["pot", "wave"]);
        assert.deepEqual(board.sinks.map((s) => s.name), ["led"]);
        assert.equal(board.protocol.board!.id, "esp32-1");

        board.startStream();
        await board.ping();

        // Enough to fill a whole frame, which spans several notifications at 23.
        const expected = Array.from({ length: 90 }, (_, i) => i - 45);
        for (let i = 0; i < 30; i++) {
          await sketch.run(`push wave ${expected.slice(i * 3, i * 3 + 3).join(" ")}`);
        }
        await until(() => packets.length === 1, "a full frame");
        close(packets[0].data, expected);

        board.write("led", 200);
        await board.ping();
        assert.deepEqual(await sketch.read("led", 1), [200]);

        assert.equal(framesDropped(transport), 0);
        assert.equal(await sketch.cmd("truncated"), "truncated 0");
      },
    ])
  ),

  async "Bluetooth: a lost link idles the board, and connect() starts over"() {
    const { sketch, board, packets, transport } = attachBle(23);
    await board.connect();
    board.startStream();
    await board.ping();
    assert.equal(await sketch.streaming(), true);

    sketch.device.drop();
    assert.equal(transport.isOpen, false);
    assert.equal(board.isConnected, false);
    await until(() => !transport.isOpen, "the link to close");
    assert.equal(await sketch.streaming(), false);

    await board.connect();
    board.startStream();
    await board.ping();
    assert.equal(await sketch.streaming(), true);

    await sketch.run("push pot 1000");
    await sketch.run("flush");
    await until(() => packets.length === 1, "a packet after reconnecting");
    assert.equal(framesDropped(transport), 0);
  },

  async "Bluetooth: disconnecting tells the board to stop, and it can come back"() {
    const { sketch, board, transport } = attachBle(23);
    await board.connect();
    board.startStream();
    await board.ping();

    await board.disconnect();
    await transport.closed;
    assert.equal(await sketch.streaming(), false);

    const again = new BluetoothTransport(transport.device);
    const second = new ArduinoReceiver(again);
    await second.connect();
    assert.deepEqual(second.sinks.map((s) => s.name), ["led"]);
    await second.disconnect();
    await again.closed;
  },
};

async function main() {
  for (const [name, check] of Object.entries(checks)) {
    let error: string | null = null;
    try {
      await check();
    } catch (e) {
      error = e instanceof Error ? e.stack ?? e.message : String(e);
    }
    // Two rigs may share a sketch, so it closes only once both have let go of it.
    const rigs = open.splice(0);
    for (const rig of rigs) {
      await rig.board.disconnect().catch(() => {});
      await rig.transport.closed;
    }
    for (const rig of rigs) rig.sketch.close();
    console.log(JSON.stringify({ name, error }));
  }
  process.exit(0);
}

void main();
