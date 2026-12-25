#!/usr/bin/env python3
"""Starts the installed app as a person would and checks that it opens its own window, and ends with it.
   python3 tests/app_window.py PROGRAM [ARGUMENTS]      needs a screen (or xvfb-run) and Edge, Chrome or Chromium"""
import os
import subprocess
import sys
import tempfile
import time


def processes():
    """Command line and number of every process."""
    if os.name == "nt":
        ask = "Get-CimInstance Win32_Process | ForEach-Object { \"$($_.ProcessId)`t$($_.CommandLine)\" }"
        text = subprocess.run(["powershell", "-NoProfile", "-Command", ask], capture_output=True, encoding="utf8", errors="replace").stdout
        rows = [line.split("\t", 1) for line in text.splitlines() if "\t" in line]
    else:
        text = subprocess.run(["ps", "-axww", "-o", "pid=,command="], capture_output=True, encoding="utf8", errors="replace").stdout
        rows = [line.split(None, 1) for line in text.splitlines() if len(line.split(None, 1)) == 2]
    return [(int(n), c) for n, c in rows]


def wait(what, test, seconds):
    """Asks `test` again and again until it answers, and fails after some seconds."""
    end = time.time() + seconds
    while time.time() < end:
        found = test()
        if found:
            return found
        time.sleep(0.5)
    sys.exit(f"FAILED: {what}")


data = tempfile.mkdtemp(prefix="quasivol-window-")
profile = os.path.join(data, "window")
same = lambda c: profile.replace("\\", "/").lower() in c.replace("\\", "/").lower()
app = subprocess.Popen(sys.argv[1:], env=dict(os.environ, QUASIVOL_DATA=data), stdin=subprocess.DEVNULL)
# The page has its own picture process once it is really shown.
wait("no window was opened", lambda: any(same(c) and "--type=renderer" in c for _, c in processes()), 60)
time.sleep(8)
main = [(n, c) for n, c in processes() if same(c) and "--app=http://127.0.0.1" in c and "--type=" not in c]
if not main:
    sys.exit("FAILED: the window closed by itself")
port = main[0][1].split("--app=http://127.0.0.1:")[1].split("/")[0]
import http.client  # noqa: E402


def answers():
    """Whether the program still answers."""
    try:
        c = http.client.HTTPConnection("127.0.0.1", int(port), timeout=5)
        c.request("GET", "/")
        c.getresponse().read()
        return True
    except OSError:
        return False


if not answers():
    sys.exit("FAILED: the program behind the window doesn't answer")
if os.name == "nt":
    subprocess.run(["taskkill", "/PID", str(main[0][0]), "/T", "/F"], capture_output=True)
else:
    os.kill(main[0][0], 15)
wait("the program goes on after the window was closed", lambda: not answers(), 20)
app.wait(20)
print("ok       the window opens, works, and ends the program when it is closed")
