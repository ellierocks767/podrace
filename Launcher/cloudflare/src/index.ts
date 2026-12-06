// The Podrace room server as a Cloudflare Worker: pairs two launchers by room code and passes their
// messages along, exactly as podrace-server (Launcher/server) does. It holds no state beyond open
// connections and never sees game inputs. The protocol is Launcher/proto/src/lib.rs.
//
// One Durable Object holds every room, so a hello can name any room. Its sockets use the
// hibernation API: the object sleeps between messages and each socket keeps its member in its
// attachment, from which the rooms are rebuilt on waking.

import { DurableObject } from "cloudflare:workers";

const PROTOCOL = 1;
const MAX_MESSAGE = 16 * 1024;
const CODE_ALPHABET = "ABCDEFGHJKLMNPQRSTUVWXYZ";
const CODE_LEN = 4;
const HELLO_TIMEOUT_MS = 10_000;
const MAX_CONNECTIONS = 2_000;
const MAX_CHAT = 300;

interface Env {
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
}

/** A socket's state, kept in its attachment through hibernation. */
interface Member {
  opened: number;
  /** Set once the hello has seated the socket in a room. */
  code?: string;
  seat?: 0 | 1;
  id?: string;
  player?: PlayerInfo;
  ready?: boolean;
  swapped?: boolean;
  running?: boolean;
}

type Seated = Required<Omit<Member, "swapped" | "running">> & Pick<Member, "swapped" | "running">;
type ClientMsg =
  | { t: "hello"; protocol: number; room: string | null; player: PlayerInfo }
  | { t: "ready"; ready: boolean; swapped: boolean }
  | { t: "set_player_ports"; swapped: boolean }
  | { t: "start"; delay: number; swapped: boolean }
  | { t: "ended"; reason: string }
  | { t: "signal"; data: unknown }
  | { t: "chat"; text: string };
type ServerMsg =
  | { t: "joined"; room: string; seat: number; id: string; player_ports: boolean }
  | { t: "peer"; seat: number; id: string; player: PlayerInfo }
  | { t: "peer_left" }
  | { t: "player_ports"; swapped: boolean }
  | { t: "peer_ready"; ready: boolean }
  | { t: "start"; delay: number; run: string; swapped: boolean }
  | { t: "peer_ended"; reason: string }
  | { t: "signal"; data: unknown }
  | { t: "chat"; text: string }
  | { t: "error"; message: string };

export default {
  async fetch(request: Request, env: Env): Promise<Response> {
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

  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    for (const ws of ctx.getWebSockets()) {
      const m = member(ws);
      if (m.code === undefined || m.seat === undefined) continue;
      const seats = this.rooms.get(m.code) ?? [null, null];
      seats[m.seat] = ws;
      this.rooms.set(m.code, seats);
    }
  }

  async fetch(_request: Request): Promise<Response> {
    if (this.ctx.getWebSockets().length >= MAX_CONNECTIONS) {
      return new Response("The room server is full.", { status: 503 });
    }
    const pair = new WebSocketPair();
    const ws = pair[1];
    this.ctx.acceptWebSocket(ws);
    ws.serializeAttachment({ opened: Date.now() } satisfies Member);
    if ((await this.ctx.storage.getAlarm()) === null) {
      await this.ctx.storage.setAlarm(Date.now() + HELLO_TIMEOUT_MS);
    }
    return new Response(null, { status: 101, webSocket: pair[0] });
  }

  /** Refuses sockets that sent no hello in time. */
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
    if (next !== Infinity) await this.ctx.storage.setAlarm(next);
  }

  async webSocketMessage(ws: WebSocket, message: string | ArrayBuffer): Promise<void> {
    const m = member(ws);
    if (typeof message !== "string" || new TextEncoder().encode(message).length > MAX_MESSAGE) {
      return this.drop(ws, 1009);
    }
    const msg = parse(message);
    if (msg === null) return this.drop(ws, 1003);
    if (m.code === undefined) {
      if (msg.t !== "hello") return this.drop(ws, 1008);
      return this.hello(ws, msg);
    }
    this.onMessage(m as Seated, msg);
  }

  async webSocketClose(ws: WebSocket): Promise<void> {
    this.drop(ws, 1000);
  }

  async webSocketError(ws: WebSocket): Promise<void> {
    this.drop(ws, 1011);
  }

  private hello(ws: WebSocket, hello: Extract<ClientMsg, { t: "hello" }>): void {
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
    };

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
    const seat = seats[0] === null ? 0 : seats[1] === null ? 1 : null;
    if (seat === null) return refuse(ws, `Room ${code} is full.`);

    const id = randomString("0123456789abcdef", 16);
    send(ws, { t: "joined", room: code, seat, id, player_ports: true });
    const otherWs = seats[1 - seat];
    if (otherWs) {
      const other = member(otherWs) as Seated;
      send(ws, { t: "peer", seat: other.seat, id: other.id, player: other.player });
      if (other.ready) send(ws, { t: "peer_ready", ready: true });
      send(otherWs, { t: "peer", seat, id, player });
    }
    seats[seat] = ws;
    ws.serializeAttachment({ opened: member(ws).opened, code, seat, id, player, ready: false } satisfies Member);
    console.log(`${id} in room ${code} seat ${seat}`);
  }

  private onMessage(me: Seated, msg: ClientMsg): void {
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
        if (me.running || msg.swapped === (me.swapped ?? false) || !meWs || !otherWs ||
            !me.player.player_ports || !member(otherWs).player?.player_ports) return;
        for (const ws of [meWs, otherWs]) {
          ws.serializeAttachment({ ...member(ws), ready: false, swapped: msg.swapped });
          send(ws, { t: "player_ports", swapped: msg.swapped });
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
        const start: ServerMsg = {
          t: "start",
          // 0 is adaptive.
          delay: Math.min(msg.delay, 6),
          swapped: msg.swapped,
          run: randomString("0123456789abcdef", 16),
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
      case "signal":
        return toOther({ t: "signal", data: msg.data });
      case "chat": {
        const text = chars(msg.text, MAX_CHAT);
        if (text.trim() !== "") toOther({ t: "chat", text });
        return;
      }
    }
  }

  /** Closes a socket and gives up its seat (podrace-server's `leave`). */
  private drop(ws: WebSocket, code: number): void {
    const m = member(ws);
    close(ws, code, "");
    if (m.code === undefined || m.seat === undefined) return;
    ws.serializeAttachment({ opened: m.opened } satisfies Member);
    const seats = this.rooms.get(m.code);
    if (!seats || seats[m.seat] !== ws) return;
    seats[m.seat] = null;
    const otherWs = seats[1 - m.seat];
    if (otherWs) {
      otherWs.serializeAttachment({ ...member(otherWs), ready: false, swapped: false, running: false });
      send(otherWs, { t: "peer_left" });
    } else {
      this.rooms.delete(m.code);
    }
    console.log(`${m.id} left room ${m.code}`);
  }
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
const isUint = (v: unknown, max: number): v is number => Number.isInteger(v) && (v as number) >= 0 && (v as number) <= max;
const opt = <T>(v: unknown, check: (v: unknown) => v is T): T | null | undefined =>
  v === undefined || v === null ? null : check(v) ? v : undefined;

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
      if (p.player_ports !== undefined && typeof p.player_ports !== "boolean") return null;
      if (room === undefined || game === undefined || revision === undefined || codes === undefined || link === undefined)
        return null;
      return {
        t: "hello",
        protocol: v.protocol,
        room,
        player: { name: p.name, version: p.version, game, revision, codes, link, player_ports: p.player_ports ?? false },
      };
    }
    case "set_player_ports":
      return typeof v.swapped === "boolean" ? { t: "set_player_ports", swapped: v.swapped } : null;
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
