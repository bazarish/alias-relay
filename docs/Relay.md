# Relay

## What a relay checks

Every head the master publishes reaches a relay as an update: the signed head,
the log entries added since the relay's head, every leaf and every cell changed
since then. The relay takes the update only when all of this holds, and
otherwise keeps serving its last head and reports itself stopped:

- the head key is certified by the registry root for the head's time, and the
  head is signed by it;
- the master's epoch does not go back, the head's seq follows the relay's, its
  time moves forward and is not more than five minutes ahead of the relay's clock;
- the head names the rules in force;
- each new log entry obeys the rules: a grant takes a free slot at the price in
  force for one or two whole years, a renewal extends an active or frozen slot,
  a transfer carries the owner's offer for the current term and the new owner's
  acceptance, token keys and rules are signed by the root, and no two keys issue
  one denomination at once;
- each changed leaf keeps the term the log gives it, its records are signed by
  the owner with a seq that only grows, its offers are the owner's;
- each changed cell is signed by the key it is named after, and its seq grows;
- cells not written for three years are gone;
- the log root, the state root and the cell root equal the ones the relay
  computes, and token counts never go back.

## Read API

Every answer is deterministic CBOR (RFC 8949 4.2.1).

| Request | Answer |
|---|---|
| `GET /api/head` | the signed head |
| `GET /api/log?from=&count=` | up to 256 log entries |
| `GET /api/consistency?from=&to=` | an RFC 9162 consistency proof between two log sizes |
| `GET /api/inclusion?index=&size=` | an RFC 9162 inclusion proof |
| `GET /api/slot/<L>/<slotId hex>` | `{head, proof, leaf?}`: the leaf and its proof against the head's state root |
| `GET /api/cell/<cellId hex>` | `{head, proof, cell?}` |
| `GET /api/update?since=<seq>` | everything added since that head |
| `GET /api/keys` | every token key as the root signed it, with whether it is stopped |
| `GET /api/view` | the relay's signed view: `{headSeq, headHash, time, stuck?}` |

A slot with no leaf comes with a proof that it is absent.

## Web face

`GET /` shows whether the chain checks out, whether the master answers, the
last head, the number of active names and cells, and the requests served.
`GET /log?before=<index>` lists the log newest first, fifty entries a page:
index, time, kind, the slot hash or token key id, and the term or value.

## Files

- `/etc/bazarish-alias-relay/relay.json` - `listen`, `proxy` (the router's HTTP
  proxy), `stateDir`, `webDir`, `pollSeconds`, `logLevel`.
- `/var/lib/bazarish-alias-relay/registry.db` - the mirrored registry.
- `/var/lib/bazarish-alias-relay/relay.key` - the key the relay signs its view with.
