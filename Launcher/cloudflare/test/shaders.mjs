// Checks the shared shader lists (src/shaders.ts) against `npm run dev`:
//   node test/shaders.mjs http://127.0.0.1:8787
// Locally the Worker trusts a sent CF-Connecting-IP, so this can play two runners; Cloudflare sets
// the real one in production.
import assert from "node:assert/strict";

const BASE = process.argv[2] ?? "http://127.0.0.1:8787";
const PUID = 0x44495550;
const ECPY = 0x59504345;

function pipelines(seeds, version = 9, size = 566) {
  const out = Buffer.alloc(8 + seeds.length * size);
  out.writeUInt32LE(PUID, 0);
  out.writeUInt32LE(version, 4);
  // One TEV stage and nothing else, told apart by the stride.
  seeds.forEach((s, i) => {
    out[8 + i * size] = s;
    out.writeUInt32LE(33, 8 + i * size + 273);
  });
  return out;
}

function copies(seeds, size = 40) {
  const out = Buffer.alloc(12 + seeds.length * size);
  out.writeUInt32LE(ECPY, 0);
  out.writeUInt32LE(3, 4);
  out.writeUInt32LE(size, 8);
  seeds.forEach((s, i) => out.fill(s, 12 + i * size, 12 + (i + 1) * size));
  return out;
}

// A fresh game ID per run isn't possible (only GL5E4F is kept), so tell runs apart by record bytes.
const salt = Math.floor(Math.random() * 200) + 20;
const send = (file, body, ip) =>
  fetch(`${BASE}/shaders/${file}`, { method: "POST", body, headers: { "CF-Connecting-IP": ip } });
const list = (file, format, etag) =>
  fetch(`${BASE}/shaders/${file}?format=${format}`, { headers: etag ? { "If-None-Match": etag } : {} });
const records = (buf, header, size) => {
  const out = new Set();
  for (let at = header; at < buf.length; at += size) out.add(buf[at]);
  return out;
};

const ipA = `10.0.0.${salt}`;
const ipB = `10.0.1.${salt}`;

// One runner's records aren't served; a second runner's same record is.
let r = await send("GL5E4F.uidcache", pipelines([salt, salt + 1]), ipA);
assert.equal(r.status, 200, await r.text());
r = await send("GL5E4F.uidcache", pipelines([salt, salt + 1]), ipA);
assert.equal(r.status, 200);
assert.deepEqual(await r.json(), { received: 2, added: 0, served: 0 }, "a repeat from one runner counts once");
r = await list("GL5E4F.uidcache", "9");
let body = Buffer.from(await r.arrayBuffer());
assert.equal(body.readUInt32LE(0), PUID);
assert.equal(body.readUInt32LE(4), 9);
assert.equal((body.length - 8) % 566, 0);
assert(!records(body, 8, 566).has(salt), "one runner's record isn't served");
const etag = r.headers.get("etag");

r = await send("GL5E4F.uidcache", pipelines([salt]), ipB);
assert.deepEqual(await r.json(), { received: 1, added: 0, served: 1 });
r = await list("GL5E4F.uidcache", "9", etag);
assert.equal(r.status, 200, "a new record changes the list");
body = Buffer.from(await r.arrayBuffer());
const served = records(body, 8, 566);
assert(served.has(salt) && !served.has(salt + 1));
r = await list("GL5E4F.uidcache", "9", r.headers.get("etag"));
assert.equal(r.status, 304);

// Records no game could have written aren't kept, but the good ones beside them are.
const mixed = pipelines([salt + 2, salt + 3]);
mixed.writeUInt32LE(0x28000000, 8 + 273);
await send("GL5E4F.uidcache", mixed, ipA);
r = await send("GL5E4F.uidcache", mixed, ipB);
assert.deepEqual(await r.json(), { received: 1, added: 0, served: 1 });
body = Buffer.from(await (await list("GL5E4F.uidcache", "9")).arrayBuffer());
assert(!records(body, 8, 566).has(salt + 2) && records(body, 8, 566).has(salt + 3));

// EFB copies keep their own record size in the header.
await send("GL5E4F.efbcopy.uidcache", copies([salt]), ipA);
await send("GL5E4F.efbcopy.uidcache", copies([salt]), ipB);
r = await list("GL5E4F.efbcopy.uidcache", "3:40");
body = Buffer.from(await r.arrayBuffer());
assert.equal(body.readUInt32LE(0), ECPY);
assert.equal(body.readUInt32LE(8), 40);
assert(records(body, 12, 40).has(salt));

// Refusals.
const bad = [
  [send("GL5E4F.uidcache", pipelines([1], 8), ipA), 400, "unknown version"],
  [send("GL5E4F.uidcache", pipelines([1]).subarray(0, 100), ipA), 400, "torn record"],
  [send("GL5E4F.uidcache", copies([1]), ipA), 400, "wrong kind"],
  [send("GL5E4F.uidcache", pipelines(Array(501).fill(1)), ipA), 400, "too many records"],
  [send("RSBE01.uidcache", pipelines([1]), ipA), 404, "other games"],
  [list("GL5E4F.uidcache", ""), 400, "no format"],
  [list("GL5E4F.efbcopy.uidcache", "3"), 400, "no record size"],
];
for (const [req, status, why] of bad) assert.equal((await req).status, status, why);

console.log("shader lists: ok");
