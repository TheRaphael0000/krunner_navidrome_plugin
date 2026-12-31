# Features

## Search

- Searches a Navidrome server via its Subsonic/OpenSubsonic API (`search3.view`) with token authentication (`md5(password + salt)`, password never sent in the URL)
- Trigger word configurable (default `music`); `navidrome` always works as an alias
- Configurable maximum results per type

### Trigger modes

With `X` = configured trigger word:

| Query | Results | Playback |
|-------|---------|----------|
| `X <term>` | Songs, albums, artists, playlists | Standard |
| `Xs <term>` | Songs only | Standard |
| `Xl <term>` | Albums only | Standard |
| `Xa <term>` | Artists only | Standard |
| `Xp <term>` | Playlists only | Standard |
| `Xr <term>` | Songs, albums, artists, playlists | Radio |
| `Xsr <term>` | Songs only | Song radio |
| `Xlr <term>` | Albums only | Album radio |
| `Xar <term>` | Artists only | Artist radio |
| `Xpr <term>` | Playlists only | Playlist radio |

In single-runner mode the whole query is the search term (standard, all types).

- Activating a song plays it; an album or playlist plays all its tracks in order; an artist plays all tracks of all its albums (fetched via `getArtist.view` + `getAlbum.view`, capped at 50 albums)
- Secondary action on any result copies stream URL(s) to the clipboard

## Cover art icons

- Downloads `getCoverArt.view` images (96px) for results in parallel, deduplicated by cover ID and cached in memory across queries (bounded at 256 entries)
- Waits at most 3s and stops early if the query is superseded; missing/failed covers fall back to thematic icons
- Can be disabled in settings (**Cover art icons**)

## Playback

Player selection in settings:

- **System default** — opens the stream(s) with the desktop default player (via a generated `.m3u` for multi-track)
- **mpv** preset (`mpv --replaygain=album`)
- **Custom command** — free-form command line with arguments (split properly, stream URLs appended last), e.g. `vlc --audio-replay-gain-mode=album`

All multi-track playback is handed to the player as a generated `.m3u` playlist with `#EXTINF` “Artist - Title” lines, so playlist views show track names instead of stream URLs.

### ReplayGain

- With mpv: `--replaygain=album` (preset) or `track`, applied from tags embedded in the streamed files; `--replaygain-preamp`/`--replaygain-fallback` usable via Custom command

## Now Playing & scrobbling (mpv only)

- Attaches to mpv over its IPC socket (`--input-ipc-server` added automatically) and reports playback to Navidrome's `reportPlayback.view`
- `playing` at track start (visible in the Navidrome UI's Now Playing), position updates every 10s, `paused` on pause
- `stopped` with the final position at track end — the server registers the play count and external scrobbles (ListenBrainz/Last.fm) past its threshold (half the track, or 4 minutes)
- Toggleable in settings (**Report playback & scrobble**, default on); works independently of the radio setting

## Song radio (mpv only)

- Fires as soon as the last song in the playlist starts: fetches similar songs (`getSimilarSongs.view`) seeded as configured and appends them to mpv's playlist (via `loadlist` on a titled `.m3u`, so entries are visible immediately), then repeats with each new batch — endless playback
- Radio batches skip songs whose album has fewer songs than the configured threshold (default 5, 0 disables; album sizes are looked up via `getAlbum.view`, unknown sizes are kept)
- **Enable/disable** toggle plus **songs per batch** count (default 10, 0 disables) in settings
- **Seed selector** (Song / Album / Artist): automatic appends seed by the activated entity — a song seeds by that song, an album by that album (at its last track), an artist by that artist (at the end of its catalogue); later batches seed by that entity type from the then-last track. The selector applies to playlist playback, where batches seed by the last track's song/album/artist as configured. IDs are resolved from launch metadata with a `getSong.view` fallback
- Radio trigger modes: song/artist radio (`Xr` song/artist results, `Xsr`, `Xar`) plays similar songs seeded by the activated entity directly (the seed song itself is excluded from song-radio results); album radio (`Xlr`, and album results under `Xr`) plays the album first — even when short — then continues with similar songs seeded by the album, excluding tracks already played and songs from short albums; `Xpr` plays the playlist itself, then appends radio batches seeded by the last track

## Settings (System Settings → Search → Plasma Search → Navidrome)

- Server URL, username, password (stored in `~/.config/krunnerrc`, `[Runners][krunner_navidrome]`)
- Trigger word
- Player: System default / mpv preset / Custom command
- Report playback & scrobble toggle (mpv only)
- Song radio toggle, songs-per-batch count, seed (Song/Album/Artist) dropdown (mpv only)
- Cover art icons toggle
- Radio: skip songs from albums with < songs (threshold)
- Max results per type

Environment variables `NAVIDROME_URL`, `NAVIDROME_USERNAME`, `NAVIDROME_PASSWORD`, `NAVIDROME_TRIGGER` override the config file values.
