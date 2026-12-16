# Building AyuGram Flatpak

Packages a Linux `AyuGram` binary together with the repository's XDG metadata and icons into a single `.flatpak` bundle (`com.ayugram.desktop`) on top of `org.gnome.Platform//50`.

## Prerequisites

- `flatpak` and `flatpak-builder`
- `docker` (only if building the Linux binary via `--build-binary`)
- GNOME 50 runtime and SDK from Flathub:

```bash
flatpak remote-add --user --if-not-exists flathub https://flathub.org/repo/flathub.flatpakrepo
flatpak install --user flathub org.gnome.Platform//50 org.gnome.Sdk//50
```

## Usage

### Build binary via `centos_env` Docker and package `.flatpak`

```bash
Telegram/build/flatpak/build_flatpak.sh --build-binary
```

To skip LTO and reuse a host `ccache` directory:

```bash
Telegram/build/flatpak/build_flatpak.sh --build-binary --no-lto --ccache-dir /path/to/ccache
```

### Repack an already-built `AyuGram` binary

```bash
Telegram/build/flatpak/build_flatpak.sh --binary out/Release/AyuGram
```

Output bundle: `out/flatpak/AyuGram-<arch>.flatpak`.

Pass `--install` to also install the built Flatpak directly into `--user`, or install the bundle manually:

```bash
flatpak install --user out/flatpak/AyuGram-$(uname -m).flatpak
flatpak run com.ayugram.desktop
```
