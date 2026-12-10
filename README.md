# Bazarish alias relay

A full mirror of the Bazarish alias registry. The relay takes every head the
registry's master publishes, checks it against the registry's rules, stores the
log, the state and the account cells, and serves them to clients. It has no
accounts, no admin face and no keys but its own; it holds no money.

- `GET /` - the relay's status: whether the chain checks out, whether the master
  answers, the time of the last head, how many names are active and how many
  requests the relay served.
- `GET /log` - the registry log, newest first, fifty entries a page; a slot is
  shown by its hash.
- `GET /api/...` - the read API clients use (`docs/Relay.md`).

The relay listens on 127.0.0.1 by default. An I2P router run by the operator carries
it: a server tunnel brings clients in, and the router's HTTP proxy takes the
relay to the master, whose address is built in.

## Build

```
git submodule update --init --recursive
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
ctest --test-dir build -j4
```

Needs a C++20 compiler, OpenSSL 3.5 or later, Boost and SQLCipher
(`libsqlcipher-dev`). The package build also needs Ninja and `dpkg-dev`.

## Debian package

```
packaging/deb/build.sh out
sudo apt install ./out/bazarish-alias-relay_*.deb
```

The package makes the user `bazarish-relay`, `/etc/bazarish-alias-relay/relay.json`
and `/var/lib/bazarish-alias-relay`. Point an i2pd server tunnel at
127.0.0.1:8460, then `systemctl enable --now bazarish-alias-relay`.

## Licence

GPL-3.0.
