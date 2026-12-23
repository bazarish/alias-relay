# Relay

## What a relay checks

Every head the master publishes reaches a relay as an update: the signed head,
the log entries added since the relay's head, every leaf and every cell changed
since then. The relay takes the update only when all of this holds, and
otherwise keeps serving its last head. An update from the master that fails
stops the relay; one from another relay is refused, noted as that node's error,
and the relay goes on:

- the head key is certified by the registry root for the head's time, and the
  head is signed by it;
- the update starts at the end of the relay's log;
- the master's epoch does not go back, the head's seq is greater than the
  relay's, its time moves forward and is not more than five minutes ahead of the
  relay's clock;
- the head names the rules in force;
- each new log entry obeys the rules: a grant takes a free slot at the price in
  force for one or two whole years, a renewal extends an active or frozen slot,
  a transfer carries the owner's offer for the current term and the new owner's
  acceptance at the price in force, token keys and rules are signed by the
  root, and no two keys issue one denomination at once;
- each entry's time and each changed cell's write time lie within the span
  from the relay's head to the new one;
- each changed leaf keeps the term the log gives it, its records have one size
  and are signed by the owner with a seq that only grows, its offers are the
  owner's;
- each changed cell has one size, is signed by the key it is named after, and
  its seq grows;
- cells not written for three years are gone;
- the log root, the state root and the cell root equal the ones the relay
  computes.

A head of an earlier master epoch is refused like any other failed check, and
the relay stops on it.

## Where a relay takes updates

Without `--master` the relay follows the shared list: the master's public
address and the relays built into the client, itself aside. Every 30 seconds it
asks each of them for its head over the node channel, then takes the update
from the one with the newest head, a relay before the master when their heads
are equal. Every head is the master's, so it is checked the same way wherever
it comes from.

Each of these requests carries `node=<id>`, an id the relay picks at random
when it starts. A node that finds its own id there answers 421 ("the asking
node is this node"); the relay notes that address as itself and asks it no more
until a restart, and it does not count it among the nodes of the list.

With `--master` the relay takes updates only from that address, the master's
sync address its operator gave. After an hour without an answer there it also
follows the shared list, and it keeps asking the sync address every 30 seconds;
once it answers, the relay is back on it alone.

The node channel carries at most 64 MiB in one answer, the sync address 256 MiB.

## Read API

Clients reach the read API only through the node channel (AliasRegistry.md
section 8.2): the relay's I2P address answers `GET /peer/card` and `POST /peer`
and nothing else. Inside the channel every answer is deterministic CBOR
(RFC 8949 4.2.1).

| Request | Answer |
|---|---|
| `GET /api/head` | the signed head |
| `GET /api/log?from=&count=` | 1 to 256 log entries |
| `GET /api/consistency?from=&to=` | an RFC 9162 consistency proof between two log sizes |
| `GET /api/inclusion?index=&size=` | an RFC 9162 inclusion proof |
| `GET /api/slot/<L>/<slotId hex>` | `{head, proof, leaf?}`: the leaf and its proof against the head's state root |
| `GET /api/cell/<cellId hex>` | `{head, proof, cell?}` |
| `GET /api/update?since=<seq>` | everything added since that head; 204 if it is the current one |
| `GET /api/keys` | every token key as the root signed it, with whether it is stopped |
| `GET /api/view` | the relay's signed view: `{body, key, sig}` |
| `GET /api/status` | the relay's report on itself, unsigned |

The view's `body` is `{v, headSeq, headHash, time, stuck?: {headSeq, reason}}`,
signed by the relay's key under `key`.

The status is `{v, time, startedAt, role: "relay", head: {seq, time, logSize},
keys: {known, issuing}, master: {ok, contact?, applied?}, chain: {ok, stuckAt?,
reason?}, peers: {known, answering?}}`. `master.ok` means its source answered
within three polls, `chain.ok` that no entry was refused.

A slot with no leaf comes with a proof that it is absent. A slot is read by its
length and id together: the state is keyed by both.

Malformed requests get 400, an unknown path 404, an update from a head the
relay does not have 409, a request carrying this relay's own `node` id 421,
and any request before the first head 503. A node
builds at most two updates at once and answers a third with 503; the update
since 0 is built once per head and kept.

## Running

```
bazarish-alias-relay [--key <file>] [--master <host.b32.i2p>] [--sam <host:port>]
                     [--admin <fingerprint>] [--public <port>] [--public-web <dir>]
                     [--state <dir>] [--web <dir>]
```

| Option | Default |
|---|---|
| `--key` | `/var/lib/bazarish-alias-relay/relay.key`; a missing file is made, and a file that cannot be written stops the relay |
| `--master` | none: the relay follows the shared list; with it the relay takes updates from that sync address and turns to the shared list after an hour without it |
| `--sam` | none: the relay runs its own I2P router; with it the relay uses that SAM bridge |
| `--admin` | none: no admin page; with it the account of that fingerprint signs in at `http://127.0.0.1:8466/` |
| `--public` | none: no public page; with it the public status page answers on `127.0.0.1:<port>` |
| `--public-web` | the `public` folder of `--web` |
| `--state` | `/var/lib/bazarish-alias-relay` |
| `--web` | `/usr/share/bazarish-alias-relay/web` |

The key file holds the relay's node key, whose fingerprint clients pin, and its
I2P destination. At start the relay logs its name, `<address>#<fingerprint>`:
that is what a client is built with.

## Admin page

Only with `--admin`, on 127.0.0.1:8466. Signing in takes a challenge signed with
the account key of that fingerprint; any other key is refused and logged. The
page shows whether the chain checks out, whether the master answers, when the
last head was taken in and from which node, and while the master is silent how
many nodes of the shared list answer or that none does, the router's state, the memory and disk the relay
uses, the requests served by kind, and the log newest first, fifty entries a
page: index, time, kind, the first 8 bytes of the slot hash or token key id in
hex, and the term or value.

## Public page

Only with `--public`, on `127.0.0.1:<port>`; the operator puts it behind a web
server or an I2P server tunnel. Read-only, with no sign-in. It shows whether the
master answers and when it last did, while it is silent how many nodes of the
shared list answer or that none does, whether the chain checks out, the time of
the last head, the number of active names and the number of account cells, and
nothing about the host or the requests.

The page has its own folder, `--public-web`: `page.html` is the template,
`messages.json` holds its texts, and every other file there is served at
`/<name>`. Swapping the folder changes the look without touching the relay. The
languages are those of `messages.json`: `?lang=<code>` picks one, every link
of the page carries it on, and without it the page is in the first one. The page
sets no cookies. A text missing in any language, or a placeholder the folder's template names
that no text fills, stops the relay at start.

The time of the master's last answer is kept in the relay's database, so it
survives a restart.

## Files

- `/etc/bazarish-alias-relay/relay.env` - `RELAY_ARGS=`, the options the service
  starts the relay with.
- `/var/lib/bazarish-alias-relay/registry.db` - the mirrored registry.
- `/var/lib/bazarish-alias-relay/relay.key` - the node key and the I2P
  destination.
- `/var/lib/bazarish-alias-relay/i2p` - the built-in router's files.
