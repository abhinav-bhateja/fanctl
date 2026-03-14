# fanctl

A small macOS CLI for toggling MacBook fan control between maximum RPM and
automatic mode.

This project uses the same `AppleSMC` write path that third-party fan control
apps rely on. It is intended for Macs where manual fan control is already known
to work.

## Features

- `fanmax`: set all fans to manual mode and target each fan's maximum RPM
- `fanauto`: restore automatic fan control
- `fanstatus`: print current fan mode and RPMs
- optional root helper for passwordless runtime commands after a one-time admin install

## Build

```sh
make install
```

This installs `fanctl`, `fanctld`, `fanmax`, `fanauto`, and `fanstatus` into
`~/.local/bin`.

## Usage

Direct root mode:

```sh
sudo fanstatus
sudo fanmax
sudo fanauto
```

or:

```sh
sudo fanctl status
sudo fanctl max
sudo fanctl auto
sudo fanctl turbo
sudo fanctl normal
```

Passwordless runtime mode after one-time helper install:

```sh
sudo ./install-helper.sh
fanstatus
fanmax
fanauto
```

Remove the helper:

```sh
sudo ./uninstall-helper.sh
```

## Notes

- The helper is a small `launchd` daemon kept alive by `launchd`.
- The runtime socket is restricted to the installing user.
- This uses private Apple SMC behavior and may break on future macOS releases or different Mac models.
