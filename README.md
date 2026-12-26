<img src="assets/icon.svg" width="64" height="64" alt="">

# PS5Tv

Live TV from around the world for a jailbroken PS5: the TV channels listed on
[TV Garden](https://tvgarden.world), in a guide made for a controller and a
big screen. Not affiliated with TV Garden or any broadcaster.

About 6,750 channels from 172 countries. Radio, webcams, YouTube-only channels
and the site's adult category are not included.

![Watching a channel, with its banner](docs/images/watch.jpg)

| | |
| --- | --- |
| ![Guide with a live preview](docs/images/guide.jpg) | ![Channel list over the picture](docs/images/channels.jpg) |
| ![Search](docs/images/search.jpg) | ![Categories](docs/images/categories.jpg) |

## Features

- Browse by country, category or language, or search all of them at once.
- Your own country has its place at the top of the guide.
- Live preview in the guide, and the channel list over the picture.
- Favorites you can reorder, recent channels, and starting on the last one.
- Up to 4K, with picture shape, quality, audio track and sleep timer.
- Evens out loudness, switches to a backup source when one fails, and skips
  channels that don't play.

## Controls

| | Guide | Watching |
| --- | --- | --- |
| Cross | Watch / open | Show the channel banner |
| Circle | Back | Guide (the channel keeps playing) |
| Square | Preview in the corner | Jump back to the previous channel |
| Triangle | Add or remove favorite | Add or remove favorite |
| Options | More (reorder favorites, hide) | Picture shape, quality, audio track, source, sleep timer |
| L1 / R1 (or Down / Up) | Page | Previous / next channel |
| L2 / R2 | Previous / next letter | Volume |
| Left | Side menu | Channel list over the picture |
| L3 / R3 | | Mute / picture shape |

When the connection can't keep up, the quality goes down by itself. The channel
list refreshes every 12 hours; a copy is built in.

## Install

You need a jailbroken PS5 with homebrew enabled and ShadowMountPlus running.
Tested on firmware 13.60 only.

1. Download `PPSA97810-title.zip` from the
   [latest release](https://github.com/roieeedouek/ps5tv/releases/latest).
   To check it, put `SHA256SUMS.txt` beside it and run
   `sha256sum -c --ignore-missing SHA256SUMS.txt`.
2. Extract it, and copy the `PPSA97810` folder to `/data/homebrew/` on the
   console, over FTP for example.
3. Make `eboot.bin` and `sce_module/libc.prx` executable (`chmod 777`). Many
   FTP programs drop this, and the app won't start without it.
4. PS5Tv appears on the home screen shortly after.

To update, close PS5Tv, wait half a minute, and copy the new files over the old
ones. Favorites and settings are kept.

Or build it on Linux and send it over FTP, port 2120:

    make app
    make deploy PS5_HOST=<console address>

## Develop

    make host     # build the PC version
    make test     # unit tests
    make catalog  # refresh the built-in channel list
    make fonts    # bake the fonts
    make release VERSION=1.0.0   # pack the built app for GitHub

`build/host-app/preview <assets> <data dir> <output dir> "<script>"` runs the
real app without a window, with real streams, and saves pictures; see the top
of `host/preview.cpp`.

On the console, write `<verb> <argument> <token>` to
`/data/homebrew/PPSA97810/dev/request.txt` to drive the running app: `tune`,
`press`, `shot`, `upload`, `check`. Change the token each time. Pictures and settings
are in the title's `/download0/ps5tv`.

## Good to know

- Channels are public links run by others. In a random sample of 24, 17
  played; the rest were offline, slow or locked to a region.
- Certificates of stream servers are not checked, so that channels with an
  expired or wrong one still play. Nothing private is sent.

GPL-3.0-or-later. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
