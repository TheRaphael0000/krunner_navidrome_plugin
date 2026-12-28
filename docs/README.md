# Project structure

```
CMakeLists.txt                 Build definition (ECM/KF6, builds both plugins below)
src/
  navidromerunner.h/.cpp       The KRunner plugin (KRunner::AbstractRunner subclass)
  navidrome.json               Runner metadata (name, icon, config-module reference)
  navidromeconfig.h/.cpp       Settings module (KCModule) shown in System Settings > Search
  kcm_krunner_navidrome.json   Settings module metadata
```

## How it works

1. `NavidromeRunner::reloadConfiguration()` reads settings from the
   `[Runners][krunner_navidrome]` group in `~/.config/krunnerrc`
   (written by the settings module, overridable via `NAVIDROME_*` env vars)
   and pre-computes the Subsonic auth token `md5(password + salt)`.
2. `match()` only runs for queries starting with the trigger word
   (default `music`, plus the `navidrome` alias) or in single-runner mode.
   It queries Navidrome's Subsonic-compatible API
   (`/rest/search2.view`, songs only) and turns each song into a
   `KRunner::QueryMatch` whose data is the authenticated stream URL
   (`/rest/stream.view?id=...`). Network I/O happens on the runner thread
   behind a local `QEventLoop`, as required by the KRunner API.
3. `run()` plays the stream URL with the configured player command, or
   opens it with the system default player if none is configured. The
   secondary action copies the stream URL to the clipboard.
4. `NavidromeConfig` (installed to `kf6/krunner/kcms`) is a plain
   `KCModule` form editing the same `krunnerrc` keys; saving triggers
   `reloadConfiguration()` in the runner.
