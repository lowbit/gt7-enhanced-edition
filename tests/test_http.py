#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The payload's web server on this machine (make host): who gets an answer, what a form may say, and two pages that save Balance.
The save routes are not in this build."""
import json
import pathlib
import socket
import subprocess
import tempfile
import time
import urllib.error
import urllib.request

with socket.socket() as free:  # so that two copies of this test can run side by side
    free.bind(("127.0.0.1", 0))
    PORT = free.getsockname()[1]
root = pathlib.Path(__file__).resolve().parent.parent
program = root / "build" / "gt7-ee-host"


def ask(path, body=None, host=f"127.0.0.1:{PORT}", token=""):
    request = urllib.request.Request(f"http://127.0.0.1:{PORT}{path}", body, {"Host": host, "X-GT7-Token": token})
    try:
        with urllib.request.urlopen(request, timeout=10) as reply:
            return reply.status, reply.read()
    except urllib.error.HTTPError as error:
        return error.code, error.read()


def ready():
    for _ in range(100):
        try:
            return ask("/api/status")
        except OSError:
            time.sleep(0.05)
    raise SystemExit("the server does not answer")


with tempfile.TemporaryDirectory() as folder:
    server = subprocess.Popen([program, folder, str(PORT)], stdout=subprocess.DEVNULL)
    try:
        token = json.loads(ready()[1])["token"]
        for host in ("127.0.0.1", f"192.168.1.50:{PORT}", "localhost", f"localhost:{PORT}"):
            assert ask("/api/status", host=host)[0] == 200, host
        # Names, also those that only look like an address or like this machine.
        for host in ("example.com", f"example.com:{PORT}", "127.0.0.1.example.com", "localhost.example.com", "bad.cafe"):
            code, text = ask("/api/status", host=host)
            assert code == 400 and token.encode() not in text, host

        # A path that does not fit is refused, not cut.
        assert ask("/api/status?" + "x" * 115)[0] == 404 and ask("/api/status?" + "x" * 116)[0] == 400
        cases = [line.split(" | ") for line in (root / "tests/form_cases.txt").read_text(encoding="utf-8").splitlines() if line[0] != "#"]
        for route, known, body, _ in cases:
            if not route.startswith("career/"):  # not in this build: tests/test_saves.c
                if route == "live/free-camera":
                    assert ask("/api/config", b"patches=free_photo_camera", token=token)[0] == 200
                code, text = ask("/api/" + route, body.encode(), token=token)
                assert (code != 400) == (known == "yes"), (route, body, code, text)

        def save(revision, events):
            settings = {"revision": revision, "balance_rates": True, "balance_events": True, "balance_roulette": True, "rates": {}, "events": events, "roulette": {}}
            return ask("/api/mods", json.dumps(settings, separators=(",", ":")).encode(), token=token)

        # The report: only for the page, and plain text.
        assert ask("/api/report")[0] == 403
        code, text = ask("/api/report", token=token)
        assert code == 200 and text.startswith(b"GT7 Enhanced Edition report 1\nVersion: ") and b"\nBalance: pay rates on" in text and token.encode() not in text

        first = json.loads(ask("/api/mods")[1])["revision"]
        code, text = save(first, {"1001273": 40000})
        second = json.loads(text)["revision"]
        assert code == 200 and second != first
        assert save(first, {})[0] == 409
        assert json.loads(ask("/api/mods")[1])["events"]["yours"] == {"1001273": 40000}
        assert save(second, {})[0] == 200
        # The way out: only with the token, and nothing but the icon can be asked for.
        for _ in range(200):  # the answer arrives although nobody reads the body
            assert ask("/api/payload/stop", b"icon=remove")[0] == 403
        assert ask("/api/payload/stop", b"icon=other", token=token)[0] == 400
        assert ask("/api/payload/stop", b"icon=remove", token=token)[0] == 200
        assert server.wait(10) == 0
    finally:
        server.terminate()
        server.wait(10)
print("http: ok")
