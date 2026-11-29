# Web interface files

These files are written to the device's LittleFS filesystem and served by the firmware's web server.

| File | Route | Content |
|------|-------|---------|
| `index.html` | `/` | Live dashboard: power flow, battery, inputs, system rail, energy statistics |
| `settings.html` | `/settings` | Basic and advanced settings: battery, charging, input/MPPT, timers, power save, cut-off |
| `debug.html` | `/debug` | Charger status registers and configuration readback |
| `style.css` | `/style.css` | Shared look and layout for all pages |
| `common.js` | `/common.js` | Shared helpers (the ? help buttons) |

Upload them with **Upload Filesystem Image** in PlatformIO, or:

```bash
pio run -t uploadfs
```

The firmware creates `/config/mppt_config.json` (settings) and `/data/mppt_stats.json` (energy statistics) on the filesystem at runtime. Uploading the filesystem image erases both.
