# KRunner Navidrome Plugin

A simple [KRunner](https://develop.kde.org/docs/plasma/krunner/) plugin (Plasma 6 / KF6) that searches songs on your [Navidrome](https://www.navidrome.org) server and plays the song you pick.

Press `Alt+Space`, type e.g. `music daft punk`, hit `Enter` — the song streams from Navidrome in your default audio player (or in a configured player command such as `mpv`).

## Quick start

Dependencies (Arch):

```bash
sudo pacman -S cmake extra-cmake-modules base-devel
# Qt6/KF6 runtime deps (krunner, kf6-runner, ...) are usually already installed
```

Build and install:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build -j"$(nproc)"
sudo cmake --install build
systemctl --user restart plasma-krunner   # or log out/in
```

Then configure it in **System Settings → Search → Plasma Search** (Navidrome → configure button): server URL, username, password and trigger word. Or edit `~/.config/krunnerrc` directly:

```ini
[Runners][krunner_navidrome]
ServerUrl=https://music.example.com
Username=you
Password=secret
TriggerWord=music
PlayerCommand=mpv        ; optional, empty = system default player
MaxResults=10
```

Note: the password is stored in plain text in `krunnerrc` — consider using a dedicated Navidrome user for this plugin.

## Usage

- `music <song title / artist>` — search Navidrome (trigger word configurable, `navidrome` always works as an alias)
- `Enter` on a result — play the song
- Secondary action on a result — copy the stream URL to the clipboard
- Environment variables `NAVIDROME_URL`, `NAVIDROME_USERNAME`, `NAVIDROME_PASSWORD`, `NAVIDROME_TRIGGER` override the config file values

## Links

- Project structure: [docs/README.md](docs/README.md)
- Planned features: [ROADMAP.md](ROADMAP.md)
