# Podrace room server on Cloudflare

The room server as a Cloudflare Worker, so a community can share one room server without anyone
keeping a machine running. It speaks the same protocol as `podrace-server`
(`Launcher/proto/src/lib.rs`) and is checked against it by `test/protocol.mjs`. Like
`podrace-server`, it only pairs players and passes lobby and signalling messages between them. Game
traffic goes directly between the two players and never touches it.

It fits the [Workers free plan](https://developers.cloudflare.com/workers/platform/pricing/). One
SQLite-backed Durable Object holds every room. Its sockets hibernate between messages, so an open
lobby costs almost nothing. A run uses a few dozen requests: hello, ready, start, the link's
signalling, and the end.

## Shared shader lists

The Worker also keeps runners' shared shader lists (`src/shaders.ts`, `/shaders/GL5E4F.uidcache` and
`/shaders/GL5E4F.efbcopy.uidcache`). Launchers whose players agreed to share send the shader UIDs
their games compiled after each run; every launcher fetches the list before a game starts and adds
it to the game's cache, so shaders compile before the first frame instead of mid-run.

A shader is only served once runners on at least two networks sent it (told apart by a hash of their
address with a random salt the Worker keeps to itself; addresses aren't stored). Uploads are limited
per network per day and the lists are capped. Pipeline records the game couldn't have written are
neither kept nor served, since a bad one crashes the emulator at boot. To start the lists over, for
instance if a bad entry got in, change `SHADERS_EPOCH` in `wrangler.jsonc` and deploy again.

## Deploy

Needs Node.js 20 or newer and a Cloudflare account (free).

```sh
cd Launcher/cloudflare
npm ci
npx wrangler login      # opens the browser to authorise wrangler with your account
npm run deploy          # prints https://podrace.<your-subdomain>.workers.dev
```

Players enter `podrace.<your-subdomain>.workers.dev` under *Room server*. The launcher connects to a
domain over `wss://`. To use your own domain, add a
[custom domain](https://developers.cloudflare.com/workers/configuration/routing/custom-domains/)
to the Worker.

Live logs (joins and leaves, by random id and room code; no names): `npx wrangler tail`.

## Develop

```sh
npm run dev                                   # ws://127.0.0.1:8787
npm test                                      # the protocol test against it
node test/shaders.mjs http://127.0.0.1:8787   # the shared shader lists
node test/protocol.mjs ws://127.0.0.1:47800   # the same test against podrace-server
npm run check                                 # TypeScript
```

A socket that never sends its hello gets the error after 10 seconds. On Cloudflare the close that
follows reaches the client about 10 seconds later; under `wrangler dev` it never does, so the last
test fails locally, and only locally.
