// The Podrace room server as a Cloudflare Worker: pairs two launchers by room code and passes their
// messages along, exactly as podrace-server (Launcher/server) does. It holds no state beyond open
// connections and never sees game inputs. The protocol is Launcher/proto/src/lib.rs.
//
// One Durable Object holds every room, so a hello can name any room. Its sockets use the
// hibernation API: the object sleeps between messages and each socket keeps its member in its
// attachment, from which the rooms are rebuilt on waking.

import { DurableObject } from "cloudflare:workers";
import { handleShaders, type ShadersEnv } from "./shaders";

export { Shaders } from "./shaders";

const PROTOCOL = 1;
const MAX_MESSAGE = 64 * 1024;
const MAX_CODES_INI = 48 * 1024;
const MAX_CODE_NAMES = 64;
const MAX_CODE_NAME_CHARS = 80;
const MAX_MODS = 64;
const MAX_MOD_CHARS = 80;
const MOD_KEY = /^[a-z0-9:-]{1,64}$/;
const CODE_ALPHABET = "ABCDEFGHJKLMNPQRSTUVWXYZ";
const CODE_LEN = 4;
const HELLO_TIMEOUT_MS = 10_000;
const MAX_CONNECTIONS = 2_000;
const MAX_CHAT = 300;
/** SEAT_HOLD_SECS (podrace-proto): how long a seat dropped mid-run waits for its player. */
const SEAT_HOLD_MS = 120_000;
/** Signals kept for a dropped player, passed on when they're back. */
const MAX_HELD_SIGNALS = 64;
const SEAT_GONE = "The room server no longer holds your seat.";
const utf8 = new TextEncoder();

/** Whether `text` encodes to more than `max` UTF-8 bytes, without allocating on the common path. */
function exceedsUtf8Bytes(text: string, max: number): boolean {
  if (text.length > max) return true;
  if (text.length * 3 <= max) return false;
  return utf8.encode(text).length > max;
}

interface Env extends ShadersEnv {
  ROOMS: DurableObjectNamespace<Rooms>;
}

interface PlayerInfo {
  name: string;
  version: string;
  game: string | null;
  revision: number | null;
  codes: string | null;
  /** LINK_COMPAT (podrace-proto); null from launchers before 0.1.5. */
  link: number | null;
  player_ports: boolean;
  room_settings: boolean;
  /** The mods this player's Podrace has, "id:hash"; null from launchers before 0.9.0. */
  mods: string[] | null;
}

interface RoomMod {
  id: string;
  name: string;
  version: string;
  hash: string;
}

interface RoomSettings {
  pause_rollback_on_dropout: boolean;
  dual_core: boolean;
  fast_loads: boolean;
  /** Only launchers up to 0.8.0 send and read this. */
  room_timer: boolean;
  codes_ini: string | null;
  code_names: string[];
  spectator: boolean;
  nametags: boolean;
  baby_menu: boolean;
  /** The mods that both games run, as the host picked them. */
  mods: RoomMod[];
}

/** A socket's state, kept in its attachment through hibernation. */
interface Member {
  opened: number;
  /** Set once the hello has seated the socket in a room. */
  code?: string;
  seat?: 0 | 1;
  id?: string;
  player?: PlayerInfo;
  /** Takes the seat back after a dropped connection (`hello.resume`). */
  token?: string;
  ready?: boolean;
  swapped?: boolean;
  running?: boolean;
}

type Seated = Required<Omit<Member, "swapped" | "running">> & Pick<Member, "swapped" | "running">;

/** A seat whose connection dropped mid-run, held for SEAT_HOLD_MS; kept in storage. */
interface Away {
  code: string;
  seat: 0 | 1;
  id: string;
  player: PlayerInfo;
  token: string;
  swapped: boolean;
  until: number;
  signals: unknown[];
}

type ClientMsg =
  | { t: "hello"; protocol: number; room: string | null; player: PlayerInfo; resume: string | null }
  | { t: "ready"; ready: boolean; swapped: boolean }
  | { t: "set_player_ports"; swapped: boolean }
  | { t: "set_room_settings"; settings: RoomSettings }
  | { t: "start"; delay: number; swapped: boolean }
  | { t: "ended"; reason: string }
  | { t: "signal"; data: unknown }
  | { t: "chat"; text: string };
type ServerMsg =
  | { t: "joined"; room: string; seat: number; id: string; player_ports: boolean; room_settings: boolean; fast_loads_supported: boolean; resume: string }
  | { t: "peer"; seat: number; id: string; player: PlayerInfo }
  | { t: "peer_left" }
  | { t: "peer_away" }
  | { t: "peer_back" }
  | { t: "player_ports"; swapped: boolean }
  | { t: "room_settings"; settings: RoomSettings }
  | { t: "peer_ready"; ready: boolean }
  | { t: "start"; delay: number; run: string; swapped: boolean; fast_loads: boolean }
  | { t: "peer_ended"; reason: string }
  | { t: "signal"; data: unknown }
  | { t: "chat"; text: string }
  | { t: "error"; message: string };

export default {
  async fetch(request: Request, env: Env): Promise<Response> {
    const shaders = await handleShaders(request, env);
    if (shaders) return shaders;
    if (request.headers.get("Upgrade")?.toLowerCase() !== "websocket") {
      return new Response(
        "This is a Podrace room server. Enter its address in the Podrace launcher under Room server.\n",
        { headers: { "content-type": "text/plain; charset=utf-8" } },
      );
    }
    return env.ROOMS.getByName("rooms").fetch(request);
  },
} satisfies ExportedHandler<Env>;

export class Rooms extends DurableObject<Env> {
  /** Room code to its seats; rebuilt from the sockets' attachments whenever the object wakes. */
  private rooms = new Map<string, [WebSocket | null, WebSocket | null]>();
  /** Held seats by awayKey; loaded from storage whenever the object wakes. */
  private away = new Map<string, Away>();

  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    for (const ws of ctx.getWebSockets()) {
      const m = member(ws);
      if (m.code === undefined || m.seat === undefined) continue;
      const seats = this.rooms.get(m.code) ?? [null, null];
      seats[m.seat] = ws;
      this.rooms.set(m.code, seats);
    }
    ctx.blockConcurrencyWhile(async () => {
      for (const [key, away] of await ctx.storage.list<Away>({ prefix: "away:" })) {
        this.away.set(key, away);
        if (!this.rooms.has(away.code)) this.rooms.set(away.code, [null, null]);
      }
    });
  }

  /** Wakes the object by `at`, unless an alarm is already due sooner. */
  private async alarmBy(at: number): Promise<void> {
    const set = await this.ctx.storage.getAlarm();
    if (set === null || set > at) await this.ctx.storage.setAlarm(at);
  }

  async fetch(_request: Request): Promise<Response> {
    if (this.ctx.getWebSockets().length >= MAX_CONNECTIONS) {
      return new Response("The room server is full.", { status: 503 });
    }
    const pair = new WebSocketPair();
    const ws = pair[1];
    this.ctx.acceptWebSocket(ws);
    ws.serializeAttachment({ opened: Date.now() } satisfies Member);
    await this.alarmBy(Date.now() + HELLO_TIMEOUT_MS);
    return new Response(null, { status: 101, webSocket: pair[0] });
  }

  /** Refuses sockets that sent no hello in time, and gives up seats held too long. */
  async alarm(): Promise<void> {
    const now = Date.now();
    let next = Infinity;
    for (const ws of this.ctx.getWebSockets()) {
      const m = member(ws);
      if (m.code !== undefined) continue;
      const due = m.opened + HELLO_TIMEOUT_MS;
      if (due <= now) refuse(ws, "No hello in time.");
      else next = Math.min(next, due);
    }
    for (const [key, away] of [...this.away]) {
      if (away.until > now) {
        next = Math.min(next, away.until);
        continue;
      }
      this.away.delete(key);
      await this.ctx.storage.delete(key);
      console.log(`${away.id} didn't come back to room ${away.code}`);
      await this.freeSeat(away.code, away.seat);
    }
    if (next !== Infinity) await this.ctx.storage.setAlarm(next);
  }

  async webSocketMessage(ws: WebSocket, message: string | ArrayBuffer): Promise<void> {
    const m = member(ws);
    if (typeof message !== "string" || exceedsUtf8Bytes(message, MAX_MESSAGE)) {
      return this.drop(ws, 1009);
    }
    const msg = parse(message);
    if (msg === null) return this.drop(ws, 1003);
    if (m.code === undefined) {
      if (msg.t !== "hello") return this.drop(ws, 1008);
      return await this.hello(ws, msg);
    }
    await this.onMessage(m as Seated, msg);
  }

  async webSocketClose(ws: WebSocket): Promise<void> {
    await this.drop(ws, 1000);
  }

  async webSocketError(ws: WebSocket): Promise<void> {
    await this.drop(ws, 1011);
  }

  private async hello(ws: WebSocket, hello: Extract<ClientMsg, { t: "hello" }>): Promise<void> {
    if (hello.protocol !== PROTOCOL) {
      return refuse(
        ws,
        `This room server speaks protocol ${PROTOCOL}, your launcher ${hello.protocol}: update Podrace.`,
      );
    }
    // The name as podrace-server cuts it; the other fields bounded so the attachment stays small.
    const player: PlayerInfo = {
      name: chars(hello.player.name, 24),
      version: chars(hello.player.version, 64),
      game: hello.player.game === null ? null : chars(hello.player.game, 64),
      revision: hello.player.revision,
      codes: hello.player.codes === null ? null : chars(hello.player.codes, 64),
      link: hello.player.link,
      player_ports: hello.player.player_ports,
      room_settings: hello.player.room_settings,
      mods: hello.player.mods === null ? null : hello.player.mods.filter((m) => MOD_KEY.test(m)).slice(0, MAX_MODS),
    };

    if (hello.room !== null && hello.resume !== null) return this.rejoin(ws, hello.room, hello.resume, player);

    let code: string;
    if (hello.room === null) {
      do code = randomString(CODE_ALPHABET, CODE_LEN);
      while (this.rooms.has(code));
      this.rooms.set(code, [null, null]);
    } else {
      const normal = normalizeCode(hello.room);
      if (normal === null) return refuse(ws, "That isn't a room code.");
      code = normal;
      if (!this.rooms.has(code)) {
        return refuse(ws, `There is no room ${code}. Check the code with the host.`);
      }
    }
    const seats = this.rooms.get(code)!;
    const free = (i: 0 | 1) => seats[i] === null && !this.away.has(awayKey(code, i));
    const seat = free(0) ? 0 : free(1) ? 1 : null;
    if (seat === null) return refuse(ws, `Room ${code} is full.`);

    const id = randomString("0123456789abcdef", 16);
    const token = randomString("0123456789abcdef", 32);
    send(ws, { t: "joined", room: code, seat, id, player_ports: true, room_settings: true, fast_loads_supported: true, resume: token });
    const otherWs = seats[1 - seat];
    if (otherWs) {
      const other = member(otherWs) as Seated;
      send(ws, { t: "peer", seat: other.seat, id: other.id, player: other.player });
      const storedSettings = await this.ctx.storage.get<RoomSettings>(settingsKey(code));
      if (storedSettings) send(ws, { t: "room_settings", settings: storedSettings });
      if (other.ready) send(ws, { t: "peer_ready", ready: true });
      send(otherWs, { t: "peer", seat, id, player });
    }
    seats[seat] = ws;
    ws.serializeAttachment({ opened: member(ws).opened, code, seat, id, player, token, ready: false } satisfies Member);
    console.log(`${id} in room ${code} seat ${seat}`);
  }

  /** Takes a seat back with the token the join gave: one held after a dropped connection, or one
   * whose old connection hasn't closed yet (it's replaced). The other player hears `peer_back`. */
  private async rejoin(ws: WebSocket, room: string, token: string, player: PlayerInfo): Promise<void> {
    const code = normalizeCode(room);
    const seats = code === null ? undefined : this.rooms.get(code);
    if (code === null || !seats) return refuse(ws, SEAT_GONE);
    const seat = ([0, 1] as const).find(
      (i) => this.away.get(awayKey(code, i))?.token === token || (seats[i] !== null && member(seats[i]!).token === token),
    );
    if (seat === undefined) return refuse(ws, SEAT_GONE);

    const otherWs = seats[1 - seat];
    const otherAway = this.away.get(awayKey(code, 1 - seat));
    const away = this.away.get(awayKey(code, seat));
    let id: string, swapped: boolean, running: boolean, signals: unknown[];
    if (away) {
      this.away.delete(awayKey(code, seat));
      await this.ctx.storage.delete(awayKey(code, seat));
      ({ id, swapped, signals } = away);
      running = otherWs ? member(otherWs).running === true : true;
    } else {
      const oldWs = seats[seat]!;
      const old = member(oldWs);
      ({ id } = old as Seated);
      swapped = old.swapped ?? false;
      running = old.running ?? false;
      signals = [];
      // Unseated first, so its close doesn't give up the seat.
      oldWs.serializeAttachment({ opened: old.opened } satisfies Member);
      close(oldWs, 1000, "");
    }

    send(ws, { t: "joined", room: code, seat, id, player_ports: true, room_settings: true, fast_loads_supported: true, resume: token });
    if (otherWs) {
      const other = member(otherWs) as Seated;
      send(ws, { t: "peer", seat: other.seat, id: other.id, player: other.player });
    } else if (otherAway) {
      send(ws, { t: "peer", seat: otherAway.seat, id: otherAway.id, player: otherAway.player });
    }
    for (const data of signals) send(ws, { t: "signal", data });
    if (otherWs) send(otherWs, { t: "peer_back" });
    seats[seat] = ws;
    ws.serializeAttachment({ opened: member(ws).opened, code, seat, id, player, token, ready: false, swapped, running } satisfies Member);
    console.log(`${id} back in room ${code} seat ${seat}`);
  }

  private async onMessage(me: Seated, msg: ClientMsg): Promise<void> {
    const seats = this.rooms.get(me.code);
    if (!seats) return;
    const meWs = seats[me.seat];
    const otherWs = seats[1 - me.seat];
    const toOther = (out: ServerMsg) => {
      if (otherWs) send(otherWs, out);
    };
    switch (msg.t) {
      case "hello":
        return;
      case "set_player_ports": {
        if (me.seat !== 0 || me.running || msg.swapped === (me.swapped ?? false) || !meWs || !otherWs ||
            !me.player.player_ports || !member(otherWs).player?.player_ports) return;
        for (const ws of [meWs, otherWs]) {
          ws.serializeAttachment({ ...member(ws), ready: false, swapped: msg.swapped });
          send(ws, { t: "player_ports", swapped: msg.swapped });
        }
        return;
      }
      case "set_room_settings": {
        if (me.seat !== 0 || me.running) return;
        const settings = sanitizeRoomSettings(msg.settings);
        const prev = await this.ctx.storage.get<RoomSettings>(settingsKey(me.code));
        const changed = prev === undefined || JSON.stringify(prev) !== JSON.stringify(settings);
        await this.ctx.storage.put(settingsKey(me.code), settings);
        if (changed) {
          for (const ws of seats) {
            if (!ws) continue;
            ws.serializeAttachment({ ...member(ws), ready: false });
            send(ws, { t: "room_settings", settings });
          }
        }
        return;
      }
      case "ready":
        if (me.running || msg.swapped !== (me.swapped ?? false)) return;
        if (meWs) setReady(meWs, msg.ready);
        return toOther({ t: "peer_ready", ready: msg.ready });
      case "start": {
        const ready = seats.every((ws) => ws !== null && member(ws).ready === true);
        if (me.seat !== 0 || !ready || me.running || msg.swapped !== (me.swapped ?? false)) {
          if (meWs) send(meWs, { t: "error", message: "Both players must be in the room and ready." });
          return;
        }
        const hostPlayer = member(seats[0]!).player;
        const guestPlayer = member(seats[1]!).player;
        if (hostPlayer && guestPlayer && !sameGame(hostPlayer, guestPlayer)) {
          const message = isPc(hostPlayer) !== isPc(guestPlayer)
            ? "Both players must run the same game (GameCube vs PC)."
            : "Both players must run the same game.";
          if (meWs) send(meWs, { t: "error", message });
          return;
        }
        const settings = await this.ctx.storage.get<RoomSettings>(settingsKey(me.code));
        const start: ServerMsg = {
          t: "start",
          // 0 is adaptive.
          delay: Math.min(msg.delay, 6),
          swapped: msg.swapped,
          run: randomString("0123456789abcdef", 16),
          fast_loads: settings?.fast_loads === true,
        };
        for (const ws of seats) {
          if (!ws) continue;
          ws.serializeAttachment({ ...member(ws), ready: false, running: true });
          send(ws, start);
        }
        return;
      }
      case "ended":
        for (const ws of seats) {
          if (ws) ws.serializeAttachment({ ...member(ws), running: false });
        }
        return toOther({ t: "peer_ended", reason: chars(msg.reason, 200) });
      case "signal": {
        // A dropped player gets the signals they missed when they're back.
        const away = this.away.get(awayKey(me.code, 1 - me.seat));
        if (!away) return toOther({ t: "signal", data: msg.data });
        if (away.signals.length < MAX_HELD_SIGNALS) {
          away.signals.push(msg.data);
          await this.ctx.storage.put(awayKey(me.code, away.seat), away);
        }
        return;
      }
      case "chat": {
        const text = chars(msg.text, MAX_CHAT);
        if (text.trim() !== "") toOther({ t: "chat", text });
        return;
      }
    }
  }

  /** Closes a socket (podrace-server's `leave`). Mid-run its seat is held for SEAT_HOLD_MS: the
   * game's own link carries the run, and the launcher comes back with `hello.resume`. */
  private async drop(ws: WebSocket, code: number): Promise<void> {
    const m = member(ws);
    close(ws, code, "");
    if (m.code === undefined || m.seat === undefined) return;
    ws.serializeAttachment({ opened: m.opened } satisfies Member);
    const seats = this.rooms.get(m.code);
    if (!seats || seats[m.seat] !== ws) return;
    seats[m.seat] = null;
    if (m.running && m.token !== undefined && m.id !== undefined && m.player !== undefined) {
      const away: Away = {
        code: m.code,
        seat: m.seat,
        id: m.id,
        player: m.player,
        token: m.token,
        swapped: m.swapped ?? false,
        until: Date.now() + SEAT_HOLD_MS,
        signals: [],
      };
      this.away.set(awayKey(m.code, m.seat), away);
      await this.ctx.storage.put(awayKey(m.code, m.seat), away);
      await this.alarmBy(away.until);
      const otherWs = seats[1 - m.seat];
      if (otherWs) send(otherWs, { t: "peer_away" });
      console.log(`${m.id} dropped from room ${m.code}; holding the seat`);
      return;
    }
    await this.freeSeat(m.code, m.seat);
    console.log(`${m.id} left room ${m.code}`);
  }

  /** The seat is empty: the other player hears `peer_left`, and an empty room goes. */
  private async freeSeat(code: string, seat: 0 | 1): Promise<void> {
    const seats = this.rooms.get(code);
    if (!seats) return;
    if (seat === 0) await this.ctx.storage.delete(settingsKey(code));
    const otherWs = seats[1 - seat];
    if (otherWs) {
      otherWs.serializeAttachment({ ...member(otherWs), ready: false, swapped: false, running: false });
      send(otherWs, { t: "peer_left" });
    } else if (!this.away.has(awayKey(code, 1 - seat))) {
      await this.ctx.storage.delete(settingsKey(code));
      this.rooms.delete(code);
    }
  }
}

function isPc(player: PlayerInfo): boolean {
  return player.game !== null && player.game.startsWith("pc-");
}

function sameGame(a: PlayerInfo, b: PlayerInfo): boolean {
  if (a.game !== null && b.game !== null) return a.game === b.game;
  if (a.game === null && b.game === null) return true;
  return !isPc(a) && !isPc(b);
}

function awayKey(code: string, seat: number): string {
  return `away:${code}:${seat}`;
}

function settingsKey(code: string): string {
  return `settings:${code}`;
}

function sanitizeRoomSettings(settings: RoomSettings): RoomSettings {
  const codes_ini =
    settings.codes_ini === null || settings.codes_ini.trim() === ""
      ? null
      : chars(settings.codes_ini, MAX_CODES_INI);
  const code_names = codes_ini === null
    ? []
    : settings.code_names
        .slice(0, MAX_CODE_NAMES)
        .map((n) => chars(n.trim(), MAX_CODE_NAME_CHARS))
        .filter((n) => n !== "");
  return {
    pause_rollback_on_dropout: settings.pause_rollback_on_dropout,
    dual_core: settings.dual_core,
    fast_loads: settings.fast_loads === true,
    room_timer: settings.room_timer,
    codes_ini,
    code_names,
    spectator: settings.spectator === true,
    nametags: settings.nametags !== false,
    baby_menu: settings.baby_menu === true,
    mods: settings.mods.slice(0, MAX_MODS).map((m) => ({
      id: chars(m.id, MAX_MOD_CHARS),
      name: chars(m.name, MAX_MOD_CHARS),
      version: chars(m.version, MAX_MOD_CHARS),
      hash: chars(m.hash, MAX_MOD_CHARS),
    })),
  };
}

function member(ws: WebSocket): Member {
  return (ws.deserializeAttachment() as Member | null) ?? { opened: 0 };
}

function setReady(ws: WebSocket, ready: boolean): void {
  ws.serializeAttachment({ ...member(ws), ready });
}

function send(ws: WebSocket, msg: ServerMsg): void {
  try {
    ws.send(JSON.stringify(msg));
  } catch {
    // Already closing: its close event gives up the seat.
  }
}

function close(ws: WebSocket, code: number, reason: string): void {
  try {
    ws.close(code, reason);
  } catch {
    // Already closed.
  }
}

/** Sends an error and closes, as podrace-server refuses a hello. */
function refuse(ws: WebSocket, message: string): void {
  send(ws, { t: "error", message });
  close(ws, 1000, "");
}

/** The first `n` characters (code points, as Rust's `chars().take(n)`). */
function chars(text: string, n: number): string {
  return Array.from(text).slice(0, n).join("");
}

function randomString(alphabet: string, len: number): string {
  const bytes = crypto.getRandomValues(new Uint8Array(len));
  // 256 is a multiple of 16 but not 24: redraw the few bytes that would skew the room codes.
  const limit = 256 - (256 % alphabet.length);
  let out = "";
  for (let i = 0; i < len; i++) {
    let b = bytes[i];
    while (b >= limit) b = crypto.getRandomValues(new Uint8Array(1))[0];
    out += alphabet[b % alphabet.length];
  }
  return out;
}

/** A room code as typed: upper case, spaces and dashes dropped; null unless it is a valid code. */
function normalizeCode(text: string): string | null {
  const code = Array.from(text)
    .filter((c) => !/\s/u.test(c) && c !== "-")
    .map((c) => (c >= "a" && c <= "z" ? c.toUpperCase() : c))
    .join("");
  return code.length === CODE_LEN && Array.from(code).every((c) => CODE_ALPHABET.includes(c)) ? code : null;
}

// Parsing, as strict as serde is about the fields podrace-server reads.

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === "object" && v !== null && !Array.isArray(v);
const isStr = (v: unknown): v is string => typeof v === "string";
const isStrs = (v: unknown): v is string[] => Array.isArray(v) && v.every(isStr);
const isUint = (v: unknown, max: number): v is number => Number.isInteger(v) && (v as number) >= 0 && (v as number) <= max;
const opt = <T>(v: unknown, check: (v: unknown) => v is T): T | null | undefined =>
  v === undefined || v === null ? null : check(v) ? v : undefined;

/** Text left out is empty, as in podrace-proto. */
function roomMods(v: unknown): RoomMod[] | null {
  if (!Array.isArray(v)) return null;
  const mods: RoomMod[] = [];
  for (const m of v) {
    if (!isObj(m)) return null;
    const { id = "", name = "", version = "", hash = "" } = m;
    if (!isStr(id) || !isStr(name) || !isStr(version) || !isStr(hash)) return null;
    mods.push({ id, name, version, hash });
  }
  return mods;
}

function parse(text: string): ClientMsg | null {
  let v: unknown;
  try {
    v = JSON.parse(text);
  } catch {
    return null;
  }
  if (!isObj(v)) return null;
  switch (v.t) {
    case "hello": {
      const p = v.player;
      if (!isUint(v.protocol, 0xffff_ffff) || !isObj(p) || !isStr(p.name) || !isStr(p.version)) return null;
      const room = opt(v.room, isStr);
      const game = opt(p.game, isStr);
      const revision = opt(p.revision, (r): r is number => isUint(r, 255));
      const codes = opt(p.codes, isStr);
      const link = opt(p.link, (l): l is number => isUint(l, 0xffff_ffff));
      const resume = opt(v.resume, isStr);
      const mods = opt(p.mods, isStrs);
      if (p.player_ports !== undefined && typeof p.player_ports !== "boolean") return null;
      if (p.room_settings !== undefined && typeof p.room_settings !== "boolean") return null;
      if (room === undefined || game === undefined || revision === undefined || codes === undefined || link === undefined ||
          resume === undefined || mods === undefined)
        return null;
      return {
        t: "hello",
        protocol: v.protocol,
        room,
        resume,
        player: {
          name: p.name,
          version: p.version,
          game,
          revision,
          codes,
          link,
          player_ports: p.player_ports ?? false,
          room_settings: p.room_settings ?? false,
          mods,
        },
      };
    }
    case "set_player_ports":
      return typeof v.swapped === "boolean" ? { t: "set_player_ports", swapped: v.swapped } : null;
    case "set_room_settings": {
      const s = v.settings;
      if (!isObj(s)) return null;
      const pause = s.pause_rollback_on_dropout === undefined ? true : s.pause_rollback_on_dropout;
      const dual = s.dual_core === undefined ? false : s.dual_core;
      const fast_loads = s.fast_loads === undefined ? false : s.fast_loads;
      const room_timer = s.room_timer === undefined ? false : s.room_timer;
      const codes_ini = opt(s.codes_ini, isStr);
      const code_names = s.code_names === undefined ? [] : s.code_names;
      const spectator = s.spectator === undefined ? false : s.spectator;
      const nametags = s.nametags === undefined ? true : s.nametags;
      const baby_menu = s.baby_menu === undefined ? false : s.baby_menu;
      const mods = s.mods === undefined ? [] : roomMods(s.mods);
      if (
        typeof pause !== "boolean" ||
        typeof spectator !== "boolean" ||
        typeof nametags !== "boolean" ||
        typeof baby_menu !== "boolean" ||
        typeof dual !== "boolean" ||
        typeof fast_loads !== "boolean" ||
        typeof room_timer !== "boolean" ||
        codes_ini === undefined
      )
        return null;
      if (!isStrs(code_names) || mods === null) return null;
      return {
        t: "set_room_settings",
        settings: {
          pause_rollback_on_dropout: pause,
          dual_core: dual,
          fast_loads,
          room_timer,
          codes_ini,
          code_names,
          spectator,
          nametags,
          baby_menu,
          mods,
        },
      };
    }
    case "ready":
      return typeof v.ready === "boolean" && (v.swapped === undefined || typeof v.swapped === "boolean")
        ? { t: "ready", ready: v.ready, swapped: v.swapped ?? false } : null;
    case "start":
      return isUint(v.delay, 255) && (v.swapped === undefined || typeof v.swapped === "boolean")
        ? { t: "start", delay: v.delay, swapped: v.swapped ?? false } : null;
    case "ended":
      return isStr(v.reason) ? { t: "ended", reason: v.reason } : null;
    case "signal":
      return "data" in v ? { t: "signal", data: v.data } : null;
    case "chat":
      return isStr(v.text) ? { t: "chat", text: v.text } : null;
    default:
      return null;
  }
}
