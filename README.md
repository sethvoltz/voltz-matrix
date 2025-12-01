# Voltz Makes Sign

MatrixPortal S3 firmware that turns a pair of chained 64x32 HUB75 panels into an always-on slideshow marquee. It discovers bitmaps stored on-device, double-buffers them for smooth playback, and falls back to a scrolling message when no artwork exists.

## Table of contents

1. [Project overview](#project-overview)
2. [Hardware stack](#hardware-stack)
3. [Feature highlights](#feature-highlights)
4. [Quick start](#quick-start)
5. [Project layout](#project-layout)
6. [Configuration knobs](#configuration-knobs)
7. [Asset pipeline](#asset-pipeline)
8. [Troubleshooting](#troubleshooting)
9. [Contributing](#contributing)
10. [License](#license)

## Project overview

Think of this as a plug-and-play slideshow brain for MatrixPortal. Drop a handful of BMP files onto the `data` directory, plug it in, and it cycles through them forever. No computer or Wi-Fi connection needed once the art is loaded. If it powers up and finds no artwork, it gently complains on the panels and falls back to a simple scrolling greeting so you always get some output.

## Hardware stack

- Adafruit MatrixPortal S3 (ESP32-S3) dev board.
- Two 64x32 RGB HUB75 matrix panels wired in series (total resolution 128x32).
- USB-C PD for power, use the same cable for flashing, and serial monitoring.
- BYO mounting solution (3D-printed frame, laser-cut acrylic, etc.).

## Feature highlights

- Automatic alphabetical discovery of LittleFS-resident BMP files (`/data/*.bmp` in the repo prior to upload).
- Accepts uncompressed RGB565 files and RGB555 files with bitfields (BMP compression 0 or 3); rejects unsupported assets with console hints.
- Double-buffered drawing capped at 50% brightness to avoid brown-outs on USB.
- Configurable marquee text, dwell timers, scroll speed, and brightness via `constexpr` values near the top of `src/main.cpp`.
- Minimal external dependencies: PlatformIO, Adafruit Protomatter, and Arduino core for ESP32.

## Quick start

### Prerequisites

- VS Code with the PlatformIO extension (or standalone PlatformIO CLI).
- `platformio` available in your shell (`pio --version` to confirm).
- A folder of 128x32, 16-bit, uncompressed BMP frames (see [Asset pipeline](#asset-pipeline)).

### Build, flash, and monitor

```sh
# 1) Install dependencies and build
pio run

# 2) Package LittleFS assets (run whenever data/ changes)
pio run -t uploadfs

# 3) Flash firmware over USB
pio run -t upload

# 4) Watch serial logs
pio device monitor -b 115200
```

When the board reboots you should see some boot status messages, followed by periodic `FPS: ...` lines. If the filesystem contains valid bitmaps, the panels will show the first frame after upload; otherwise, a red warning bar labeled `NO BMP` appears.

## Project layout

```
├── platformio.ini      # Single MatrixPortal S3 environment
├── partitions.csv      # Enlarged LittleFS partition table
├── data/               # Files copied into LittleFS via pio run -t uploadfs
├── src/main.cpp        # Firmware entry point (render loop + asset loader)
├── include/            # Optional headers for user code
├── lib/                # Local libraries / vendor overrides
└── test/               # PlatformIO unit tests (currently placeholder)
```

## Configuration knobs

All user-facing tweaks live near the top of `src/main.cpp`:

- `kMessage`: fallback marquee text.
- `kScrollSpeedPixelsPerSecond`: marquee horizontal speed.
- `kImageHoldMs`: how long each slide remains on-screen before cycling.
- `kDisplayBrightnessPercent`: 0–100 brightness clamp. Stay below ~60% for USB power.
- `activeRenderMode`: switch to `RenderMode::Marquee` if you want text-only behavior.

Update the constants, rebuild, and reflash. No other files need modification for common tweaks.

## Asset pipeline

1. Design frames at exactly 128x32 pixels.
2. Export as 16-bit RGB565 BMPs with no RLE/compression (most editors label this as "16-bit, 5-6-5" or "A1 R5 G5 B5").
3. Drop the files into the repo's `data/` directory. Name them with leading numbers (e.g., `001_welcome.bmp`, `010_sale.bmp`) to guarantee ordering.
4. Run `pio run -t uploadfs` to sync the LittleFS volume whenever you add, remove, or rename bitmaps.

The loader prints the exact reason whenever a frame fails validation (wrong size, unsupported bit depth, truncated file, etc.), so keep the serial monitor open while testing.

## Troubleshooting

- **`IMG ERR` on the panel**: the current slide failed to parse. Check the serial console for a message such as "Unexpected BMP dimensions" or "Only uncompressed 16-bit BMPs are supported" and fix the offending frame.
- **Board not flashing**: hold BOOT, tap RESET to enter UF2 mode, then rerun `pio run -t upload`. You can also drag-drop the generated `firmware.bin` if you prefer.
- **Serial device missing**: on macOS run `ls /dev/cu.usbmodem*` to see the new port, or unplug/replug the cable.
- **Panels too dim/bright**: change `kDisplayBrightnessPercent`, rebuild, flash, and power-cycle.

## Contributing

Issues, feature ideas, and pull requests are welcome. If you plan a sizable change, open a discussion first so we can agree on scope (render modes, network control, etc.). Please run `pio run` (build) before submitting to ensure the firmware compiles cleanly for the MatrixPortal S3 environment, and describe any new hardware requirements in the PR body.

## License

Choose and add an explicit license (MIT, Apache-2.0, etc.) before shipping binaries. Until a `LICENSE` file lands in the root of the repository, treat the code as "all rights reserved." If you are reading this from a public clone, consult the repo root to confirm the chosen license.
