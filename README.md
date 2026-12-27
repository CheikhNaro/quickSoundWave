# quickSoundWave

https://github.com/user-attachments/assets/7f43c0df-4fa2-4805-b098-d1e7de9047c9

An audio-reactive "mountain wave" for your Wayland desktop. A standalone C
client using `wlr-layer-shell` and `wl_shm` that reads your system audio with
[cava](https://github.com/karlstav/cava) and paints a smooth spectrum wave
anchored to the bottom of every screen — click-through, excluded from the
struts, and compositor-agnostic. No Qt, no QML, no GPU.

<!-- TODO: drop a screenshot or screen recording in docs/ and link it here,
     e.g. ![preview](docs/preview.gif) -->

## Features

- 🎵 Live spectrum → bezier-smoothed mountain wave, one per monitor
- 🖱️ Fully transparent input: `Bottom` layer, empty input region, no keyboard focus
- 🎨 Static colors out of the box, optional live palette sync (Matugen-ready)
- 🪶 Lightweight native C binary — no Qt/QML runtime, no GPU
- 🧩 Zero compositor lock-in: anything that speaks layer-shell (MangoWM, Hyprland, Sway, niri, river, labwc…)

## Dependencies

| Package | Why |
|---|---|
| `cava` | Console audio visualizer used as the spectrum source |
| `wayland-client` | Wayland client library and headers |
| `wayland-protocols` + `wayland-scanner` + `pkg-config` | Protocol code generation (xdg-shell) and build |
| `pipewire-pulse` *(or `pulseaudio`)* | `pulse` input method for cava |
| C compiler + `make` | Build the binary |

`wlr-layer-shell-unstable-v1.xml` is vendored in the repository, so the
`wlr-protocols` package is not required.

<details>
<summary>Install commands</summary>

**Void Linux:**

```sh
sudo xbps-install -S cava wayland-devel wayland-protocols pkg-config base-devel pipewire
```

**Arch Linux / EndeavourOS:**

```sh
sudo pacman -S cava wayland wayland-protocols pkgconf base-devel pipewire-pulse
```

**Fedora:**

```sh
sudo dnf install cava wayland-devel wayland-protocols-devel pkgconf-pkg-config gcc make pipewire-pulseaudio
```

**Other distros:** install cava, the Wayland client development headers,
wayland-protocols, wayland-scanner, pkg-config, a C compiler and make from
your package manager.
</details>

## Build and install

```sh
git clone https://github.com/CheikhNaro/quickSoundWave.git ~/.config/quickSoundWave
cd ~/.config/quickSoundWave
make
make install   # installs ~/.local/bin/quickSoundWave and a default config
```

Or run `./install.sh` to build, install, stop any running instance and
relaunch quickSoundWave in the background.

Test it by hand first:

```sh
~/.local/bin/quickSoundWave ~/.config/quickSoundWave/config.json
```

Or, if `~/.local/bin` is in your `PATH`:

```sh
quickSoundWave ~/.config/quickSoundWave/config.json
```

The optional first argument is the path to `config.json`. Without it,
quickSoundWave falls back to `~/.config/quickSoundWave/config.json`.

You should see the wave react to any audio playing in your session. Quit it
with `Ctrl+C` before adding the autostart entry below.

`make clean && make` removes the binary and generated protocol files and
rebuilds everything from source.

## Launch at session start

Use the section for your compositor — the command is the same everywhere,
only *where* it goes changes. The example below passes the config path
explicitly; adjust it if you use the default path.

### MangoWM

`~/.config/mango/modules/autostart.toml`:

```toml
exec_once = ['~/.local/bin/quickSoundWave ~/.config/quickSoundWave/config.json']
```

### Hyprland

`~/.config/hypr/hyprland.conf`:

```ini
exec-once = ~/.local/bin/quickSoundWave ~/.config/quickSoundWave/config.json
```

### Umbriel

In the Umbriel configuration file (`~/.config/umbriel/config.toml`), add it to
the session `autostart` list:

```toml
autostart = ["~/.local/bin/quickSoundWave ~/.config/quickSoundWave/config.json"]
```

Changes to `autostart` apply on next session start (a full restart is needed).

### niri

`~/.config/niri/config.kdl`:

```kdl
spawn-at-start "~/.local/bin/quickSoundWave ~/.config/quickSoundWave/config.json"
```

Apply with `niri msg action reload-config` or log out/in.

## Configuration

Quick settings live in [`config.json`](config.json), hot-reloaded by the C
binary (checked once per second, no restart needed):

| Key | Default | Meaning |
|---|---|---|
| `position` | `"bottom"` | Anchor the wave to `"bottom"` or `"top"` |
| `fps` | `60` | Frame rate (clamped to 1–240) |

The remaining visual parameters live as constants at the top of
[`quickSoundWave.c`](quickSoundWave.c):

| Constant | Default | Meaning |
|---|---|---|
| `BARS` | `20` | Wave control points (resolution of the curve) |
| `WAVE_H` | `200` | Surface height in px |
| `ALPHA` | `0.80` | Wave opacity |
| `SILENCE_THRESHOLD` | `0.01` | Below this level the wave is hidden |

The cava instance is spawned automatically and uses its own generated config
in `$XDG_RUNTIME_DIR/quickSoundWave-cava.conf` (Pulse/PipeWire-Pulse input,
raw ASCII output). Change `BARS`/`fps` in the C source/config and rebuild or
restart quickSoundWave for the cava settings to take effect.

### Optional: match the wave to your Matugen palette

quickSoundWave watches `~/.cache/matugen/quickSoundWave-colors.js` and recolors
the wave live whenever it changes — no restart needed. The file only needs the
`primary`, `secondary` and `surfaceDim` keys:

```js
({
    primary:    "{{colors.primary.default.hex}}",
    secondary:  "{{colors.secondary.default.hex}}",
    surfaceDim: "{{colors.surface_dim.default.hex}}",
})
```

1. Save the template as
   `~/.config/matugen/templates/quickSoundWave-colors.js`.

2. Register it in `~/.config/matugen/config.toml`:

   ```toml
   [templates.quickSoundWave-colors]
   input_path = '~/.config/matugen/templates/quickSoundWave-colors.js'
   output_path = '~/.cache/matugen/quickSoundWave-colors.js'
   ```

3. Trigger a palette update, for example:

   ```sh
   matugen image ~/Images/Wallpaper/your-wallpaper.jpg -t scheme-smart
   ```

Any other tool can write the same file/format to recolor the wave live.

## Troubleshooting

- **Flat line, no animation** → cava gets no audio. quickSoundWave currently
  uses cava's `pulse` input method; check that `pactl info` succeeds and that
  PipeWire-Pulse or PulseAudio is running.
- **No wave at all / `cava` exits immediately** → verify `cava` is installed
  and in `PATH`; cava is spawned as a child process and reads the generated
  config from `$XDG_RUNTIME_DIR/quickSoundWave-cava.conf`.
- **`wlr-layer-shell indisponible`** → your compositor does not expose
  `zwlr_layer_shell_v1`. quickSoundWave requires a layer-shell-capable
  compositor.
- **`pas de session Wayland`** → run it inside a Wayland session with
  `WAYLAND_DISPLAY` set.
- **Colors don't change** → check that
  `~/.cache/matugen/quickSoundWave-colors.js` exists and contains the
  `primary:`, `secondary:` and `surfaceDim:` entries with `"#rrggbb"` values.
- **Build fails at protocol generation** → install `wayland-protocols`,
  `wayland-scanner`, `pkg-config` and `wayland-devel` headers, then run
  `make clean && make`.

## License

Released under the [MIT License](LICENSE).
