# Bazarish alias relay

A full mirror of the Bazarish alias registry. The relay takes every head the
registry's master publishes, checks it against the registry's rules, stores the
log, the state and the account cells, and serves them to clients over I2P. It
holds no money and no keys but its own.

Clients reach it at `<address>#<fingerprint>` through a channel sealed to its
node key; a relay that shows another key is refused. The relay runs its own I2P
router, or uses a SAM bridge with `--sam`. With `--admin <fingerprint>` it has an
admin page on 127.0.0.1:8466 for that account alone: the chain, the master, the
memory and disk, the requests and the log. With `--public <port>` it serves a read-only
public status page on 127.0.0.1 at that port. Options and files are in
`docs/Relay.md`.

## Build

```
git submodule update --init --recursive
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
ctest --test-dir build -j4
```

Needs a C++20 compiler, OpenSSL 3.5 or later, Boost and SQLCipher
(`libsqlcipher-dev`). The package build also needs Ninja and `dpkg-dev`. On Debian:

```
sudo apt install cmake build-essential libssl-dev zlib1g-dev libboost-all-dev libsqlcipher-dev ninja-build dpkg-dev
```

## Debian package

```
packaging/deb/build.sh out
sudo apt install ./out/bazarish-alias-relay_*.deb
```

The package makes the user `bazarish-relay`, `/etc/bazarish-alias-relay/relay.env`
and `/var/lib/bazarish-alias-relay`. Put the options in `relay.env`, then
`systemctl enable --now bazarish-alias-relay`.

The relay's key and database belong to `bazarish-relay`. A run by hand goes as that
user, `sudo -u bazarish-relay /usr/lib/bazarish-alias-relay/bazarish-alias-relay`: a
run as root leaves files the service cannot open. After one,
`chown -R bazarish-relay:bazarish-relay /var/lib/bazarish-alias-relay`.

## Upgrade

```
git pull
git -C common/third_party/i2pd checkout -- .
git -C common/third_party/i2pd clean -fd
git submodule update --init --recursive
packaging/deb/build.sh out
sudo apt install ./out/bazarish-alias-relay_*.deb
```

The build lays its patches over the i2pd sources, so the second and third lines put
them back before the submodule moves; the build lays them again. `build-deb` is
reused; if a build still fails, remove it and build again. Installing the package
restarts a running service. The key and `relay.env` stay as they are.

When the registry's chain starts over, the relay's own database goes too, the key
stays and with it the relay's address:

```
sudo systemctl stop bazarish-alias-relay
sudo rm /var/lib/bazarish-alias-relay/registry.db*
sudo systemctl start bazarish-alias-relay
```

## Is AI allowed?

Yes, and it is strongly encouraged. Two things are forbidden. Comments in code that explain
the obvious: they are the first thing to fall out of step with the code when it changes.
Naming an AI as an author or co-author of a commit: the project is no place to advertise AI
companies. Pull requests are considered only when agreed on beforehand and with a guarantee
that the result was checked by hand.

## Licence

GPL-3.0.
