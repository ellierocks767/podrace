// Runners' shared shader lists: launchers that opted in send the shader UIDs their games compiled,
// and every launcher fetches the ones at least MIN_CONTRIBUTORS different networks sent, then merges
// them into its game's cache (Launcher/podrace/src/shaders.rs) so runs don't stutter compiling them.
//
// Files are Dolphin's UID caches as the game writes them to User/Cache:
//   <GameID>.uidcache          "PUID", u32 version, then fixed-size records
//   <GameID>.efbcopy.uidcache  "ECPY", u32 version, u32 record size, then records
// A record is stored as its own bytes, so equal shaders from different runners are one row.
//
// The emulator doesn't check these records before compiling them, and a bad one crashes it at boot.
// So pipeline records that no game could have written are neither kept nor served, and one sender's
// records are never served on their own: a record needs MIN_CONTRIBUTORS senders, told apart by a
// hash of their IP address with a random salt the object makes for itself and never hands out (the
// address itself is never stored). Bumping SHADERS_EPOCH in wrangler.jsonc and redeploying drops
// everything gathered so far.

import { DurableObject } from "cloudflare:workers";

const GAMES = new Set(["GL5E4F"]);
const PUID = 0x44495550;
const ECPY = 0x59504345;
/** sizeof(SerializedGXPipelineUid) by GX_PIPELINE_UID_VERSION. */
const PIPELINE_RECORD: Record<number, number> = { 9: 566 };
const MAX_EFB_RECORD = 256;
/** Part of the ETag: raise it when validRecord changes, so launchers fetch their list again. */
const CHECK = 2;
const MIN_CONTRIBUTORS = 2;
/** Records per upload; launchers send more in several. */
const MAX_UPLOAD_RECORDS = 500;
/** Uploads one network may send in a day. */
const MAX_UPLOADS_PER_DAY = 40;
/** Records kept per file and format; past it, new records are refused (known ones still count). */
const MAX_RECORDS = 20_000;

export interface ShadersEnv {
  SHADERS: DurableObjectNamespace<Shaders>;
  /** Changing it starts the shared lists over. */
  SHADERS_EPOCH?: string;
}

interface Parsed {
  /** "GL5E4F.uidcache" or "GL5E4F.efbcopy.uidcache". */
  file: string;
  /** The header, which also names the format: records only merge with the same one. */
  header: Uint8Array;
  format: string;
  size: number;
  records: Uint8Array[];
}

function text(status: number, body: string): Response {
  return new Response(body + "\n", { status, headers: { "content-type": "text/plain; charset=utf-8" } });
}

/** The file a /shaders/<file> path names, if it's one this server keeps. */
function fileName(path: string): string | null {
  const m = /^\/shaders\/([A-Z0-9]{6})\.(uidcache|efbcopy\.uidcache)$/.exec(path);
  return m && GAMES.has(m[1]) ? `${m[1]}.${m[2]}` : null;
}

/** The header and record size a file of this kind and format starts with. */
function headerFor(file: string, format: string): { header: Uint8Array; size: number } | null {
  const efb = file.endsWith(".efbcopy.uidcache");
  const parts = format.split(":").map((p) => Number(p));
  if (parts.some((p) => !Number.isInteger(p) || p < 0 || p > 0xffffffff)) return null;
  if (efb) {
    if (parts.length !== 2 || parts[1] < 1 || parts[1] > MAX_EFB_RECORD) return null;
    const header = new Uint8Array(12);
    const view = new DataView(header.buffer);
    view.setUint32(0, ECPY, true);
    view.setUint32(4, parts[0], true);
    view.setUint32(8, parts[1], true);
    return { header, size: parts[1] };
  }
  const size = PIPELINE_RECORD[parts[0]];
  if (parts.length !== 1 || size === undefined) return null;
  const header = new Uint8Array(8);
  const view = new DataView(header.buffer);
  view.setUint32(0, PUID, true);
  view.setUint32(4, parts[0], true);
  return { header, size };
}

/**
 * Whether a record is one the game could have written; valid_pipeline in Launcher/podrace/src/shaders.rs
 * has the layout. Launchers up to 0.7.45 on Windows send that build's 636-byte records cut every 566.
 */
export function validRecord(file: string, r: Uint8Array): boolean {
  if (file.endsWith(".efbcopy.uidcache")) return true;
  const view = new DataView(r.buffer, r.byteOffset, r.byteLength);
  for (let at = 4; at < 244; at += 16) {
    if (r[at + 12] > 1 || r[at + 13] > 1) return false;
    const components = view.getUint32(at + 4, true);
    if (r[at + 12] && (view.getUint32(at, true) > 7 || components < 1 || components > 4)) return false;
  }
  const texgens = r[278] >> 4;
  if (texgens > 8 || (r[246] & 0xf) !== texgens || (r[272] & 0xf) !== texgens) return false;
  const numValues = view.getUint32(273, true);
  return numValues === 17 + 16 * ((r[279] & 0xf) + 1) || numValues === 281;
}

/** An uploaded cache file, without the records that can't be real, or why it isn't one. */
export function parseUpload(file: string, body: Uint8Array): Parsed | string {
  if (body.length < 8) return "too short";
  const view = new DataView(body.buffer, body.byteOffset, body.byteLength);
  const magic = view.getUint32(0, true);
  const version = view.getUint32(4, true);
  const efb = file.endsWith(".efbcopy.uidcache");
  let format: string;
  if (efb) {
    if (magic !== ECPY || body.length < 12) return "not an EFB copy UID cache";
    format = `${version}:${view.getUint32(8, true)}`;
  } else {
    if (magic !== PUID) return "not a pipeline UID cache";
    format = `${version}`;
  }
  const known = headerFor(file, format);
  if (!known) return `unknown format ${format}`;
  const rest = body.length - known.header.length;
  if (rest % known.size !== 0) return "a torn record";
  const count = rest / known.size;
  if (count === 0) return "no records";
  if (count > MAX_UPLOAD_RECORDS) return `more than ${MAX_UPLOAD_RECORDS} records`;
  const records: Uint8Array[] = [];
  for (let i = 0; i < count; i++) {
    const at = known.header.length + i * known.size;
    const record = body.slice(at, at + known.size);
    if (validRecord(file, record)) records.push(record);
  }
  return { file, header: known.header, format, size: known.size, records };
}

async function sha256Hex(s: string): Promise<string> {
  const digest = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(s));
  return [...new Uint8Array(digest)].map((b) => b.toString(16).padStart(2, "0")).join("");
}

/** Routes /shaders/<file> to the one Shaders object. */
export async function handleShaders(request: Request, env: ShadersEnv): Promise<Response | null> {
  const url = new URL(request.url);
  if (!url.pathname.startsWith("/shaders/")) return null;
  if (!fileName(url.pathname)) return text(404, "No such shader list.");
  return env.SHADERS.getByName("shaders").fetch(request);
}

export class Shaders extends DurableObject<ShadersEnv> {
  /** Built lists by file, format and generation, so a GET with nothing new reads no rows. */
  private built = new Map<string, { gen: number; bytes: Uint8Array }>();

  constructor(ctx: DurableObjectState, env: ShadersEnv) {
    super(ctx, env);
    ctx.storage.sql.exec(`
      CREATE TABLE IF NOT EXISTS record (
        id INTEGER PRIMARY KEY,
        epoch TEXT NOT NULL, file TEXT NOT NULL, format TEXT NOT NULL, body BLOB NOT NULL,
        senders INTEGER NOT NULL DEFAULT 0,
        UNIQUE (epoch, file, format, body));
      CREATE TABLE IF NOT EXISTS sender (record INTEGER NOT NULL, who TEXT NOT NULL,
        PRIMARY KEY (record, who)) WITHOUT ROWID;
      CREATE TABLE IF NOT EXISTS upload (who TEXT NOT NULL, day INTEGER NOT NULL,
        n INTEGER NOT NULL, PRIMARY KEY (who, day)) WITHOUT ROWID;
      CREATE TABLE IF NOT EXISTS salt (value TEXT NOT NULL);
      CREATE TABLE IF NOT EXISTS gen (epoch TEXT NOT NULL, file TEXT NOT NULL, format TEXT NOT NULL,
        n INTEGER NOT NULL, PRIMARY KEY (epoch, file, format)) WITHOUT ROWID;
    `);
  }

  /** This object's own salt for senders' addresses, made on first use. */
  private salt(): string {
    const sql = this.ctx.storage.sql;
    const row = sql.exec<{ value: string }>("SELECT value FROM salt").toArray()[0];
    if (row) return row.value;
    const value = [...crypto.getRandomValues(new Uint8Array(32))].map((b) => b.toString(16).padStart(2, "0")).join("");
    sql.exec("INSERT INTO salt (value) VALUES (?)", value);
    return value;
  }

  private get epoch(): string {
    return this.env.SHADERS_EPOCH ?? "1";
  }

  async fetch(request: Request): Promise<Response> {
    const url = new URL(request.url);
    const file = fileName(url.pathname)!;
    if (request.method === "GET") return this.list(request, file, url.searchParams.get("format") ?? "");
    if (request.method === "POST") return this.upload(request, file);
    return text(405, "GET or POST.");
  }

  private generation(file: string, format: string): number {
    const row = this.ctx.storage.sql
      .exec<{ n: number }>("SELECT n FROM gen WHERE epoch = ? AND file = ? AND format = ?", this.epoch, file, format)
      .toArray()[0];
    return row?.n ?? 0;
  }

  /** The records enough runners sent, as a cache file of the asked format. */
  private list(request: Request, file: string, format: string): Response {
    const known = headerFor(file, format);
    if (!known) return text(400, "Ask for a known ?format=.");
    const gen = this.generation(file, format);
    const etag = `"${this.epoch}-${gen}-${CHECK}"`;
    if (request.headers.get("If-None-Match") === etag) return new Response(null, { status: 304, headers: { etag } });
    const key = `${this.epoch}/${file}/${format}`;
    let built = this.built.get(key);
    if (!built || built.gen !== gen) {
      const rows = this.ctx.storage.sql
        .exec<{ body: ArrayBuffer }>(
          "SELECT body FROM record WHERE epoch = ? AND file = ? AND format = ? AND senders >= ? ORDER BY id",
          this.epoch, file, format, MIN_CONTRIBUTORS,
        )
        .toArray()
        .map((r) => new Uint8Array(r.body))
        .filter((r) => validRecord(file, r));
      const bytes = new Uint8Array(known.header.length + rows.length * known.size);
      bytes.set(known.header, 0);
      rows.forEach((r, i) => bytes.set(r, known.header.length + i * known.size));
      built = { gen, bytes };
      this.built.set(key, built);
    }
    return new Response(built.bytes, {
      headers: { "content-type": "application/octet-stream", etag, "cache-control": "no-cache" },
    });
  }

  private async upload(request: Request, file: string): Promise<Response> {
    const length = Number(request.headers.get("content-length") ?? "0");
    if (length > 12 + MAX_UPLOAD_RECORDS * 1024) return text(413, "Too big.");
    const body = new Uint8Array(await request.arrayBuffer());
    const parsed = parseUpload(file, body);
    if (typeof parsed === "string") return text(400, `Not a shader list: ${parsed}.`);

    const ip = request.headers.get("CF-Connecting-IP") ?? "";
    const who = (await sha256Hex(`${this.salt()}/${this.epoch}/${ip}`)).slice(0, 32);
    const day = Math.floor(Date.now() / 86_400_000);
    const sql = this.ctx.storage.sql;
    const result = this.ctx.storage.transactionSync(() => {
      const used = sql.exec<{ n: number }>("SELECT n FROM upload WHERE who = ? AND day = ?", who, day).toArray()[0]?.n ?? 0;
      if (used >= MAX_UPLOADS_PER_DAY) return null;
      sql.exec(
        "INSERT INTO upload (who, day, n) VALUES (?, ?, 1) ON CONFLICT (who, day) DO UPDATE SET n = n + 1",
        who, day,
      );
      sql.exec("DELETE FROM upload WHERE day < ?", day - 1);
      let stored = sql
        .exec<{ n: number }>(
          "SELECT COUNT(*) AS n FROM record WHERE epoch = ? AND file = ? AND format = ?",
          this.epoch, file, parsed.format,
        )
        .one().n;
      let added = 0;
      let served = 0;
      for (const rec of parsed.records) {
        let id = sql
          .exec<{ id: number }>(
            "SELECT id FROM record WHERE epoch = ? AND file = ? AND format = ? AND body = ?",
            this.epoch, file, parsed.format, rec,
          )
          .toArray()[0]?.id;
        if (id === undefined) {
          if (stored >= MAX_RECORDS) continue;
          id = sql
            .exec<{ id: number }>(
              "INSERT INTO record (epoch, file, format, body) VALUES (?, ?, ?, ?) RETURNING id",
              this.epoch, file, parsed.format, rec,
            )
            .one().id;
          stored++;
          added++;
        }
        const fresh = sql.exec("INSERT OR IGNORE INTO sender (record, who) VALUES (?, ?)", id, who).rowsWritten > 0;
        if (!fresh) continue;
        const senders = sql
          .exec<{ senders: number }>("UPDATE record SET senders = senders + 1 WHERE id = ? RETURNING senders", id)
          .one().senders;
        if (senders === MIN_CONTRIBUTORS) served++;
      }
      if (served > 0) {
        sql.exec(
          "INSERT INTO gen (epoch, file, format, n) VALUES (?, ?, ?, 1) ON CONFLICT (epoch, file, format) DO UPDATE SET n = n + 1",
          this.epoch, file, parsed.format,
        );
      }
      return { added, served };
    });
    if (!result) return text(429, "Enough uploads from here today.");
    return new Response(JSON.stringify({ received: parsed.records.length, ...result }), {
      headers: { "content-type": "application/json" },
    });
  }
}
