"""Runs scripts in the real page, in an installed Chrome, Chromium or Edge without a window.

It uses its own empty profile in a temporary folder, never the person's own.
"""

import base64
import glob
import json
import os
import shutil
import socket
import struct
import subprocess
import tempfile
import time

PLACES = ["/Applications/Google Chrome.app/Contents/MacOS/Google Chrome", "/Applications/Chromium.app/Contents/MacOS/Chromium",
          "/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge",
          *(os.path.join(os.environ.get(v, "C:\\"), p) for v in ("ProgramFiles", "ProgramFiles(x86)") for p in ("Google\\Chrome\\Application\\chrome.exe", "Microsoft\\Edge\\Application\\msedge.exe"))]


def find():
    for n in ("google-chrome", "google-chrome-stable", "chromium", "chromium-browser", "microsoft-edge"):
        if shutil.which(n):
            return shutil.which(n)
    return next((p for p in PLACES if os.path.exists(p)), None)


class Page:
    """A page in a browser without a window."""
    def __init__(self, url, size=(1400, 860)):
        self.profile = tempfile.mkdtemp(prefix="quasivol-browser-")
        self.errors = []
        self.number = 0
        self.process = subprocess.Popen([find(), "--headless=new", "--remote-debugging-port=0", "--user-data-dir=" + self.profile, "--no-first-run", "--no-default-browser-check",
                                         "--disable-extensions", "--disable-background-networking", "--disable-component-update", "--disable-sync", "--mute-audio",
                                         "--enable-unsafe-swiftshader", *(["--no-sandbox"] if os.environ.get("CI") else []), f"--window-size={size[0]},{size[1]}", "about:blank"],
                                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            port = os.path.join(self.profile, "DevToolsActivePort")
            self.wait(lambda: os.path.exists(port) and open(port).read().count("\n") >= 1, 30, "the browser didn't start")
            number, where = open(port).read().split("\n")[:2]
            self.link = socket.create_connection(("127.0.0.1", int(number)), 240)
            self.link.sendall(f"GET {where} HTTP/1.1\r\nHost: 127.0.0.1:{number}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {base64.b64encode(os.urandom(16)).decode()}\r\nSec-WebSocket-Version: 13\r\n\r\n".encode())
            head = b""
            while b"\r\n\r\n" not in head:
                head += self.link.recv(1)
            self.session = None
            target = self.call("Target.createTarget", url="about:blank")["targetId"]
            self.session = self.call("Target.attachToTarget", targetId=target, flatten=True)["sessionId"]
            for d in ("Runtime", "Page", "Log"):
                self.call(d + ".enable")
            self.call("Emulation.setDeviceMetricsOverride", width=size[0], height=size[1], deviceScaleFactor=1, mobile=False)
            # For the tests: waits, and then until the page has been drawn again, which takes longer on a busy computer.
            self.call("Page.addScriptToEvaluateOnNewDocument", source="""window.rested = ms => new Promise(f => setTimeout(() => {
                const late = setTimeout(f, 5000); requestAnimationFrame(() => requestAnimationFrame(() => { clearTimeout(late); f(); })); }, ms));""")
            self.call("Page.navigate", url=url)
        except BaseException:
            self.close()
            raise

    @staticmethod
    def wait(f, seconds, message):
        end = time.time() + seconds
        while time.time() < end:
            if f():
                return
            time.sleep(0.05)
        raise AssertionError(message)

    def take(self, n):
        data = b""
        while len(data) < n:
            part = self.link.recv(n - len(data))
            if not part:
                raise AssertionError("the browser closed")
            data += part
        return data

    def call(self, method, **params):
        self.number += 1
        body = {"id": self.number, "method": method, "params": params}
        if self.session:
            body["sessionId"] = self.session
        data, key = json.dumps(body).encode(), os.urandom(4)
        size = bytes([0x80 | len(data)]) if len(data) < 126 else b"\xfe" + struct.pack(">H", len(data)) if len(data) < 65536 else b"\xff" + struct.pack(">Q", len(data))
        self.link.sendall(b"\x81" + size + key + bytes(b ^ key[i % 4] for i, b in enumerate(data)))
        while True:
            text = b""
            while True:
                a, b = self.take(2)
                n = b & 127
                n = struct.unpack(">H", self.take(2))[0] if n == 126 else struct.unpack(">Q", self.take(8))[0] if n == 127 else n
                part = self.take(n)
                if a & 15 < 3:
                    text += part
                    if a & 128:
                        break
            m = json.loads(text)
            if m.get("method") == "Runtime.exceptionThrown":
                d = m["params"]["exceptionDetails"]
                self.errors.append(d.get("exception", {}).get("description") or d.get("text"))
            elif m.get("method") == "Runtime.consoleAPICalled" and m["params"]["type"] == "error":
                self.errors.append(" ".join(str(x.get("description") or x.get("value")) for x in m["params"]["args"]))
            elif m.get("id") == self.number:
                if "error" in m:
                    raise AssertionError(f"{method}: {m['error']['message']}")
                return m["result"]

    def js(self, code):
        """Runs the body of an async function in the page and returns what it returns."""
        r = self.call("Runtime.evaluate", expression="(async () => {" + code + "})()", awaitPromise=True, returnByValue=True)
        if "exceptionDetails" in r:
            raise AssertionError(r["exceptionDetails"]["exception"].get("description", "failed")[:800])
        return r["result"].get("value")

    def picture(self, path):
        with open(path, "wb") as f:
            f.write(base64.b64decode(self.call("Page.captureScreenshot", format="png")["data"]))

    def close(self):
        self.process.terminate()
        try:
            self.process.wait(10)
        except subprocess.TimeoutExpired:
            self.process.kill()
        for _ in range(20):
            shutil.rmtree(self.profile, ignore_errors=True)
            if not glob.glob(self.profile):
                break
            time.sleep(0.1)
