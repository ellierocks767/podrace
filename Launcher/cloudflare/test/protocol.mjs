// Drives a room server through the Podrace protocol and checks every reply. Runs against either
// server, so the Worker can be checked against podrace-server:
//   node test/protocol.mjs ws://127.0.0.1:8787    (npm run dev)
//   node test/protocol.mjs ws://127.0.0.1:47800   (podrace-server)
import assert from "node:assert/strict";

const URL = process.argv[2] ?? "ws://127.0.0.1:8787";
const player = (name, player_ports = false, room_settings = false) => ({
  name,
  player_ports,
  room_settings,
  version: "0.1.0",
  game: "GL5E4F",
  revision: 0,
  codes: "1:0123456789abcdef",
  link: 1,
  mods: ["baby-menu:0123456789abcdef"],
});

class Client {
  constructor() {
    this.inbox = [];
    this.waiters = [];
    this.closed = new Promise((resolve) => (this.onClosed = resolve));
    this.ws = new WebSocket(URL);
    this.ws.onmessage = (e) => {
      this.inbox.push(JSON.parse(e.data));
      this.waiters.splice(0).forEach((w) => w());
    };
    this.ws.onclose = (e) => {
      this.onClosed(e.code);
      this.waiters.splice(0).forEach((w) => w());
    };
  }
  open() {
    return new Promise((resolve, reject) => {
      this.ws.onopen = resolve;
      this.ws.onerror = () => reject(new Error(`can't reach ${URL}`));
    });
  }
  send(msg) {
    this.ws.send(typeof msg === "string" ? msg : JSON.stringify(msg));
  }
  async next(ms = 3000) {
    const deadline = Date.now() + ms;
    while (this.inbox.length === 0) {
      if (this.ws.readyState === WebSocket.CLOSED) throw new Error("closed while waiting for a message");
      const left = deadline - Date.now();
      if (left <= 0) throw new Error("no message");
      await new Promise((resolve) => {
        this.waiters.push(resolve);
        setTimeout(resolve, left);
      });
    }
    return this.inbox.shift();
  }
  async quiet(ms = 300) {
    await new Promise((r) => setTimeout(r, ms));
    assert.deepEqual(this.inbox, [], "unexpected message");
  }
  async closes(ms = 3000) {
    return Promise.race([this.closed, new Promise((_, rej) => setTimeout(() => rej(new Error("not closed")), ms))]);
  }
  close() {
    this.ws.close();
  }
}

async function client(hello) {
  const c = new Client();
  await c.open();
  if (hello) c.send({ t: "hello", protocol: 1, ...hello });
  return c;
}

const tests = {
  async "host, join, ready, start, run messages, leave"() {
    const a = await client({ room: null, player: player("Ellie") });
    const joined = await a.next();
    assert.equal(joined.t, "joined");
    assert.match(joined.room, /^[ABCDEFGHJKLMNPQRSTUVWXYZ]{4}$/);
    assert.equal(joined.seat, 0);
    assert.match(joined.id, /^[0-9a-f]{16}$/);
    a.send({ t: "ready", ready: true });
    await a.quiet();

    const typed = ` ${joined.room.slice(0, 2).toLowerCase()}-${joined.room.slice(2)} `;
    const b = await client({ room: typed, player: { name: "x".repeat(40), version: "0.1.0" } });
    const bj = await b.next();
    assert.match(bj.resume, /^[0-9a-f]{32}$/);
    assert.notEqual(bj.resume, joined.resume);
    assert.deepEqual({ ...bj, id: "", resume: "" }, { t: "joined", room: joined.room, seat: 1, id: "", player_ports: true, room_settings: true, fast_loads_supported: true, resume: "" });
    assert.deepEqual(await b.next(), { t: "peer", seat: 0, id: joined.id, player: player("Ellie") });
    assert.deepEqual(await b.next(), { t: "peer_ready", ready: true });
    assert.deepEqual(await a.next(), {
      t: "peer",
      seat: 1,
      id: bj.id,
      player: { name: "x".repeat(24), version: "0.1.0", game: null, revision: null, codes: null, link: null, player_ports: false, room_settings: false, mods: null },
    });

    b.send({ t: "start", delay: 2 });
    assert.deepEqual(await b.next(), { t: "error", message: "Both players must be in the room and ready." });
    a.send({ t: "start", delay: 2 });
    assert.deepEqual(await a.next(), { t: "error", message: "Both players must be in the room and ready." });
    b.send({ t: "ready", ready: true });
    assert.deepEqual(await a.next(), { t: "peer_ready", ready: true });
    a.send({ t: "start", delay: 9 });
    const sa = await a.next();
    const sb = await b.next();
    assert.equal(sa.t, "start");
    assert.equal(sa.fast_loads, false);
    assert.equal(sa.delay, 6);
    assert.match(sa.run, /^[0-9a-f]{16}$/);
    assert.deepEqual(sb, sa);
    // Starting cleared both ready flags.
    a.send({ t: "start", delay: 2 });
    assert.equal((await a.next()).t, "error");
    b.send({ t: "ended", reason: "stopped" });
    assert.deepEqual(await a.next(), { t: "peer_ended", reason: "stopped" });
    // Delay 0 (adaptive) passes through.
    a.send({ t: "ready", ready: true });
    assert.deepEqual(await b.next(), { t: "peer_ready", ready: true });
    b.send({ t: "ready", ready: true });
    assert.deepEqual(await a.next(), { t: "peer_ready", ready: true });
    a.send({ t: "start", delay: 0 });
    assert.equal((await a.next()).delay, 0);
    assert.equal((await b.next()).delay, 0);

    a.send({ t: "signal", data: { ice: ["candidate"], n: 1 } });
    assert.deepEqual(await b.next(), { t: "signal", data: { ice: ["candidate"], n: 1 } });
    b.send({ t: "chat", text: "  " });
    b.send({ t: "chat", text: "é".repeat(400) });
    assert.deepEqual(await a.next(), { t: "chat", text: "é".repeat(300) });
    b.send({ t: "ended", reason: "r".repeat(250) });
    assert.deepEqual(await a.next(), { t: "peer_ended", reason: "r".repeat(200) });
    await a.quiet();
    await b.quiet(0);

    b.close();
    assert.deepEqual(await a.next(), { t: "peer_left" });

    // The seat is free again, and ready flags were reset.
    const c = await client({ room: joined.room, player: player("Third") });
    assert.equal((await c.next()).seat, 1);
    assert.equal((await c.next()).t, "peer");
    assert.equal((await a.next()).t, "peer");
    await c.quiet();
    a.close();
    assert.deepEqual(await c.next(), { t: "peer_left" });
    // The host's seat opens to the next to join.
    const d = await client({ room: joined.room, player: player("Fourth") });
    assert.equal((await d.next()).seat, 0);
    assert.equal((await d.next()).t, "peer");
    c.close();
    d.close();
    await d.closes();
  },

  async "only the host can swap ports and start"() {
    const host = await client({ room: null, player: player("Host", true, true) });
    const { room } = await host.next();
    const guest = await client({ room, player: player("Guest", true, true) });
    assert.equal((await guest.next()).seat, 1);
    await guest.next();
    await host.next();

    host.send({ t: "ready", ready: true });
    assert.equal((await guest.next()).t, "peer_ready");
    guest.send({ t: "ready", ready: true });
    assert.equal((await host.next()).t, "peer_ready");
    // Guest cannot swap ports.
    guest.send({ t: "set_player_ports", swapped: true });
    await Promise.all([host.quiet(), guest.quiet()]);
    // Host can swap ports, which clears ready flags.
    host.send({ t: "set_player_ports", swapped: true });
    for (const c of [host, guest]) {
      assert.deepEqual(await c.next(), { t: "player_ports", swapped: true });
    }
    host.send({ t: "start", delay: 2, swapped: true });
    assert.equal((await host.next()).t, "error");
    guest.send({ t: "ready", ready: true, swapped: false });
    await host.quiet();

    host.send({ t: "ready", ready: true, swapped: true });
    assert.equal((await guest.next()).t, "peer_ready");
    guest.send({ t: "ready", ready: true, swapped: true });
    assert.equal((await host.next()).t, "peer_ready");
    guest.send({ t: "start", delay: 2, swapped: true });
    assert.equal((await guest.next()).t, "error");
    host.send({ t: "start", delay: 2, swapped: true });
    const start = await host.next();
    assert.equal(start.t, "start");
    assert.equal(start.swapped, true);
    assert.deepEqual(await guest.next(), start);

    host.send({ t: "set_player_ports", swapped: false });
    await Promise.all([host.quiet(), guest.quiet()]);
    guest.send({ t: "ended", reason: "stopped" });
    assert.equal((await host.next()).t, "peer_ended");
    host.send({ t: "set_player_ports", swapped: false });
    for (const c of [host, guest]) {
      assert.deepEqual(await c.next(), { t: "player_ports", swapped: false });
    }
    host.send({ t: "set_player_ports", swapped: true });
    for (const c of [host, guest]) {
      assert.deepEqual(await c.next(), { t: "player_ports", swapped: true });
    }

    guest.close();
    assert.equal((await host.next()).t, "peer_left");
    const old = await client({ room, player: { name: "Old", version: "0.3.5" } });
    await old.next();
    await old.next();
    await host.next();
    host.send({ t: "set_player_ports", swapped: true });
    host.send({ t: "ready", ready: true });
    assert.deepEqual(await old.next(), { t: "peer_ready", ready: true });
    old.send({ t: "ready", ready: true });
    assert.deepEqual(await host.next(), { t: "peer_ready", ready: true });
    host.send({ t: "start", delay: 2 });
    assert.equal((await host.next()).swapped, false);
    assert.equal((await old.next()).swapped, false);
    old.close();
    host.close();
  },

  async "host room settings sync to guest and reset ready"() {
    const host = await client({ room: null, player: player("Host", true, true) });
    const { room } = await host.next();
    const initial = {
      pause_rollback_on_dropout: true,
      dual_core: true,
      fast_loads: false,
      room_timer: true,
      codes_ini: "[Gecko]\n$Baby Menu\n04001234 00000001\n[Gecko_Enabled]\n$Baby Menu\n",
      code_names: ["Baby Menu"],
      spectator: true,
      nametags: false,
      baby_menu: true,
      mods: [{ id: "baby-menu", name: "Baby menu", version: "1.0", hash: "0123456789abcdef" }],
    };
    host.send({ t: "set_room_settings", settings: initial });
    assert.deepEqual(await host.next(), { t: "room_settings", settings: initial });

    // A joining guest receives the host's current settings automatically.
    const guest = await client({ room, player: player("Guest", true, true) });
    assert.equal((await guest.next()).seat, 1);
    assert.equal((await guest.next()).t, "peer");
    assert.deepEqual(await guest.next(), { t: "room_settings", settings: initial });
    assert.equal((await host.next()).t, "peer");

    // Guest cannot change room settings.
    guest.send({
      t: "set_room_settings",
      settings: { pause_rollback_on_dropout: false, dual_core: false, fast_loads: true, room_timer: false, codes_ini: null, code_names: [] },
    });
    await Promise.all([host.quiet(), guest.quiet()]);

    // Updating settings while both are ready broadcasts to both and clears ready.
    host.send({ t: "ready", ready: true });
    assert.equal((await guest.next()).t, "peer_ready");
    guest.send({ t: "ready", ready: true });
    assert.equal((await host.next()).t, "peer_ready");
    // An older launcher leaves out spectator, nametags, the Baby menu and mods: they come back
    // off, except names.
    const updated = {
      pause_rollback_on_dropout: false,
      dual_core: false,
      room_timer: false,
      codes_ini: null,
      code_names: [],
    };
    host.send({ t: "set_room_settings", settings: updated });
    const echoed = { ...updated, spectator: false, fast_loads: false, nametags: true, baby_menu: false, mods: [] };
    assert.deepEqual(await host.next(), { t: "room_settings", settings: echoed });
    assert.deepEqual(await guest.next(), { t: "room_settings", settings: echoed });
    host.send({ t: "start", delay: 0 });
    assert.equal((await host.next()).t, "error");

    host.send({ t: "ready", ready: true });
    assert.equal((await guest.next()).t, "peer_ready");
    guest.send({ t: "ready", ready: true });
    assert.equal((await host.next()).t, "peer_ready");
    const fast = { ...echoed, fast_loads: true };
    host.send({ t: "set_room_settings", settings: fast });
    assert.deepEqual(await host.next(), { t: "room_settings", settings: fast });
    assert.deepEqual(await guest.next(), { t: "room_settings", settings: fast });
    host.send({ t: "start", delay: 0 });
    assert.equal((await host.next()).t, "error");
    host.send({ t: "ready", ready: true });
    assert.equal((await guest.next()).t, "peer_ready");
    guest.send({ t: "ready", ready: true });
    assert.equal((await host.next()).t, "peer_ready");
    host.send({ t: "start", delay: 0 });
    const start = await host.next();
    assert.equal(start.t, "start");
    assert.equal(start.fast_loads, true);
    assert.deepEqual(await guest.next(), start);

    guest.close();
    host.close();
  },

  async "a seat dropped mid-run is held and taken back"() {
    const host = await client({ room: null, player: player("Host", true, true) });
    const hj = await host.next();
    const guest = await client({ room: hj.room, player: player("Guest", true, true) });
    const gj = await guest.next();
    await guest.next();
    await host.next();
    guest.send({ t: "ready", ready: true });
    assert.deepEqual(await host.next(), { t: "peer_ready", ready: true });
    host.send({ t: "ready", ready: true });
    assert.deepEqual(await guest.next(), { t: "peer_ready", ready: true });
    host.send({ t: "start", delay: 2 });
    assert.equal((await host.next()).t, "start");
    assert.equal((await guest.next()).t, "start");

    // Mid-run, a drop holds the seat: no one else gets it, and signals wait for its player.
    guest.close();
    assert.deepEqual(await host.next(), { t: "peer_away" });
    const other = await client({ room: hj.room, player: player("Other") });
    assert.deepEqual(await other.next(), { t: "error", message: `Room ${hj.room} is full.` });
    host.send({ t: "signal", data: { n: 1 } });
    host.send({ t: "signal", data: { n: 2 } });
    await new Promise((r) => setTimeout(r, 200));
    const wrong = await client({ room: hj.room, resume: "0".repeat(32), player: player("Guest", true, true) });
    assert.deepEqual(await wrong.next(), { t: "error", message: "The room server no longer holds your seat." });
    await wrong.closes();

    const back = await client({ room: hj.room, resume: gj.resume, player: player("Guest", true, true) });
    assert.deepEqual(await back.next(), { ...gj });
    assert.deepEqual(await back.next(), { t: "peer", seat: 0, id: hj.id, player: player("Host", true, true) });
    assert.deepEqual(await back.next(), { t: "signal", data: { n: 1 } });
    assert.deepEqual(await back.next(), { t: "signal", data: { n: 2 } });
    assert.deepEqual(await host.next(), { t: "peer_back" });
    host.send({ t: "signal", data: { n: 3 } });
    assert.deepEqual(await back.next(), { t: "signal", data: { n: 3 } });

    // A launcher that noticed the drop first takes over the old connection.
    const again = await client({ room: hj.room, resume: gj.resume, player: player("Guest", true, true) });
    assert.deepEqual(await again.next(), { ...gj });
    assert.equal((await again.next()).t, "peer");
    assert.deepEqual(await host.next(), { t: "peer_back" });
    await back.closes();
    await host.quiet();
    again.send({ t: "chat", text: "hi" });
    assert.deepEqual(await host.next(), { t: "chat", text: "hi" });

    // After the run, a drop gives up the seat.
    again.send({ t: "ended", reason: "done" });
    assert.deepEqual(await host.next(), { t: "peer_ended", reason: "done" });
    again.close();
    assert.deepEqual(await host.next(), { t: "peer_left" });
    host.close();
    await host.closes();
  },

  async "mixed GameCube and PC players cannot start"() {
    const pcPlayer = (name) => ({ ...player(name), game: "pc-jp-1.0", revision: null, codes: null });
    const host = await client({ room: null, player: player("GCHost") });
    const { room } = await host.next();
    const guest = await client({ room, player: pcPlayer("PCGuest") });
    await guest.next();
    await guest.next();
    await host.next();
    host.send({ t: "ready", ready: true });
    assert.equal((await guest.next()).t, "peer_ready");
    guest.send({ t: "ready", ready: true });
    assert.equal((await host.next()).t, "peer_ready");
    host.send({ t: "start", delay: 2 });
    assert.deepEqual(await host.next(), {
      t: "error",
      message: "Both players must run the same game (GameCube vs PC).",
    });
    await guest.quiet();
    guest.close();
    host.close();

    // Two PC players start cleanly.
    const pcHost = await client({ room: null, player: pcPlayer("PCHost") });
    const pcJoined = await pcHost.next();
    const pcGuest = await client({ room: pcJoined.room, player: pcPlayer("PCGuest") });
    await pcGuest.next();
    await pcGuest.next();
    await pcHost.next();
    pcHost.send({ t: "ready", ready: true });
    assert.equal((await pcGuest.next()).t, "peer_ready");
    pcGuest.send({ t: "ready", ready: true });
    assert.equal((await pcHost.next()).t, "peer_ready");
    pcHost.send({ t: "start", delay: 2 });
    const started = await pcHost.next();
    assert.equal(started.t, "start");
    assert.equal(started.delay, 2);
    assert.deepEqual(await pcGuest.next(), started);
    pcGuest.close();
    pcHost.close();
  },

  async "full room"() {
    const a = await client({ room: null, player: player("A") });
    const { room } = await a.next();
    const b = await client({ room, player: player("B") });
    await b.next();
    const c = await client({ room, player: player("C") });
    assert.deepEqual(await c.next(), { t: "error", message: `Room ${room} is full.` });
    await c.closes();
    a.close();
    b.close();
  },

  async "refusals close the connection"() {
    const bad = await client({ room: "AB1D", player: player("A") });
    assert.deepEqual(await bad.next(), { t: "error", message: "That isn't a room code." });
    await bad.closes();
    // An emptied room is gone.
    const a = await client({ room: null, player: player("A") });
    const { room } = await a.next();
    a.close();
    await a.closes();
    await new Promise((r) => setTimeout(r, 200));
    const late = await client({ room, player: player("B") });
    assert.deepEqual(await late.next(), { t: "error", message: `There is no room ${room}. Check the code with the host.` });
    await late.closes();
    const old = new Client();
    await old.open();
    old.send({ t: "hello", protocol: 2, room: null, player: player("A") });
    assert.deepEqual(await old.next(), {
      t: "error",
      message: "This room server speaks protocol 1, your launcher 2: update Podrace.",
    });
    await old.closes();
  },

  async "bad messages close the connection"() {
    const first = await client(null);
    first.send({ t: "ready", ready: true });
    await first.closes();
    const garbage = await client(null);
    garbage.send("not json");
    await garbage.closes();
    const a = await client({ room: null, player: player("A") });
    await a.next();
    a.send({ t: "chat", text: 5 });
    await a.closes();
    const big = await client({ room: null, player: player("A") });
    await big.next();
    big.send({ t: "chat", text: "x".repeat(65 * 1024) });
    await big.closes();
  },

  async "no hello in 10 seconds closes"() {
    // podrace-server just closes; the Worker says why first. A close from the Worker's alarm takes
    // about 10 s more to reach the client on Cloudflare (and never arrives under `wrangler dev`).
    const idle = await client(null);
    await idle.closes(25_000);
    assert.ok(idle.inbox.every((m) => m.t === "error"));
  },
};

let failed = 0;
for (const [name, test] of Object.entries(tests)) {
  try {
    await test();
    console.log(`ok   ${name}`);
  } catch (e) {
    failed++;
    console.log(`FAIL ${name}\n     ${e.stack.split("\n").slice(0, 3).join("\n     ")}`);
  }
}
console.log(failed ? `${failed} failed` : "all passed");
process.exit(failed ? 1 : 0);
