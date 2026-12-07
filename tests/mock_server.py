# Minimal mock of the RomM 5.x endpoints the Miyoo client uses.
import base64, email.parser, hashlib, io, json, struct, sys, time, zlib, zipfile
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler
from urllib.parse import urlparse, parse_qs, unquote

TOKEN = "tok-123"
DEVTOKEN = "dev-tok"
import os
STATE = dict(polls=0, queue=["r1", "r2", "r3"] if os.environ.get("MOCK_QUEUE") == "1" else [])
QUEUE = {"r1": 2, "r2": 4, "r3": 7}  # request id -> rom id (4 is placed first by "already" test)
PLATFORMS = [
    dict(id=1, slug="gba", fs_slug="gba", name="Game Boy Advance", display_name="Game Boy Advance", rom_count=3),
    dict(id=2, slug="snes", fs_slug="snes", name="Super Nintendo Entertainment System", display_name="Super Nintendo", rom_count=2),
    dict(id=3, slug="psx", fs_slug="psx", name="PlayStation", display_name="PlayStation", rom_count=1),
    dict(id=4, slug="3do", fs_slug="3do", name="3DO Interactive Multiplayer", display_name="3DO", rom_count=1),
    dict(id=5, slug="n64", fs_slug="n64", name="Nintendo 64", display_name="Nintendo 64", rom_count=0),
]
for i in range(20):
    PLATFORMS.append(dict(id=100+i, slug="gb", fs_slug="gb", name="Game Boy %d" % i, display_name="Game Boy pile %02d" % i, rom_count=60+i))

def rom(id, pid, name, fs, size, summary, genres, year, regions, multi=False):
    p = next(p for p in PLATFORMS if p["id"] == pid)
    return dict(id=id, platform_id=pid, name=name, fs_name=fs, fs_name_no_ext=fs.rsplit(".",1)[0],
        platform_slug=p["slug"], platform_fs_slug=p["fs_slug"], platform_display_name=p["display_name"],
        fs_size_bytes=size, has_multiple_files=multi, files=[{}]*(3 if multi else 1),
        path_cover_small="/assets/romm/resources/roms/%d/cover/small.png?ts=2026-12-05 15:51:00.123456+00:00" % id, path_cover_large="/assets/romm/resources/roms/%d/cover/big.png?ts=2026-12-05 15:51:00.123456+00:00" % id,
        url_cover="", regions=regions, summary=summary, updated_at="2026-12-01T10:00:00.000000+00:00",
        metadatum=dict(genres=genres, companies=["Nintendo"], first_release_date=int(time.mktime((year,6,1,0,0,0,0,0,0)))*1000))

LOREM = ("A young hero sets out to rescue the princess and save the kingdom from an ancient evil. "
         "Explore dungeons, solve puzzles and collect the pieces of the legendary relic. ") * 4
ROMS = [
    rom(1, 1, "The Minish Cap Adventure", "Minish Adventure (Europe).gba", 16*1024*1024, LOREM, ["Adventure","Action"], 2004, ["Europe"]),
    rom(2, 1, "Metroid-like Fusion", "Fusion (USA).gba", 8*1024*1024, "Short summary.", ["Platform"], 2002, ["USA"]),
    rom(3, 1, "Advance Wars Without A Cover", "Advance Wars (USA).gba", 4*1024*1024, None, ["Strategy"], 2001, ["USA"]),
    rom(4, 2, "Super Metroid", "Super Metroid (Japan, USA).sfc", 3*1024*1024, "Samus returns.", ["Shooter","Platform"], 1994, ["Japan","USA"]),
    rom(5, 2, "Chrono Trigger with a really very long name that does not fit", "Chrono Trigger (USA).sfc", 4*1024*1024, LOREM, ["RPG"], 1995, ["USA"]),
    rom(6, 3, "Final Fantasy VII", "Final Fantasy VII (Europe)", 2*1024*1024, "Three discs.", ["RPG"], 1997, ["Europe"], multi=True),
    rom(7, 4, "Road Rash", "Road Rash (USA).iso", 1024*1024, "Bikes.", ["Racing"], 1994, ["USA"]),
]
ROMS[0]["md5_hash"] = hashlib.md5(b"minish").hexdigest()  # on the card as another file
ROMS[4]["md5_hash"] = hashlib.md5(b"chrono").hexdigest()  # found by its file, named otherwise on the card
# Saves in RomM (MOCK_SAVES=1): save id -> dict; what each device last synced
SAVES = {}
SYNCED = {}  # (device, save id) -> content hash
if os.environ.get("MOCK_SAVES") == "1":
    for sid, rid, emu, data in ((11, 4, "Snes9x", b"metroid-server"), (12, 1, "gpSP", b"minish-server"), (13, 3, "gpSP", b"aw-same")):
        SAVES[sid] = dict(id=sid, rom_id=rid, slot="autosave", emulator=emu, data=data, content_hash=hashlib.md5(data).hexdigest(),
                          file_name="save [2026-12-01].srm", updated_at="2026-12-01T10:00:00Z")
SESSION = [0]

# GitHub releases for the app's update: /gh/<case>/releases/latest
def update_zip():
    b = io.BytesIO(); z = zipfile.ZipFile(b, "w")
    z.writestr("App/RomM/romm", "#!/bin/sh\necho new-version\n")
    z.writestr("App/RomM/launch.sh", "#!/bin/sh\n# new launcher\n")
    z.writestr("App/RomM/config.json", "{}")
    z.writestr("Icons/Default/app/romm.png", png(8, 8, 1))
    z.close(); return b.getvalue()
def release(case):
    tag = {"new": "v1.1.0", "same": "v1.0.0", "bad": "v1.1.0"}[case]
    base = "http://127.0.0.1:8080/gh/%s/download/" % case
    return dict(tag_name=tag, assets=[
        dict(name="RomM.zip", size=len(update_zip()), browser_download_url=base + "RomM.zip"),
        dict(name="RomM.zip.md5", size=45, browser_download_url=base + "RomM.zip.md5")])
UPLOADS = {}  # upload id -> platform, name, size, chunks, parts
SCANNED = {}  # platform id -> games uploaded, counted at the next scan

def negotiate(body):
    dev = body.get("device_id"); ops = []; seen = set()
    scope = set(body.get("rom_ids") or []) | {s["rom_id"] for s in body["saves"]}
    for c in body["saves"]:
        sv = next((s for s in SAVES.values() if s["rom_id"] == c["rom_id"] and s["slot"] == c["slot"]), None)
        base = dict(rom_id=c["rom_id"], file_name=c["file_name"], slot=c["slot"], emulator=c.get("emulator"))
        if not sv:
            ops.append(dict(base, action="upload", save_id=None, reason="new")); continue
        seen.add(sv["id"]); last = SYNCED.get((dev, sv["id"]))
        base.update(save_id=sv["id"], emulator=sv["emulator"], server_updated_at=sv["updated_at"], server_content_hash=sv["content_hash"])
        if c["content_hash"] == sv["content_hash"]:
            SYNCED[(dev, sv["id"])] = sv["content_hash"]; ops.append(dict(base, action="no_op", reason="same"))
        elif last == sv["content_hash"]: ops.append(dict(base, action="upload", reason="client changed"))
        elif last == c["content_hash"]: ops.append(dict(base, action="download", reason="server changed"))
        else: ops.append(dict(base, action="conflict", reason="both changed"))
    for sv in SAVES.values():
        if sv["id"] in seen or sv["rom_id"] not in scope or SYNCED.get((dev, sv["id"])) == sv["content_hash"]: continue
        ops.append(dict(action="download", rom_id=sv["rom_id"], save_id=sv["id"], file_name=sv["file_name"], slot="autosave",
                        emulator=sv["emulator"], reason="not on client", server_updated_at=sv["updated_at"], server_content_hash=sv["content_hash"]))
    SESSION[0] += 1
    sys.stderr.write("mock: NEGOTIATE " + json.dumps(body) + " -> " + json.dumps([(o["action"], o["rom_id"]) for o in ops]) + "\n")
    return dict(session_id=SESSION[0], operations=ops, total_upload=0, total_download=0, total_conflict=0, total_no_op=0, total_delete=0)

# MOCK_CHANGED=1: a game renamed and one added since the device's last look, MOCK_DROP=1: one removed
if os.environ.get("MOCK_CHANGED") == "1":
    ROMS[1]["fs_name"] = "Fusion (USA) (Rev 1).gba"; ROMS[1]["fs_name_no_ext"] = "Fusion (USA) (Rev 1)"; ROMS[1]["updated_at"] = "2026-12-06T09:00:00.000000+00:00"
    ROMS.append(dict(ROMS[2], id=8, fs_name="My Hack.gba", fs_name_no_ext="My Hack", updated_at="2026-12-06T09:30:00.000000+00:00"))
if os.environ.get("MOCK_DROP") == "1":
    ROMS.pop(2)
for i in range(130):
    ROMS.append(rom(1000+i, 100, "Pile game %03d" % i, "Pile %03d.gb" % i, 65536, "", [], 1990, []))

def png(w, h, seed):
    raw = bytearray()
    for y in range(h):
        raw += b"\0"
        for x in range(w):
            raw += bytes([(x*200//w + seed*50) % 256, (y*200//h) % 256, (seed*90) % 256])
    def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t+d) & 0xffffffff)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes(raw))) + chunk(b"IEND", b"")

class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1" # connections kept open, as RomM's
    def log_message(self, f, *a): sys.stderr.write("mock: " + (f % a) + "\n")
    def send(self, code, body, ctype="application/json"):
        if isinstance(body, (dict, list)): body = json.dumps(body).encode()
        self.send_response(code); self.send_header("Content-Type", ctype); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def authed(self):
        a = self.headers.get("Authorization", "")
        if a in ("Bearer " + TOKEN, "Bearer " + DEVTOKEN): return True
        if a.startswith("Basic ") and base64.b64decode(a[6:]).decode() == "senku:secret": return True
        return False
    def do_POST(self):
        u = urlparse(self.path); q = parse_qs(u.query)
        raw = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        if u.path == "/api/saves":
            if not self.authed(): return self.send(401, {})
            msg = email.parser.BytesParser().parsebytes(b"Content-Type: " + self.headers["Content-Type"].encode() + b"\r\n\r\n" + raw)
            part = next(p for p in msg.get_payload() if p.get_param("name", header="content-disposition") == "saveFile")
            data = part.get_payload(decode=True); rid = int(q["rom_id"][0]); dev = q.get("device_id", [""])[0]
            sys.stderr.write("mock: UPLOAD rom=%d emulator=%s slot=%s name=%s overwrite=%s session=%s data=%s\n" % (rid, q["emulator"][0], q["slot"][0], part.get_filename(), q.get("overwrite", ["false"])[0], q.get("session_id", [""])[0], data.decode(errors="replace")))
            sv = next((s for s in SAVES.values() if s["rom_id"] == rid and s["slot"] == q["slot"][0]), None)
            sid = sv["id"] if sv else 100 + len(SAVES)
            h = hashlib.md5(data).hexdigest()
            if q.get("content_hash", [""])[0] != h: return self.send(400, dict(detail="hash mismatch"))
            SAVES[sid] = dict(id=sid, rom_id=rid, slot=q["slot"][0], emulator=q["emulator"][0], data=data, content_hash=h, file_name=part.get_filename(), updated_at="2026-12-05T12:00:00Z")
            SYNCED[(dev, sid)] = h
            return self.send(201, dict(id=sid))
        body = json.loads(raw or b"{}")
        if u.path.startswith("/api/roms/upload/") or u.path == "/api/tasks/scan":
            if not self.authed(): return self.send(401, dict(detail="Not authenticated"))
        if u.path == "/api/roms/upload/start":
            h = self.headers; name = body.get("filename") or h["x-upload-filename"]
            if any(r["fs_name"] == name for r in ROMS): return self.send(400, dict(detail="File %s already exists" % name))
            uid = "up-%d" % (len(UPLOADS) + 1)
            UPLOADS[uid] = dict(platform=int(h["x-upload-platform"]), name=name, size=int(h["x-upload-total-size"]), chunks=int(h["x-upload-total-chunks"]), parts={})
            sys.stderr.write("mock: UPLOAD-START %s platform=%s name=%s size=%s chunks=%s header-name=%s\n" % (uid, h["x-upload-platform"], name, h["x-upload-total-size"], h["x-upload-total-chunks"], h["x-upload-filename"]))
            return self.send(201, dict(upload_id=uid))
        if u.path.startswith("/api/roms/upload/") and u.path.endswith("/complete"):
            up = UPLOADS[u.path.split("/")[4]]
            if len(up["parts"]) != up["chunks"]: return self.send(400, dict(detail="Missing chunks"))
            data = b"".join(up["parts"][i] for i in range(up["chunks"]))
            if len(data) != up["size"]: return self.send(400, dict(detail="Assembled file size mismatch"))
            sys.stderr.write("mock: UPLOAD-DONE platform=%d name=%s size=%d md5=%s\n" % (up["platform"], up["name"], len(data), hashlib.md5(data).hexdigest()))
            SCANNED[up["platform"]] = SCANNED.get(up["platform"], 0) + 1
            return self.send(201, b"", "text/plain")
        if u.path.startswith("/api/roms/upload/") and u.path.endswith("/cancel"):
            sys.stderr.write("mock: UPLOAD-CANCEL %s\n" % u.path)
            return self.send(204, b"", "text/plain")
        if u.path == "/api/tasks/scan":
            sys.stderr.write("mock: SCAN " + json.dumps(body) + "\n")
            for pl in PLATFORMS:  # the uploaded games counted by the scan
                if pl["id"] in body.get("platforms", []): pl["rom_count"] += SCANNED.pop(pl["id"], 0)
            return self.send(200, dict(task_name="scan", task_id="t-1", status="queued"))
        if u.path == "/api/sync/negotiate":
            if not self.authed(): return self.send(401, {})
            return self.send(200, negotiate(body))
        if u.path.startswith("/api/sync/sessions/"):
            sys.stderr.write("mock: COMPLETE " + u.path + " " + json.dumps(body) + "\n")
            return self.send(200, dict(session=dict(id=1)))
        if u.path == "/api/auth/device/init":
            sys.stderr.write("mock: init " + json.dumps(body) + "\n")
            return self.send(201, dict(device_code="dc-1", user_code="K7P4QX7Z", verification_path="/pair/device", verification_path_complete="/pair/device?user_code=K7P4QX7Z", expires_in=600, interval=5))
        if u.path == "/api/auth/device/token":
            STATE["polls"] += 1
            if STATE["polls"] < 3: return self.send(400, dict(detail="authorization_pending"))
            return self.send(200, dict(access_token=DEVTOKEN, device_id="dev-42", scopes=[], expires_at=None))
        if not self.authed(): return self.send(401, dict(detail="Not authenticated"))
        if u.path == "/api/platforms":
            sys.stderr.write("mock: ADD-PLATFORM " + json.dumps(body) + "\n")
            names = dict(atari2600="Atari 2600")
            if body.get("fs_slug") not in names: return self.send(400, dict(detail="Platform not supported"))
            pl = dict(id=200, slug=body["fs_slug"], fs_slug=body["fs_slug"], name=names[body["fs_slug"]], display_name=names[body["fs_slug"]], rom_count=0)
            PLATFORMS.append(pl)
            return self.send(200, pl)
        if u.path == "/api/devices":
            sys.stderr.write("mock: register " + json.dumps(body) + "\n")
            return self.send(201, dict(device_id="dev-basic", name=body.get("name"), created_at="now"))
        if u.path.endswith("/installs/claim"):
            items = [dict(id=r, user_id=1, device_id=u.path.split("/")[3], rom_id=QUEUE[r], file_ids=[], status="taken", reason=None, created_at="", updated_at="") for r in STATE["queue"]]
            STATE["queue"] = []
            return self.send(200, items)
        if u.path == "/api/client-tokens/exchange":
            if body.get("code") == "ABC123": return self.send(200, dict(id=1, name="miyoo", raw_token=TOKEN))
            return self.send(400, dict(detail="invalid code"))
        self.send(404, {})
    def do_PUT(self):
        raw = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        if self.path.startswith("/api/roms/upload/"):
            if not self.authed(): return self.send(401, {})
            up = UPLOADS[self.path.split("/")[4]]; i = int(self.headers["x-chunk-index"])
            up["parts"][i] = raw
            sys.stderr.write("mock: UPLOAD-CHUNK %d %d bytes\n" % (i, len(raw)))
            return self.send(200, dict(received=len(up["parts"]), total=up["chunks"]))
        body = json.loads(raw or b"{}")
        sys.stderr.write("mock: REPORT " + self.path + " " + json.dumps(body) + "\n")
        if not self.authed(): return self.send(401, {})
        self.send(200, dict(status=body.get("status")))
    def do_GET(self):
        u = urlparse(self.path); q = parse_qs(u.query)
        if u.path == "/api/heartbeat": return self.send(200, dict(SYSTEM=dict(VERSION="5.4.1"), DEVICE_INSTALL=dict(ENABLED=True, EXCLUDED_PLATFORM_SLUGS=[])))
        if u.path.startswith("/gh/"):
            case = u.path.split("/")[2]
            sys.stderr.write("mock: GITHUB %s ua=%s auth=%s\n" % (u.path, self.headers.get("User-Agent"), self.headers.get("Authorization")))
            if u.path.endswith("/releases/latest"): return self.send(200, release(case))
            if u.path.endswith("/RomM.zip"): return self.send(200, update_zip(), "application/zip")
            if u.path.endswith("/RomM.zip.md5"):
                h = hashlib.md5(update_zip() + (b"x" if case == "bad" else b"")).hexdigest()
                return self.send(200, (h + "  RomM.zip\n").encode(), "text/plain")
        if u.path.startswith("/assets/romm/resources/roms/"):
            rid = int(u.path.split("/")[5])
            sys.stderr.write("mock: COVER %s port=%d\n" % (u.path, self.client_address[1]))
            if rid == 3: return self.send(404, b"", "text/plain")
            # MOCK_SLOW_COVER=<id>: that cover takes 4 s (a slow server or Wi-Fi)
            if str(rid) == os.environ.get("MOCK_SLOW_COVER"):
                time.sleep(4)
                sys.stderr.write("mock: COVER-DONE %d\n" % rid)
                try: return self.send(200, png(264, 352, rid), "image/png")
                except OSError: return
            if rid == 1: return self.send(404, b"", "text/plain") # none: no other place tried
            return self.send(200, png(264, 352, rid), "image/png")
        if not self.authed(): return self.send(401, dict(detail="Not authenticated"))
        if u.path == "/api/roms/by-hash" or (u.path == "/api/roms" and "search_term" in q) or (u.path.startswith("/api/roms/") and u.path.count("/") == 3):
            sys.stderr.write("mock: LOOKUP %s port=%d\n" % (u.path, self.client_address[1]))
        if u.path == "/api/users/me": return self.send(200, dict(username="senku"))
        if u.path == "/api/platforms": return self.send(200, PLATFORMS)
        if u.path == "/api/saves":
            return self.send(200, [dict((k, v) for k, v in s.items() if k != "data") for s in SAVES.values() if s["slot"] == q.get("slot", ["autosave"])[0]])
        if u.path.startswith("/api/saves/") and u.path.endswith("/content"):
            sv = SAVES[int(u.path.split("/")[3])]; SYNCED[(q.get("device_id", [""])[0], sv["id"])] = sv["content_hash"]
            sys.stderr.write("mock: SAVE-DOWNLOAD %d device=%s session=%s\n" % (sv["id"], q.get("device_id", [""])[0], q.get("session_id", [""])[0]))
            return self.send(200, sv["data"], "application/octet-stream")
        if u.path == "/api/roms":
            items = ROMS
            if "platform_ids" in q: items = [r for r in items if r["platform_id"] == int(q["platform_ids"][0])]
            if "updated_after" in q: items = [r for r in items if r["updated_at"] > q["updated_after"][0]]
            if "search_term" in q: items = [r for r in items if all(w in (r["name"] + " " + r["fs_name"]).lower() for w in q["search_term"][0].lower().split())]
            off = int(q.get("offset", ["0"])[0]); lim = int(q.get("limit", ["50"])[0])
            return self.send(200, dict(items=items[off:off+lim], total=len(items), limit=lim, offset=off))
        if u.path == "/api/roms/by-hash":
            r = next((r for r in ROMS if r.get("md5_hash") == q.get("md5_hash", [""])[0]), None)
            sys.stderr.write("mock: BY-HASH %s -> %s\n" % (q.get("md5_hash", [""])[0], r and r["id"]))
            return self.send(200, r) if r else self.send(404, dict(detail="Rom not found"))
        if u.path.startswith("/api/roms/") and u.path.count("/") == 3:
            rid = int(u.path.split("/")[3])
            return self.send(200, next(r for r in ROMS if r["id"] == rid))
        if u.path.startswith("/api/roms/") and "/content/" in u.path:
            rid = int(u.path.split("/")[3]); r = next(r for r in ROMS if r["id"] == rid)
            if r["has_multiple_files"]:
                b = io.BytesIO(); z = zipfile.ZipFile(b, "w")
                for n in ("disc1.bin", "disc1.cue", "game.m3u"): z.writestr(n, b"x" * 100000)
                z.close(); data = b.getvalue()
            else:
                data = b"\0" * r["fs_size_bytes"]
            self.send_response(200); self.send_header("Content-Length", str(len(data))); self.end_headers()
            step = max(1, len(data)//40)
            for i in range(0, len(data), step):
                self.wfile.write(data[i:i+step]); time.sleep(0.05)
            return
        self.send(404, dict(detail="no route " + u.path))

ThreadingHTTPServer(("0.0.0.0", 8080), H).serve_forever()
