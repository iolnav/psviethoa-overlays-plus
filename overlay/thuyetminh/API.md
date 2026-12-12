# Thuyết Minh service API (loader process, port 8390)

The narration service runs inside the overlay LOADER process (normal process,
has mdbg/kernel R/W, links ONNX Runtime). It listens on 0.0.0.0:8390.

Every response carries `Access-Control-Allow-Origin: *`. `OPTIONS` requests
are answered with 204 and `Access-Control-Allow-Methods: GET, POST, OPTIONS`,
`Access-Control-Allow-Headers: Content-Type`, so the 8386 page can call it
from the browser (`http://${location.hostname}:8390/...`).

Coordinates are always in the 1920x1080 game frame.

## Live image
- `GET /stream.mjpg?s=2&fps=15&q=70` — MJPEG (multipart/x-mixed-replace),
  grayscale, downscale `s` (1..4), `fps` 1..30, JPEG quality `q`.
  Optional crop: `x,y,w,h`.
- `GET /frame.jpg?s=1&q=85` — one JPEG; same crop params.

## State
`GET /api/tm/state` →
```json
{"ok":true,"version":"0.3.0","enabled":true,"debug_frames":true,
 "editing":false,"title":"PPSA01234","profile":"PPSA01234",
 "capture":{"ok":true,"status":"..."},
 "ocr":{"ready":true,"status":"...","det_ms":21.0,"rec_ms":55.8},
 "tts":{"ready":false,"status":"..."},
 "settings":{"voice":"","speed":1.0,"volume":80,"min_conf":0.80,
             "stable_ms":250,"hz":15},
 "voices":[{"id":"...","name":"..."}],
 "regions":[{"id":0,"name":"Phụ đề chính","x":320,"y":860,"w":1280,"h":140,
             "on":true,"text":"last text read","conf":0.98,"age_ms":1200}],
 "log":[{"ago_ms":1200,"region":0,"text":"...","conf":0.98}]}
```
`log` is newest first, at most 30 entries.

## Changes (POST bodies are JSON; Content-Type may be text/plain)
- `POST /api/tm/config` — partial update of
  `{"enabled","debug_frames","voice","speed","volume","min_conf","stable_ms","hz"}`
  → `{"ok":true}`
- `POST /api/tm/regions` — `{"regions":[{"name","x","y","w","h","on"}]}`
  replaces the list of the current profile (max 8) → `{"ok":true}`
- `POST /api/tm/ocr` — `{"x","y","w","h"}` runs OCR now →
  `{"ok":true,"lines":[{"box":[x0,y0,x1,y1],"text":"...","conf":0.97}],
    "text":"joined text","det_ms":..,"rec_ms":..}`
- `POST /api/tm/edit` — `{"on":true|false}` asks the on-TV editor (overlay
  inside SceShellUI) to open/close → `{"ok":true}`
- `POST /api/tm/speak` — `{"text":"..."}` speaks with the current voice
  (test button) → `{"ok":true}` or `{"ok":false,"msg":"..."}`
- `POST /api/tm/clearlog` → `{"ok":true}`

## Loopback text API for the SceShellUI overlay (no JSON parsing there)
`GET /api/tm/overlay.txt` →
```
v1
enabled=1
debug=1
editing=0
region=<id>|<on>|<x>|<y>|<w>|<h>|<name>|<last text>
...
```
- `POST /api/tm/overlay/region` body `id|x|y|w|h` — move/resize one region
  (the on-TV editor sends this when the user presses X/Done).
- `POST /api/tm/overlay/add` body `x|y|w|h|name` — add a region.
- `POST /api/tm/overlay/del` body `id`.
- `POST /api/tm/overlay/edit` body `0|1` — editor closed/opened.

Persistence: `/data/thuyetminh/config.ini` (global settings) and
`/data/thuyetminh/profiles/<TITLEID or default>.ini` (regions).
Models: `/data/thuyetminh/models/ocr/{det.ort,rec.ort}`,
voices/TTS: `/data/thuyetminh/models/tts/...`.
