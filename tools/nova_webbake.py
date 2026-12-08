#!/usr/bin/env python3
"""
NOVA-WebBake (nova_webbake.py) — Smart HTML/CSS/SVG -> Compressed GPU Atlas + Widget Manifest Compiler

Compiles ANY HTML menu/settings/HUD file into:
  1. <name>.nui.png  — Tightly bin-packed transparent RGBA sprite atlas (static chrome + normal/hover/active button slices + modal cards)
  2. <name>.nui.json — Tiny (~3 KB) layout, UV, CSS animation & zero-code NOVA engine binding manifest

Uses Microsoft Edge (built into Windows, 0 MB extra dependency) in headless CDP mode + pure Python stdlib + Pillow.
Usage:
  python tools/nova_webbake.py assets/ui/ww2_main_menu.html [-o assets/ui/ww2_main_menu.nui.json] [--width 1920] [--height 1080] [--scale 1]
"""

import argparse
import base64
import hashlib
import io
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path
from PIL import Image


# ---- Minimal pure-stdlib RFC 6455 WebSocket client for Chrome DevTools Protocol ----
class SimpleWS:
    def __init__(self, ws_url: str, timeout: float = 20.0):
        assert ws_url.startswith("ws://")
        rest = ws_url[5:]
        host_port, path = rest.split("/", 1)
        path = "/" + path
        host, port = host_port.split(":")
        self.sock = socket.create_connection((host, int(port)), timeout=timeout)
        self.sock.settimeout(timeout)
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        req = (
            f"GET {path} HTTP/1.1\r\n"
            f"Host: {host}:{port}\r\n"
            f"Upgrade: websocket\r\n"
            f"Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            f"Sec-WebSocket-Version: 13\r\n\r\n"
        )
        self.sock.sendall(req.encode("ascii"))
        buf = b""
        while b"\r\n\r\n" not in buf:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise RuntimeError("WebSocket handshake closed")
            buf += chunk
        self._extra = buf.split(b"\r\n\r\n", 1)[1]
        self._msg_id = 0

    def _read_exact(self, n: int) -> bytes:
        out = bytearray()
        if self._extra:
            take = min(n, len(self._extra))
            out.extend(self._extra[:take])
            self._extra = self._extra[take:]
        while len(out) < n:
            chunk = self.sock.recv(n - len(out))
            if not chunk:
                raise RuntimeError("WebSocket closed unexpectedly")
            out.extend(chunk)
        return bytes(out)

    def send_text(self, text: str):
        payload = text.encode("utf-8")
        mask = os.urandom(4)
        header = bytearray([0x81])
        length = len(payload)
        if length < 126:
            header.append(0x80 | length)
        elif length < 65536:
            header.append(0x80 | 126)
            header.extend(struct.pack("!H", length))
        else:
            header.append(0x80 | 127)
            header.extend(struct.pack("!Q", length))
        header.extend(mask)
        masked = bytes(b ^ mask[i & 3] for i, b in enumerate(payload))
        self.sock.sendall(bytes(header) + masked)

    def recv_text(self) -> str:
        fragments = []
        while True:
            b1, b2 = self._read_exact(2)
            fin = (b1 & 0x80) != 0
            opcode = b1 & 0x0F
            masked = (b2 & 0x80) != 0
            length = b2 & 0x7F
            if length == 126:
                length = struct.unpack("!H", self._read_exact(2))[0]
            elif length == 127:
                length = struct.unpack("!Q", self._read_exact(8))[0]
            mask = self._read_exact(4) if masked else None
            data = self._read_exact(length)
            if mask:
                data = bytes(b ^ mask[i & 3] for i, b in enumerate(data))
            if opcode == 8:
                raise RuntimeError("WebSocket closed by browser")
            if opcode == 9:
                # Ping -> reply Pong
                self.sock.sendall(bytes([0x8A, 0x80]) + b"\x00\x00\x00\x00")
                continue
            if opcode in (1, 0):
                fragments.append(data)
                if fin:
                    return b"".join(fragments).decode("utf-8", errors="replace")

    def call(self, method: str, params: dict = None) -> dict:
        self._msg_id += 1
        cid = self._msg_id
        self.send_text(json.dumps({"id": cid, "method": method, "params": params or {}}))
        while True:
            msg = json.loads(self.recv_text())
            if msg.get("id") == cid:
                if "error" in msg:
                    raise RuntimeError(f"CDP {method} failed: {msg['error']}")
                return msg.get("result", {})

    def close(self):
        try:
            self.sock.close()
        except Exception:
            pass


def find_browser() -> str:
    candidates = [
        shutil.which("msedge"),
        r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
        r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
        shutil.which("chrome"),
        shutil.which("google-chrome"),
        shutil.which("chromium"),
        shutil.which("chromium-browser"),
        r"C:\Program Files\Google\Chrome\Application\chrome.exe",
        r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe",
    ]
    for c in candidates:
        if c and os.path.isfile(c):
            return c
    raise FileNotFoundError("Could not find Microsoft Edge or Google Chrome for headless HTML baking.")


def find_free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


# ---- Simple shelf bin-packer for tightly-cropped RGBA widget sprites ----
class AtlasPacker:
    def __init__(self, max_w: int = 2048, pad: int = 4):
        self.max_w = max_w
        self.pad = pad
        self.items = []  # (key, PIL.Image)

    def add(self, key: str, img: Image.Image) -> str:
        # Content-hash deduplication: identical sprites share the exact same UV rect!
        h = hashlib.md5(img.tobytes() + f"{img.size}".encode()).hexdigest()
        for existing_key, existing_h, _ in self.items:
            if existing_h == h:
                return existing_key
        self.items.append((key, h, img))
        return key

    def pack(self):
        # Sort tallest first for compact shelf packing
        ordered = sorted(self.items, key=lambda x: (-x[2].height, -x[2].width))
        x = self.pad
        y = self.pad
        row_h = 0
        placements = {}
        used_w = self.pad
        for key, _, img in ordered:
            w, h = img.size
            if x + w + self.pad > self.max_w:
                x = self.pad
                y += row_h + self.pad
                row_h = 0
            placements[key] = (x, y, w, h)
            x += w + self.pad
            used_w = max(used_w, x)
            row_h = max(row_h, h)
        total_h = y + row_h + self.pad
        # Round up to clean dimensions (multiple of 16 for GPU efficiency)
        atlas_w = max(64, ((used_w + 15) // 16) * 16)
        atlas_h = max(64, ((total_h + 15) // 16) * 16)
        atlas = Image.new("RGBA", (atlas_w, atlas_h), (0, 0, 0, 0))
        uvs = {}
        for key, _, img in ordered:
            px, py, w, h = placements[key]
            atlas.paste(img, (px, py))
            uvs[key] = [
                round(px / atlas_w, 6),
                round(py / atlas_h, 6),
                round((px + w) / atlas_w, 6),
                round((py + h) / atlas_h, 6),
            ]
        return atlas, uvs


def crop_alpha_tight(img: Image.Image, pad: int = 2):
    bbox = img.getbbox()
    if not bbox:
        return None, (0, 0, 0, 0)
    x0 = max(0, bbox[0] - pad)
    y0 = max(0, bbox[1] - pad)
    x1 = min(img.width, bbox[2] + pad)
    y1 = min(img.height, bbox[3] + pad)
    return img.crop((x0, y0, x1, y1)), (x0, y0, x1 - x0, y1 - y0)


def parse_css_rgba(s: str, default):
    if not s or not s.startswith("rgb"):
        return default
    try:
        inner = s[s.index("(") + 1 : s.rindex(")")]
        parts = [float(p.strip()) for p in inner.split(",")]
        r = round(parts[0] / 255.0, 4)
        g = round(parts[1] / 255.0, 4)
        b = round(parts[2] / 255.0, 4)
        a = round(parts[3], 4) if len(parts) > 3 else 1.0
        return [r, g, b, a]
    except Exception:
        return default


def bake_html(html_path: str, out_json_path: str, width: int = 1920, height: int = 1080,
              scale: float = 1.0, transparent_bg: bool = True):
    t0 = time.perf_counter()
    html_abs = Path(html_path).resolve()
    if not html_abs.is_file():
        raise FileNotFoundError(f"HTML file not found: {html_abs}")

    out_json = Path(out_json_path).resolve()
    out_json.parent.mkdir(parents=True, exist_ok=True)
    # Strip .nui.json or .json to derive <stem>.nui.png
    stem = out_json.name
    if stem.endswith(".nui.json"):
        atlas_name = stem[:-9] + ".nui.png"
    elif stem.endswith(".json"):
        atlas_name = stem[:-5] + ".png"
    else:
        atlas_name = stem + ".png"
    out_png = out_json.parent / atlas_name

    browser = find_browser()
    port = find_free_port()
    user_dir = tempfile.mkdtemp(prefix="nova_webbake_")
    proc = subprocess.Popen(
        [
            browser,
            "--headless=new",
            "--disable-gpu",
            "--no-sandbox",
            "--disable-extensions",
            "--disable-sync",
            "--no-first-run",
            "--allow-file-access-from-files",
            f"--remote-debugging-port={port}",
            f"--user-data-dir={user_dir}",
            "about:blank",
        ],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )

    ws = None
    try:
        # Wait for CDP HTTP endpoint
        ws_url = None
        for _ in range(80):
            try:
                with urllib.request.urlopen(f"http://127.0.0.1:{port}/json", timeout=0.5) as resp:
                    tabs = json.loads(resp.read().decode("utf-8"))
                    for tab in tabs:
                        if tab.get("type") == "page" and "webSocketDebuggerUrl" in tab:
                            ws_url = tab["webSocketDebuggerUrl"]
                            break
                if ws_url:
                    break
            except Exception:
                time.sleep(0.05)
        if not ws_url:
            raise RuntimeError("Headless Edge did not expose CDP endpoint in time")

        ws = SimpleWS(ws_url, timeout=25.0)
        ws.call("Page.enable")
        ws.call("DOM.enable")
        ws.call("CSS.enable")
        ws.call("Emulation.setDeviceMetricsOverride", {
            "width": width,
            "height": height,
            "deviceScaleFactor": scale,
            "mobile": False,
        })

        file_uri = html_abs.as_uri()
        ws.call("Page.navigate", {"url": file_uri})
        # Wait for document readyState == complete + fonts ready
        for _ in range(100):
            res = ws.call("Runtime.evaluate", {
                "expression": "document.readyState",
                "returnByValue": True,
            })
            if res.get("result", {}).get("value") == "complete":
                break
            time.sleep(0.04)
        time.sleep(0.18)

        def eval_js(expr: str):
            res = ws.call("Runtime.evaluate", {"expression": expr, "returnByValue": True})
            return res.get("result", {}).get("value")

        def snap_rect(rx: float, ry: float, rw: float, rh: float, transparent: bool = True) -> Image.Image:
            if transparent:
                ws.call("Emulation.setDefaultBackgroundColorOverride", {"color": {"r": 0, "g": 0, "b": 0, "a": 0}})
            else:
                ws.call("Emulation.setDefaultBackgroundColorOverride", {"color": {"r": 12, "g": 14, "b": 16, "a": 1}})
            r = ws.call("Page.captureScreenshot", {
                "format": "png",
                "clip": {"x": max(0.0, rx), "y": max(0.0, ry), "width": max(1.0, rw), "height": max(1.0, rh), "scale": 1.0},
                "fromSurface": True,
            })
            return Image.open(io.BytesIO(base64.b64decode(r["data"]))).convert("RGBA")

        # Tag all bakeable widgets in DOM and collect metadata
        meta = eval_js(r"""
        (() => {
            // Identify overlay panels ([data-nova-panel] or .modal)
            const panelEls = Array.from(document.querySelectorAll('[data-nova-panel], .modal'));
            panelEls.forEach((p, idx) => {
                if (!p.getAttribute('data-nova-panel')) {
                    p.setAttribute('data-nova-panel', p.id || ('modal_' + idx));
                }
            });

            function findPanel(el) {
                const p = el.closest('[data-nova-panel]');
                return p ? p.getAttribute('data-nova-panel') : 'main';
            }

            // Temporarily force all panels visible so we can measure every widget's exact design-space rect
            const savedDisplay = panelEls.map(p => p.style.display);
            panelEls.forEach(p => { p.style.display = 'block'; p.style.visibility = 'visible'; });

            const widgets = [];
            let uid = 0;

            // 1. Buttons: <button>, [data-nova-cmd], [data-action], [data-nova-open], [data-nova-close], [data-nova-toggle]
            const btnSel = 'button, [data-nova-cmd], [data-action], [data-nova-open], [data-nova-close], [data-nova-toggle]';
            const btns = Array.from(document.querySelectorAll(btnSel));
            btns.forEach(el => {
                if (el.hasAttribute('data-nova-key')) return; // handled as keybind
                if (el.hasAttribute('data-nova-bind')) return; // handled as live control
                if (el.hasAttribute('data-nova-input')) return; // handled as live TextInput (with optional submit cmd)
                if (el.hasAttribute('data-nova-grid') || el.hasAttribute('data-nova-list')) return; // handled as live Grid/ScrollList
                const r = el.getBoundingClientRect();
                if (r.width < 2 || r.height < 2) return;
                const wid = el.id || el.getAttribute('data-nova-id') || el.getAttribute('data-action') || ('btn_' + (uid++));
                el.setAttribute('data-bake-uid', wid);
                const cs = getComputedStyle(el);
                const action = el.getAttribute('data-action') || '';
                const cmd = el.getAttribute('data-nova-cmd') || action;
                let openP = el.getAttribute('data-nova-open') || '';
                let closeP = el.getAttribute('data-nova-close') || '';
                const toggleP = el.getAttribute('data-nova-toggle') || '';
                // Auto-wire standard close/confirm buttons inside legacy .modal!
                if (!openP && !closeP && !toggleP && el.closest('.modal') && (el.id === 'close' || el.id === 'confirm' || el.classList.contains('close'))) {
                    closeP = findPanel(el);
                }
                const trDur = parseFloat(cs.transitionDuration) || 0.22;
                const isMenuBtn = el.classList.contains('menu-item');
                const rawText = (el.textContent || '').trim();
                const isUpper = cs.textTransform === 'uppercase';
                const dispText = isUpper ? rawText.toUpperCase() : rawText;
                const svgEl = el.querySelector('svg');
                const padLeft = parseFloat(cs.paddingLeft) || 14.0;
                const gapPx = parseFloat(cs.columnGap || cs.gap) || 16.0;
                const labelX = svgEl ? ((svgEl.getBoundingClientRect().right - r.left) + gapPx) : padLeft;
                const alignCenter = !svgEl && (cs.textAlign === 'center' || el.classList.contains('smallbtn'));
                const liveLabel = rawText.length > 1 && !el.classList.contains('close-btn');
                widgets.push({
                    uid: wid,
                    id: wid,
                    panel: findPanel(el),
                    kind: 'button',
                    x: r.left, y: r.top, w: r.width, h: r.height,
                    hover_dx: isMenuBtn ? 4.0 : 0.0,
                    transition: trDur,
                    font_size: parseFloat(cs.fontSize) || 15.0,
                    color: cs.color,
                    label: dispText,
                    live_label: liveLabel,
                    label_x: Math.round(labelX + 4.0),
                    align_center: alignCenter,
                    cmd: cmd,
                    open: openP,
                    close: closeP,
                    toggle: toggleP,
                    modal_title: el.getAttribute('data-nova-modal-title') || '',
                    modal_text: el.getAttribute('data-nova-modal-text') || '',
                    anim: el.getAttribute('data-nova-anim') || '',
                    active: el.classList.contains('active')
                });
            });

            // 2. Live Engine Controls:
            //    [data-nova-bind], [data-nova-key], [data-nova-text], [data-nova-bar], [data-nova-radial],
            //    [data-nova-input], [data-nova-img] (dynamic PNG/JPG/BMP/TGA), [data-nova-notify] (world notifications),
            //    [data-nova-world] (3D world-space marker template)
            const liveSel = '[data-nova-bind], [data-nova-key], [data-nova-text], [data-nova-bar], [data-nova-radial], [data-nova-input], [data-nova-grid], [data-nova-list], [data-nova-viewport], [data-nova-img], [data-nova-notify], [data-nova-world]';
            const liveEls = Array.from(document.querySelectorAll(liveSel));
            liveEls.forEach(el => {
                const r = el.getBoundingClientRect();
                if (r.width < 2 || r.height < 2) return;
                const wid = el.id || ('live_' + (uid++));
                el.setAttribute('data-bake-live', wid);
                const cs = getComputedStyle(el);
                let kind = 'text';
                let bind = el.getAttribute('data-nova-text') || '';
                let bakeCard = false;
                if (el.hasAttribute('data-nova-img')) {
                    kind = 'image';
                    bind = el.getAttribute('data-nova-img') || '';
                } else if (el.hasAttribute('data-nova-notify')) {
                    kind = 'notify';
                    bind = el.getAttribute('data-nova-notify') || 'toast';
                    bakeCard = true;
                } else if (el.hasAttribute('data-nova-world')) {
                    kind = 'world';
                    bind = el.getAttribute('data-nova-world') || 'interact';
                    bakeCard = true;
                } else if (el.hasAttribute('data-nova-grid') || el.hasAttribute('data-nova-list')) {
                    kind = 'grid';
                    bind = el.getAttribute('data-nova-grid') || el.getAttribute('data-nova-list') || 'inventory';
                } else if (el.hasAttribute('data-nova-viewport')) {
                    kind = 'viewport';
                    bind = el.getAttribute('data-nova-viewport') || 'minimap';
                } else if (el.hasAttribute('data-nova-radial')) {
                    kind = 'radial';
                    bind = el.getAttribute('data-nova-radial') || '';
                } else if (el.hasAttribute('data-nova-input')) {
                    kind = 'input';
                    bind = el.getAttribute('data-nova-input') || '';
                } else if (el.hasAttribute('data-nova-bar')) {
                    kind = 'bar';
                    bind = el.getAttribute('data-nova-bar');
                } else if (el.hasAttribute('data-nova-key')) {
                    kind = 'keybind';
                    bind = el.getAttribute('data-nova-key');
                } else if (el.hasAttribute('data-nova-bind')) {
                    bind = el.getAttribute('data-nova-bind');
                    const explicitKind = (el.getAttribute('data-nova-kind') || '').toLowerCase();
                    if (explicitKind) kind = explicitKind;
                    else if (el.tagName === 'INPUT' && el.type === 'checkbox') kind = 'toggle';
                    else if (el.tagName === 'INPUT' && el.type === 'range') kind = 'slider';
                    else if (el.tagName === 'INPUT' && (el.type === 'text' || !el.type)) kind = 'input';
                    else if (el.tagName === 'SELECT') kind = 'choice';
                    else kind = 'toggle';
                }
                const entry = {
                    uid: wid,
                    id: wid,
                    panel: findPanel(el),
                    kind: kind,
                    bake_card: bakeCard,
                    x: Math.round(r.left), y: Math.round(r.top), w: Math.round(r.width), h: Math.round(r.height),
                    font_size: parseFloat(cs.fontSize) || 14.0,
                    color: cs.color,
                    align_center: cs.textAlign === 'center',
                    label: (el.getAttribute('data-label') || el.value || el.textContent || '').trim(),
                    bind: bind
                };
                if (kind === 'input') {
                    const ph = el.getAttribute('placeholder') || el.getAttribute('data-placeholder') || '';
                    if (ph) entry.placeholder = ph;
                    const ml = parseInt(el.getAttribute('maxlength') || el.getAttribute('data-max-length') || '64', 10);
                    if (ml > 0) entry.max_length = ml;
                    const icmd = el.getAttribute('data-nova-cmd') || '';
                    if (icmd) entry.cmd = icmd;
                }
                if (kind === 'radial') {
                    if (el.hasAttribute('data-thickness')) entry.thickness = parseFloat(el.getAttribute('data-thickness')) || 8.0;
                    if (el.hasAttribute('data-start-deg')) entry.start_deg = parseFloat(el.getAttribute('data-start-deg'));
                    if (el.hasAttribute('data-show-value')) entry.show_value = (el.getAttribute('data-show-value') !== 'false');
                }
                if (kind === 'grid') {
                    const isList = el.hasAttribute('data-nova-list') && !el.hasAttribute('data-nova-grid');
                    entry.cols = parseInt(el.getAttribute('data-cols') || (isList ? '1' : '4'), 10) || (isList ? 1 : 4);
                    if (el.hasAttribute('data-cell-h')) entry.cell_h = parseFloat(el.getAttribute('data-cell-h')) || 68.0;
                    if (el.hasAttribute('data-gap')) entry.gap = parseFloat(el.getAttribute('data-gap')) || 8.0;
                    if (el.hasAttribute('data-drag-swap')) entry.drag_swap = (el.getAttribute('data-drag-swap') !== 'false');
                    const gcmd = el.getAttribute('data-nova-cmd') || '';
                    if (gcmd) entry.cmd = gcmd;
                }
                if (kind === 'viewport') {
                    if (el.hasAttribute('data-range')) entry.range_m = parseFloat(el.getAttribute('data-range')) || 45.0;
                    if (el.hasAttribute('data-circular')) entry.circular = (el.getAttribute('data-circular') !== 'false');
                }
                if (kind === 'image') {
                    const fb = el.getAttribute('data-fallback') || el.getAttribute('src') || '';
                    if (fb) entry.fallback = fb;
                    const fit = (el.getAttribute('data-fit') || cs.objectFit || 'contain').toLowerCase();
                    if (fit === 'cover' || fit === 'fill' || fit === 'contain') entry.fit = fit;
                }
                if (kind === 'notify') {
                    if (el.hasAttribute('data-max-items')) entry.max_items = parseInt(el.getAttribute('data-max-items'), 10) || 4;
                    if (el.hasAttribute('data-stack')) entry.stack = el.getAttribute('data-stack');
                    if (el.hasAttribute('data-gap')) entry.gap = parseFloat(el.getAttribute('data-gap')) || 10.0;
                }
                if (el.hasAttribute('min')) entry.min = parseFloat(el.getAttribute('min'));
                if (el.hasAttribute('max')) entry.max = parseFloat(el.getAttribute('max'));
                if (el.hasAttribute('step')) entry.step = parseFloat(el.getAttribute('step'));
                const animAttr = el.getAttribute('data-nova-anim') || '';
                if (animAttr) entry.anim = animAttr;
                widgets.push(entry);
            });

            // Collect panel bounding boxes
            const panels = panelEls.map(p => {
                const r = p.getBoundingClientRect();
                return { name: p.getAttribute('data-nova-panel'), x: r.left, y: r.top, w: r.width, h: r.height };
            });

            // Restore panel displays
            panelEls.forEach((p, i) => { p.style.display = savedDisplay[i]; });
            return { panels, widgets };
        })()
        """)

        packer = AtlasPacker(max_w=4096 if scale >= 1.5 else 2048, pad=max(4, int(round(4 * scale))))
        out_widgets = []

        # 1. Optional full backdrop capture (ONLY when HTML has a rich body background and user may toggle 3D BG off)
        # Keep it compact (half-res 960x540 in atlas -> ~120 KB PNG!) so GPU VRAM stays tiny.
        if not transparent_bg:
            eval_js("""
            (() => {
                document.querySelectorAll('[data-nova-panel], .modal, .menu, .footer, .live-fps, [data-nova-static], [data-bake-uid], [data-bake-live]').forEach(e => e.style.display = 'none');
            })()
            """)
            bg_img = snap_rect(0, 0, width, height, transparent=False).resize((960, 540), Image.Resampling.LANCZOS)
            bg_key = packer.add("backdrop_main", bg_img)
            out_widgets.append({
                "id": "backdrop_main", "panel": "main", "kind": "static", "backdrop": True,
                "x": 0, "y": 0, "w": width, "h": height, "_uv_normal_key": bg_key,
            })
            eval_js("""
            (() => {
                document.querySelectorAll('.menu, .footer, .live-fps, [data-nova-static], [data-bake-uid], [data-bake-live]').forEach(e => e.style.display = '');
            })()
            """)

        # 2. Bake STATIC CHROME of "main" panel on transparent background (hide <nav> completely so NO active button bar leaks!)
        eval_js("""
        (() => {
            document.documentElement.style.background = 'transparent';
            document.body.style.background = 'transparent';
            const style = document.createElement('style');
            style.id = '__nova_bake_style';
            style.textContent = 'body::after, body::before, .menu-item::before { display: none !important; } * { transition: none !important; animation: none !important; }';
            document.head.appendChild(style);
            document.querySelectorAll('[data-nova-panel], .modal').forEach(e => e.style.display = 'none');
            document.querySelectorAll('nav, [data-bake-uid], [data-bake-live]').forEach(e => e.style.visibility = 'hidden');
            const menu = document.querySelector('.menu'); if (menu) menu.style.visibility = 'visible';
            const foot = document.querySelector('.footer'); if (foot) foot.style.visibility = 'visible';
        })()
        """)
        # Capture header block & left/right footer items tightly on exact integer pixel boundaries!
        main_static_boxes = eval_js("""
        (() => {
            const boxes = [];
            const hasHeader = document.querySelector('[data-nova-static="header"]');
            const sels = hasHeader
                ? ['[data-nova-static]', '.footer .status', '.footer .version']
                : ['.kicker', '.title', '.rule', '.footer .status', '.footer .version', '[data-nova-static]'];
            const seen = new Set();
            sels.forEach((sel, si) => {
                document.querySelectorAll(sel).forEach((el, ei) => {
                    if (el.closest('[data-nova-panel]') || seen.has(el)) return;
                    seen.add(el);
                    const r = el.getBoundingClientRect();
                    if (r.width > 2 && r.height > 2) {
                        const x0 = Math.max(0, Math.floor(r.left - 24));
                        const y0 = Math.max(0, Math.floor(r.top - 20));
                        const x1 = Math.min(window.innerWidth, Math.ceil(r.right + 36));
                        const y1 = Math.min(window.innerHeight, Math.ceil(r.bottom + 24));
                        boxes.push({ id: 'static_' + si + '_' + ei, x: x0, y: y0, w: x1 - x0, h: y1 - y0,
                                     ref_cx: (r.left + r.right) * 0.5, ref_cy: (r.top + r.bottom) * 0.5 });
                    }
                });
            });
            return boxes;
        })()
        """) or []

        def auto_anchors(rx: float, ry: float, rw: float, rh: float, panel_name: str):
            if panel_name != "main":
                return 0.5, 0.5
            cx = rx + rw * 0.5
            cy = ry + rh * 0.5
            ax = 0.0 if cx < width * 0.36 else (1.0 if cx > width * 0.64 else 0.5)
            ay = 0.0 if cy < height * 0.22 else (1.0 if cy > height * 0.78 else 0.5)
            return ax, ay

        for sb in main_static_boxes:
            img = snap_rect(sb["x"], sb["y"], sb["w"], sb["h"], transparent=True)
            cropped, (cx, cy, cw, ch) = crop_alpha_tight(img, pad=int(round(2 * scale)))
            if cropped is not None and cw > 1 and ch > 1:
                key = packer.add(sb["id"], cropped)
                wx = round(sb["x"] + cx / scale)
                wy = round(sb["y"] + cy / scale)
                ww = round(cw / scale)
                wh = round(ch / scale)
                ax, ay = auto_anchors(wx, wy, ww, wh, "main")
                out_widgets.append({
                    "id": sb["id"], "panel": "main", "kind": "static",
                    "x": wx, "y": wy, "w": ww, "h": wh,
                    "anchor_x": ax, "anchor_y": ay,
                    "_uv_normal_key": key,
                })

        # 3. Bake EACH overlay panel's static chrome card (settings / controls / modal)
        for pn in meta.get("panels", []):
            pname = pn["name"]
            eval_js(f"""
            (() => {{
                document.querySelectorAll('.menu, .footer, [data-nova-static]').forEach(e => e.style.visibility = 'hidden');
                document.querySelectorAll('[data-nova-panel]').forEach(e => {{
                    e.style.display = (e.getAttribute('data-nova-panel') === {json.dumps(pname)}) ? 'block' : 'none';
                    e.style.visibility = (e.getAttribute('data-nova-panel') === {json.dumps(pname)}) ? 'visible' : 'hidden';
                }});
                document.querySelectorAll('[data-bake-uid], [data-bake-live]').forEach(e => e.style.visibility = 'hidden');
            }})()
            """)
            px = max(0.0, pn["x"] - 24.0)
            py = max(0.0, pn["y"] - 24.0)
            pw = min(width - px, pn["w"] + 48.0)
            ph = min(height - py, pn["h"] + 48.0)
            img = snap_rect(px, py, pw, ph, transparent=True)
            cropped, (cx, cy, cw, ch) = crop_alpha_tight(img, pad=2)
            if cropped is not None and cw > 1 and ch > 1:
                key = packer.add(f"panel_{pname}", cropped)
                out_widgets.append({
                    "id": f"panel_{pname}_bg", "panel": pname, "kind": "static",
                    "x": round(px + cx / scale, 2),
                    "y": round(py + cy / scale, 2),
                    "w": round(cw / scale, 2),
                    "h": round(ch / scale, 2),
                    "_uv_normal_key": key,
                })

        # 4. Bake EACH button's Normal + Hover/Active state tightly into the atlas!
        # Restore <nav> display so main menu buttons can be isolated cleanly one by one.
        eval_js("""
        (() => {
            const st = document.getElementById('__nova_bake_style');
            if (st) st.textContent = 'body::after, body::before { display: none !important; } * { transition: none !important; animation: none !important; }';
            document.querySelectorAll('nav').forEach(e => e.style.visibility = 'hidden');
            document.querySelectorAll('.menu, .footer, .live-fps, [data-nova-static], [data-nova-panel]').forEach(e => {
                e.style.visibility = 'hidden';
            });
            document.querySelectorAll('[data-nova-panel]').forEach(e => {
                e.style.background = 'transparent';
                e.style.borderColor = 'transparent';
                e.style.boxShadow = 'none';
            });
            document.querySelectorAll('[data-bake-uid], [data-bake-live]').forEach(e => e.style.visibility = 'hidden');
        })()
        """)

        doc_root = ws.call("DOM.getDocument", {"depth": 1})["root"]["nodeId"]

        for w in meta.get("widgets", []):
            if w["kind"] == "button":
                uid = w["uid"]
                wpanel = w["panel"]
                hide_txt = "true" if w.get("live_label", False) else "false"
                # Isolate ONLY this button's owning panel and hide ALL other panels/elements -> ZERO ghost bleed!
                # When live_label is true, hide button text so ONLY crisp chrome/borders/SVG icons are baked
                # while NOVA draws the text 1:1 pixel-hinted natively!
                eval_js(f"""
                (() => {{
                    document.querySelectorAll('[data-nova-panel]').forEach(p => {{
                        p.style.display = (p.getAttribute('data-nova-panel') === {json.dumps(wpanel)}) ? 'block' : 'none';
                        p.style.visibility = 'hidden';
                    }});
                    document.querySelectorAll('[data-bake-uid]').forEach(e => e.style.visibility = 'hidden');
                    const el = document.querySelector('[data-bake-uid={json.dumps(uid)}]');
                    if (el) {{
                        el.style.visibility = 'visible';
                        el.style.transform = 'none';
                        el.classList.remove('active');
                        if ({hide_txt}) {{ el.style.color = 'transparent'; el.style.textShadow = 'none'; }}
                    }}
                }})()
                """)
                pad = 4
                rx = max(0, int(round(w["x"])) - pad)
                ry = max(0, int(round(w["y"])) - pad)
                rw = min(width - rx, int(round(w["w"])) + pad * 2)
                rh = min(height - ry, int(round(w["h"])) + pad * 2)
                img_n = snap_rect(rx, ry, rw, rh, transparent=True)
                key_n = packer.add(f"btn_{uid}_n", img_n)

                # Capture Hover / Active state using CDP CSS.forcePseudoState + .active class
                q = ws.call("DOM.querySelector", {"nodeId": doc_root, "selector": f'[data-bake-uid="{uid}"]'})
                nid = q.get("nodeId", 0)
                if nid:
                    try:
                        ws.call("CSS.forcePseudoState", {"nodeId": nid, "forcedPseudoClasses": ["hover"]})
                    except Exception:
                        pass
                eval_js(f"""
                (() => {{
                    const el = document.querySelector('[data-bake-uid={json.dumps(uid)}]');
                    if (el) {{
                        el.classList.add('active');
                        el.style.transform = 'none';
                        if ({hide_txt}) {{ el.style.color = 'transparent'; el.style.textShadow = 'none'; }}
                    }}
                }})()
                """)
                img_h = snap_rect(rx, ry, rw, rh, transparent=True)
                key_h = packer.add(f"btn_{uid}_h", img_h)
                if nid:
                    try:
                        ws.call("CSS.forcePseudoState", {"nodeId": nid, "forcedPseudoClasses": []})
                    except Exception:
                        pass

                ax, ay = auto_anchors(rx, ry, rw, rh, w["panel"])
                out_widgets.append({
                    "id": w["id"],
                    "panel": w["panel"],
                    "kind": "button",
                    "x": rx, "y": ry, "w": rw, "h": rh,
                    "anchor_x": ax, "anchor_y": ay,
                    "hover_dx": w["hover_dx"],
                    "transition": w["transition"],
                    "font_size": w["font_size"],
                    "color": parse_css_rgba(w.get("color", ""), [0.90, 0.89, 0.85, 1.0]),
                    "hover_color": [1.0, 0.99, 0.96, 1.0],
                    "label": w["label"],
                    "live_label": bool(w.get("live_label", False)),
                    "label_x": w.get("label_x", 18.0),
                    "align_center": bool(w.get("align_center", False)),
                    "cmd": w["cmd"],
                    "open": w["open"],
                    "close": w["close"],
                    "toggle": w["toggle"],
                    "modal_title": w["modal_title"],
                    "modal_text": w["modal_text"],
                    **({"anim": w["anim"]} if w.get("anim") else {}),
                    "active": w["active"],
                    "_uv_normal_key": key_n,
                    "_uv_hover_key": key_h,
                    "_uv_active_key": key_h,
                })
            else:
                # Live interactive / dynamic slot (toggle, slider, choice, keybind, text, bar, image, notify, world)
                ax, ay = auto_anchors(w["x"], w["y"], w["w"], w["h"], w["panel"])
                entry = {
                    "id": w["id"],
                    "panel": w["panel"],
                    "kind": w["kind"],
                    "x": int(round(w["x"])), "y": int(round(w["y"])),
                    "w": int(round(w["w"])), "h": int(round(w["h"])),
                    "anchor_x": ax, "anchor_y": ay,
                    "align_center": bool(w.get("align_center", False)),
                    "font_size": w["font_size"],
                    "color": parse_css_rgba(w.get("color", ""), [0.92, 0.90, 0.85, 1.0]),
                    "label": w["label"],
                    "bind": w["bind"],
                }
                # Bake styled CSS card chrome for World Notifications & 3D World Marker templates!
                if w.get("bake_card", False):
                    uid = w["uid"]
                    wpanel = w["panel"]
                    eval_js(f"""
                    (() => {{
                        document.querySelectorAll('[data-nova-panel]').forEach(p => {{
                            p.style.display = (p.getAttribute('data-nova-panel') === {json.dumps(wpanel)}) ? 'block' : 'none';
                            p.style.visibility = 'hidden';
                        }});
                        document.querySelectorAll('[data-bake-uid], [data-bake-live]').forEach(e => e.style.visibility = 'hidden');
                        const el = document.querySelector('[data-bake-live={json.dumps(uid)}]');
                        if (el) {{
                            el.style.visibility = 'visible';
                            el.style.color = 'transparent';
                            el.style.textShadow = 'none';
                        }}
                    }})()
                    """)
                    rx = max(0, int(round(w["x"])))
                    ry = max(0, int(round(w["y"])))
                    rw = min(width - rx, int(round(w["w"])))
                    rh = min(height - ry, int(round(w["h"])))
                    if rw > 2 and rh > 2:
                        img_card = snap_rect(rx, ry, rw, rh, transparent=True)
                        # Only pack into atlas if the card actually drew non-transparent pixels!
                        if img_card.getchannel("A").getbbox() is not None:
                            entry["_uv_normal_key"] = packer.add(f"card_{uid}", img_card)
                if "fallback" in w:
                    entry["fallback"] = w["fallback"]
                if "fit" in w:
                    entry["fit"] = w["fit"]
                if "max_items" in w:
                    entry["max_items"] = w["max_items"]
                if "stack" in w:
                    entry["stack"] = w["stack"]
                if "gap" in w:
                    entry["gap"] = w["gap"]
                if "min" in w:
                    entry["min"] = w["min"]
                if "max" in w:
                    entry["max"] = w["max"]
                if "step" in w:
                    entry["step"] = w["step"]
                if "placeholder" in w:
                    entry["placeholder"] = w["placeholder"]
                if "max_length" in w:
                    entry["max_length"] = w["max_length"]
                if "cmd" in w:
                    entry["cmd"] = w["cmd"]
                if "thickness" in w:
                    entry["thickness"] = w["thickness"]
                if "start_deg" in w:
                    entry["start_deg"] = w["start_deg"]
                if "show_value" in w:
                    entry["show_value"] = w["show_value"]
                if "cols" in w:
                    entry["cols"] = w["cols"]
                if "cell_h" in w:
                    entry["cell_h"] = w["cell_h"]
                if "drag_swap" in w:
                    entry["drag_swap"] = w["drag_swap"]
                if "range_m" in w:
                    entry["range_m"] = w["range_m"]
                if "circular" in w:
                    entry["circular"] = w["circular"]
                if w.get("anim"):
                    entry["anim"] = w["anim"]
                out_widgets.append(entry)

        # Pack atlas and resolve UV rects
        atlas_img, uvs = packer.pack()
        atlas_img.save(out_png, format="PNG", optimize=True, compress_level=9)

        for ow in out_widgets:
            if "_uv_normal_key" in ow:
                ow["uv_normal"] = uvs[ow.pop("_uv_normal_key")]
            if "_uv_hover_key" in ow:
                ow["uv_hover"] = uvs[ow.pop("_uv_hover_key")]
            if "_uv_active_key" in ow:
                ow["uv_active"] = uvs[ow.pop("_uv_active_key")]

        manifest = {
            "version": 1,
            "source_html": str(html_abs),
            "atlas": atlas_name,
            "design_w": width,
            "design_h": height,
            "atlas_w": atlas_img.width,
            "atlas_h": atlas_img.height,
            "widgets": out_widgets,
        }
        out_json.write_text(json.dumps(manifest, indent=2), encoding="utf-8")

        elapsed = (time.perf_counter() - t0) * 1000.0
        png_kb = out_png.stat().st_size / 1024.0
        json_kb = out_json.stat().st_size / 1024.0
        print(f"[NOVA-WebBake] Baked '{html_abs.name}' in {elapsed:.0f} ms!")
        print(f"  Atlas:    {out_png} ({atlas_img.width}x{atlas_img.height}, {png_kb:.1f} KB)")
        print(f"  Manifest: {out_json} ({len(out_widgets)} widgets, {json_kb:.1f} KB)")
    finally:
        if ws:
            ws.close()
        try:
            proc.terminate()
            proc.wait(timeout=3)
        except Exception:
            try:
                proc.kill()
            except Exception:
                pass
        shutil.rmtree(user_dir, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser(description="NOVA-WebBake: Compile HTML/CSS/SVG into a fast GPU UI atlas + manifest.")
    ap.add_argument("html", help="Input .html file path")
    ap.add_argument("-o", "--output", help="Output .nui.json manifest path")
    ap.add_argument("--width", type=int, default=1920, help="Design viewport width (default 1920)")
    ap.add_argument("--height", type=int, default=1080, help="Design viewport height (default 1080)")
    ap.add_argument("--scale", type=float, default=2.0, help="Bake DPI scale (2.0 = AAA Retina SSAA)")
    ap.add_argument("--transparent", action="store_true", help="Skip photo backdrop (let NOVA 3D world shine behind)")
    args = ap.parse_args()

    out = args.output or str(Path(args.html).with_suffix(".nui.json"))
    bake_html(args.html, out, width=args.width, height=args.height, scale=args.scale, transparent_bg=args.transparent)


if __name__ == "__main__":
    main()
