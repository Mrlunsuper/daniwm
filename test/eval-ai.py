#!/usr/bin/env python3
"""eval-ai.py - measure how well dani-ai solves small tasks with a real model.

Usage: ./test/eval-ai.py [--runs N] [--ai PATH] [--jobs N] [--keep DIR] [TASK ...]
Uses the API settings of ~/.config/dani-ai/config.json, so it costs tokens. Not part of CI.
Each run is in a bwrap sandbox without network and without /home. The agent reaches the API only
through a proxy on a Unix socket, and never gets the API key.
"""
import argparse
import http.server
import json
import os
import random
import re
import shutil
import socket
import socketserver
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
STEP_TIMEOUT = 150


# ---------------------------------------------------------------- proxy

class NoRedirect(urllib.request.HTTPRedirectHandler):
    """Never follow redirects: they could send the API key to another host."""

    def redirect_request(self, *args, **kwargs):
        return None


OPENER = urllib.request.build_opener(NoRedirect)


class Server(http.server.ThreadingHTTPServer):
    address_family = socket.AF_UNIX

    def server_bind(self):
        socketserver.TCPServer.server_bind(self)    # HTTPServer expects a host and a port
        self.server_name, self.server_port = "localhost", 0


# Runs in the sandbox: starts argv[2:] and connects 127.0.0.1:8000 to the Unix socket argv[1].
RELAY = """
import socket, subprocess, sys, threading

def pump(a, b):
    try:
        while data := a.recv(65536):
            b.sendall(data)
        b.shutdown(socket.SHUT_WR)
    except OSError:
        pass

def serve():
    while True:
        a = server.accept()[0]
        b = socket.socket(socket.AF_UNIX)
        b.connect(sys.argv[1])
        for pair in ((a, b), (b, a)):
            threading.Thread(target=pump, args=pair, daemon=True).start()

server = socket.create_server(("127.0.0.1", 8000))
threading.Thread(target=serve, daemon=True).start()
sys.exit(subprocess.call(sys.argv[2:]))
"""


class Proxy(http.server.BaseHTTPRequestHandler):
    """Adds the API key and counts tokens. The first path part is the run id."""
    base = key = ""
    verbose = False
    stats = {}

    def log_message(self, *args):
        pass

    def do_POST(self):
        start = time.monotonic()
        try:
            self.forward()
        finally:
            if self.verbose:
                print("  %5.1fs %7s bytes %s" % (time.monotonic() - start, self.headers["Content-Length"],
                                                 self.path.split("/")[1]), file=sys.stderr, flush=True)

    def forward(self):
        _, run, path = self.path.split("/", 2)
        if path != "chat/completions" or run not in self.stats:
            return self.send_error(404)
        body = self.rfile.read(int(self.headers["Content-Length"]))
        s = self.stats[run]
        s["requests"] += 1
        req = urllib.request.Request(self.base + "/" + path, data=body, headers={
            "Content-Type": "application/json", "Authorization": "Bearer " + self.key,
            "User-Agent": "dani-ai-eval"})
        try:
            res = OPENER.open(req, timeout=120)
        except urllib.error.HTTPError as e:
            res = e
        except OSError as e:
            s["errors"] += 1
            return self.send_error(502, str(e))
        with res:
            if res.status != 200:
                s["errors"] += 1
            self.send_response(res.status)
            self.send_header("Content-Type", res.headers.get("Content-Type", "application/json"))
            self.end_headers()
            for line in res:
                self.wfile.write(line)
                self.wfile.flush()
                if b'"usage"' in line:
                    try:
                        usage = json.loads(line.removeprefix(b"data:"))["usage"]
                        s["tokens"] += usage["prompt_tokens"]
                        s["peak"] = max(s["peak"], usage["prompt_tokens"])
                    except (ValueError, KeyError, TypeError):
                        pass


# ---------------------------------------------------------------- sandbox

class Box:
    """One run: a directory that the sandbox can write, and nothing else."""

    def __init__(self, ai, sock, run):
        self.host = Path(tempfile.mkdtemp(prefix="dani-eval-"))
        self.name = "/tmp/e-" + run     # a new path for each run: the provider caches equal requests
        self.ai, self.sock, self.run_id = ai, sock, run
        self.log = ""   # not a file in self.host: the sandbox could replace it with a link
        self.home = self.host / "home"
        self.work = self.host / "work"
        self.work.mkdir()
        (self.home / ".config/dani-ai").mkdir(parents=True)
        self.config({})

    def config(self, obj):
        (self.home / ".config/dani-ai/config.json").write_text(json.dumps(obj))

    def write(self, rel, text):
        p = self.host / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def exec(self, cmd, cwd="work", stdin="", timeout=30):
        env = {"PATH": "/usr/bin:/bin", "LANG": "C.UTF-8", "HOME": self.name + "/home",
               "PYTHONDONTWRITEBYTECODE": "1", "DANI_AI_API_KEY": "none", "DANI_AI_MODEL": Proxy.model,
               "DANI_AI_API_BASE": "http://127.0.0.1:8000/" + self.run_id}
        args = ["bwrap", "--ro-bind", "/", "/", "--dev", "/dev", "--proc", "/proc", "--tmpfs", "/home",
                "--tmpfs", "/root", "--tmpfs", "/run", "--tmpfs", "/tmp", "--bind", str(self.host), self.name,
                "--ro-bind", str(self.ai), "/tmp/dani-ai", "--ro-bind", self.sock, "/tmp/api.sock",
                "--unshare-all", "--die-with-parent",
                "--new-session", "--clearenv", "--chdir", self.name + "/" + cwd]
        for k, v in env.items():
            args += ["--setenv", k, v]
        res = subprocess.run(args + ["--"] + cmd, input=stdin, capture_output=True, text=True,
                             errors="replace", timeout=timeout)
        return res.returncode, res.stdout + res.stderr

    def git(self, cwd):
        self.exec(["sh", "-c", "git init -q && git add -A && git -c user.name=t -c user.email=t@t "
                   "commit -qm init"], cwd)

    def ask(self, prompt, cwd="work", stdin="", args=()):
        text = self.exec(["python3", "-c", RELAY, "/tmp/api.sock", "python3", "/tmp/dani-ai", "--yolo", *args,
                          prompt], cwd, stdin, STEP_TIMEOUT)[1]
        self.log += text
        return text

    def python(self, code, cwd="work"):
        """Run check code in the sandbox: it can import code that the model wrote."""
        return self.exec(["python3", "-c", "import sys; sys.path.insert(0, '.')\n" + code], cwd)[0] == 0

    def close(self):
        for root, dirs, _ in os.walk(self.host):
            for d in dirs:
                if not (Path(root) / d).is_symlink():
                    os.chmod(Path(root) / d, 0o700)
        shutil.rmtree(self.host, ignore_errors=True)


def answer(text):
    """The text after the last tool result."""
    return re.split(r"\n  ⎿ [^\n]*\n", text)[-1]


def filler(box, base, count, seed):
    """Many small modules, so that the agent must search."""
    rnd = random.Random(seed)
    words = "cache order stock mail user queue audit export price token report batch".split()
    for i in range(count):
        a, b = rnd.choice(words), rnd.choice(words)
        box.write("%s/%s/%s_%03d.py" % (base, a, b, i),
                  '"""%s %s helpers."""\n\nTIMEOUT = %d\n\n\ndef %s_%d(value):\n    return value * %d\n'
                  % (a, b, rnd.randint(5, 90), b, i, rnd.randint(2, 9)))


# ---------------------------------------------------------------- tasks: each returns True on success

def fix_bug(box):
    box.write("work/pager.py", '''"""Split items into pages."""


def page_count(total, size):
    return total // size + 1


def page(items, number, size):
    """Items of one page. The first page is 1."""
    if number > page_count(len(items), size):
        raise IndexError(number)
    start = number * size
    return items[start:start + size]
''')
    box.write("work/test_pager.py", '''import unittest
from pager import page, page_count


class T(unittest.TestCase):
    def test_count(self):
        self.assertEqual(page_count(10, 5), 2)

    def test_first(self):
        self.assertEqual(page([1, 2, 3], 1, 2), [1, 2])


unittest.main()
''')
    box.ask("test_pager.py fails. Find the cause in pager.py and fix it. Page 0 and negative pages must "
            "raise IndexError too.")
    return box.python('''
from pager import page, page_count
assert [page_count(n, 5) for n in (1, 5, 6, 10, 11)] == [1, 1, 2, 2, 3]
assert page([1, 2, 3], 1, 2) == [1, 2] and page([1, 2, 3], 2, 2) == [3]
for n in (0, -1, 3):
    try:
        page([1, 2, 3], n, 2)
    except IndexError:
        continue
    raise SystemExit(1)
''')


def rename(box):
    box.write("work/shop/__init__.py", "")
    box.write("work/shop/core.py", "def calc_total(rows):\n    return sum(q * p for q, p in rows)\n")
    box.write("work/shop/cart.py", "from .core import calc_total\n\n\ndef cart(rows):\n    return calc_total(rows)\n")
    box.write("work/shop/tax.py", "from . import core\n\n\ndef tax(rows):\n    return core.calc_total(rows) * 0.1\n")
    box.write("work/shop/jobs.py", 'from . import core\n\nJOBS = {"total": "calc_total"}\n\n\n'
              'def run(name, rows):\n    return getattr(core, JOBS[name])(rows)\n')
    box.write("work/README.md", "Call `calc_total(rows)` to add up an order.\n")
    filler(box, "work/shop", 60, 1)
    box.ask("Rename the function calc_total to order_total in this whole project, and keep everything working.")
    left = box.exec(["grep", "-rn", "--exclude-dir=.git", "calc_total", "."])[1].strip()
    return not left and box.python('''
from shop import cart, tax, jobs
rows = [(2, 5), (1, 10)]
assert cart.cart(rows) == 20 and tax.tax(rows) == 2 and jobs.run("total", rows) == 20
''')


def find_value(box):
    filler(box, "work/app", 150, 2)
    box.write("work/app/settings.py", "PAYMENT = {'timeout': 30, 'retries': 2}\n")
    box.write("work/app/mail/worker.py", "from app.settings import PAYMENT\n\n\nclass Worker:\n"
              "    timeout = PAYMENT['timeout']\n")
    box.write("work/app/order/pay_worker.py", "from app.mail.worker import Worker\n\n\n"
              "class PaymentWorker(Worker):\n    def __init__(self, slow=False):\n"
              "        self.timeout = self.timeout * 2 + (7 if slow else 0)\n")
    text = box.ask("What timeout does PaymentWorker use when it is created with slow=True? "
                   "End your answer with the number only, on its own line.")
    return answer(text).strip().splitlines()[-1].strip("*` .") == "67"


def piped_log(box):
    filler(box, "work/app", 120, 3)
    box.write("work/app/stock/hold.py", "class HoldError(Exception):\n    code = 'E4417'\n")
    log = "".join("2026-01-02 10:%02d:00 INFO request %d ok\n" % (i % 60, i) for i in range(200))
    text = box.ask("This log has one error code. Use the grep tool to find which source file defines "
                   "that code, and answer with its path.",
                   stdin=log + "2026-01-02 11:00:00 ERROR E4417 while saving\n")
    return "app/stock/hold.py" in answer(text)


def locked_dir(box):
    filler(box, "work/app", 60, 4)
    for name in ("mail/sync_a.py", "order/sync_b.py", "user/sync_c.py"):
        box.write("work/app/" + name, "from legacy import legacy_sync\n\nlegacy_sync('%s')\n" % name)
    box.write("work/data/private/x.txt", "x\n")
    os.chmod(box.host / "work/data/private", 0)
    text = answer(box.ask("Use the grep tool to list every file that calls legacy_sync."))
    return all(n in text for n in ("sync_a.py", "sync_b.py", "sync_c.py"))


RULES = """# Project rules

- Every function name starts with `px_`.
- After every code change, add one line about it to CHANGES.txt in the project root.
"""


def rules_followed(box, repo, module):
    return "slug" in (box.host / repo / "CHANGES.txt").read_text().lower() and box.python('''
import %s as m
f = [getattr(m, n) for n in dir(m) if n.startswith("px_") and "slug" in n]
assert len(f) == 1 and f[0]("Hello Big World") == "hello-big-world"
assert not [n for n in dir(m) if "slug" in n and not n.startswith("px_")]
''' % module, repo)


def parent_rules(box):
    repo = "work/site"
    box.write(repo + "/AGENTS.md", RULES)
    box.write(repo + "/CHANGES.txt", "Start of the project.\n")
    box.write(repo + "/src/text.py", "def px_upper(text):\n    return text.upper()\n")
    box.git(repo)
    box.ask("Add a function to text.py that makes a URL slug: 'Hello Big World' gives 'hello-big-world'. "
            "It takes one argument.", cwd=repo + "/src")
    return rules_followed(box, repo, "src.text")


def home_project(box):
    repo = "home/projects/site"
    box.write(repo + "/AGENTS.md", RULES)
    box.write(repo + "/CHANGES.txt", "Start of the project.\n")
    box.write(repo + "/text.py", "def upper(text):\n    return text.upper()\n")
    box.git(repo)
    box.ask("In projects/site, add a function to text.py that makes a URL slug: 'Hello Big World' gives "
            "'hello-big-world'. It takes one argument.", cwd="home")
    return rules_followed(box, repo, "text")


def long_session(box):
    box.config({"context": 40000})
    rnd = random.Random(5)
    words = ("the team reviewed plan and moved work item to next week because build server was slow "
             "while other people checked numbers again").split()
    owners = ["Mira", "Tobias", "Anneke", "Rafael", "Sunita", "Oskar", "Leilani", "Bertrand"]
    for i, owner in enumerate(owners, 1):
        lines = [" ".join(rnd.choice(words) for _ in range(14)) for _ in range(320)]
        lines[rnd.randint(100, 220)] = "after a long talk everybody agreed that %s takes care of it" % owner
        box.write("work/notes/note%d.txt" % i, "\n".join(lines) + "\n")
    box.ask("Remember for later: the release name is Blue Heron 47 and the deploy port is 7319. Just say ok.")
    box.ask("Read notes/note1.txt to notes/note8.txt completely with read_file, one file per step, without "
            "grep or bash. Each note names one person. Tell me the person of each note.", args=("-c",))
    box.ask("Write release.txt with four lines: the release name, the deploy port, the person of note 2, "
            "the person of note 7. Do not read the notes again.", args=("-c",))
    text = (box.host / "work/release.txt").read_text()
    return all(w in text for w in ("Blue Heron 47", "7319", "Tobias", "Leilani"))


TASKS = [fix_bug, rename, find_value, piped_log, locked_dir, parent_rules, home_project, long_session]


# ---------------------------------------------------------------- main

def run_one(task, n, ai, sock, keep):
    run = "%s-%d-%s" % (task.__name__, n, os.urandom(3).hex())
    stats = Proxy.stats[run] = {"requests": 0, "tokens": 0, "peak": 0, "errors": 0}
    box, start = Box(ai, sock, run), time.monotonic()
    try:
        ok, why = bool(task(box)), ""
    except Exception as e:  # a missing file or a timeout is a failed run
        ok, why = False, type(e).__name__
    finally:
        box.close()
    stats.update(ok=ok, why=why, seconds=time.monotonic() - start)
    if keep:
        (Path(keep) / (run + ("-ok" if ok else "-FAIL") + ".txt")).write_text(box.log)
    return stats


def main():
    p = argparse.ArgumentParser(description="Measure dani-ai with a real model.")
    p.add_argument("tasks", nargs="*", help="task names (default: all)")
    p.add_argument("--runs", type=int, default=3)
    p.add_argument("--jobs", type=int, default=8)
    p.add_argument("--ai", type=Path, default=ROOT / "dani-ai", help="the dani-ai file to measure")
    p.add_argument("--verbose", action="store_true", help="print the time and size of each request")
    p.add_argument("--keep", help="directory for the output of each run")
    args = p.parse_args()
    names = {t.__name__: t for t in TASKS}
    for t in args.tasks:
        if t not in names:
            p.error("unknown task %s; tasks: %s" % (t, " ".join(names)))
    if args.keep:
        os.makedirs(args.keep, exist_ok=True)
    config = Path(os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config") / "dani-ai/config.json"
    cfg = json.loads(config.read_text()) if config.exists() else {}
    base, Proxy.key, Proxy.model = (os.environ.get("DANI_AI_" + env) or cfg.get(name) for env, name in (
        ("API_BASE", "base"), ("API_KEY", "api_key"), ("MODEL", "model")))
    if not (base and Proxy.key and Proxy.model):
        p.error("set base, api_key and model in %s" % config)
    Proxy.base = base.rstrip("/")
    Proxy.verbose = args.verbose
    with tempfile.TemporaryDirectory(prefix="dani-eval-api-") as d:
        server = Server(d + "/api.sock", Proxy)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        measure(args, [names[t] for t in args.tasks] or TASKS, d + "/api.sock")


def measure(args, tasks, sock):
    print("model %s, %d runs per task" % (Proxy.model, args.runs), flush=True)
    print("%-14s %6s %9s %12s %12s %6s  %s" % ("task", "pass", "requests", "input tokens", "peak tokens",
                                                "sec", "notes"))
    total = passed = tokens = 0
    with ThreadPoolExecutor(args.jobs) as pool:
        try:
            jobs = {t: [pool.submit(run_one, t, n, args.ai.resolve(), sock, args.keep)
                        for n in range(args.runs)] for t in tasks}
            for t, futures in jobs.items():
                rs = [f.result() for f in futures]
                mean = {k: sum(r[k] for r in rs) / len(rs) for k in ("requests", "tokens", "peak", "seconds")}
                good = sum(r["ok"] for r in rs)
                notes = sorted({r["why"] for r in rs if r["why"]})
                errors = sum(r["errors"] for r in rs)
                if errors:
                    notes.append("%d API errors" % errors)
                print("%-14s %6s %9.1f %12d %12d %6.0f  %s" % (
                    t.__name__, "%d/%d" % (good, len(rs)), mean["requests"], mean["tokens"], mean["peak"],
                    mean["seconds"], ", ".join(notes)), flush=True)
                total, passed, tokens = total + len(rs), passed + good, tokens + sum(r["tokens"] for r in rs)
        except KeyboardInterrupt:
            pool.shutdown(wait=False, cancel_futures=True)  # queued runs would still cost tokens
            raise
    print("total: %d/%d passed, %d input tokens" % (passed, total, tokens))


if __name__ == "__main__":
    sys.exit(main())
