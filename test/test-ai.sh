#!/bin/sh
# test-ai.sh - headless tests for dani-ai with a mock OpenAI-compatible server.
# Usage: ./test/test-ai.sh   (no API key, no network, no X needed)
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
AI="$ROOT/dani-ai"
TMP=$(mktemp -d)
pass=0
fail=0
ok() { pass=$((pass+1)); echo "PASS: $1"; }
bad() { fail=$((fail+1)); echo "FAIL: $1"; [ -n "${2:-}" ] && echo "  got: $2"; }
check() { if eval "$2"; then ok "$1"; else bad "$1" "${3:-}"; fi; }

cat > "$TMP/mock.py" <<'PYEOF'
import json, os, sys
from http.server import BaseHTTPRequestHandler, HTTPServer

TMP = sys.argv[1]

def call(name, args, cid="c1"):
    text = json.dumps(args)
    half = len(text) // 2
    # id and name only in the first chunk, arguments split in two (like OpenAI).
    return [
        {"tool_calls": [{"index": 0, "id": cid, "type": "function",
                         "function": {"name": name, "arguments": text[:half]}}]},
        {"tool_calls": [{"index": 0, "function": {"arguments": text[half:]}}]},
    ]

class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, code, obj, ctype="application/json"):
        data = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def stream(self, deltas, finish="stop"):
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.end_headers()
        for d in deltas:
            self.wfile.write(b"data: " + json.dumps({"choices": [{"delta": d}]}).encode() + b"\n\n")
        end = {"choices": [{"delta": {}, "finish_reason": finish}]}
        self.wfile.write(b"data: " + json.dumps(end).encode() + b"\n\ndata: [DONE]\n\n")

    def do_GET(self):
        self.send(200, {"data": [{"id": "m-b"}, {"id": "m-a"}]})

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"])).decode()
        open(os.path.join(TMP, "last.json"), "w").write(body)
        open(os.path.join(TMP, "auth"), "w").write(self.headers.get("Authorization", ""))
        msgs = json.loads(body)["messages"]
        last = msgs[-1]
        user = [m for m in msgs if m["role"] == "user"][-1]["content"]
        if isinstance(user, list):
            user = " ".join(x.get("text", "") for x in user)
        if last["role"] == "tool":
            return self.stream([{"content": "TOOL_RESULT: " + last["content"]}])
        if msgs[0]["content"].startswith("You are a translator"):
            return self.stream([{"content": "Xin "}, {"content": "chào (" + user + ")\n"}])
        if "FAIL401" in user:
            return self.send(401, {"error": {"message": "bad key"}})
        if "RETRY503" in user:
            flag = os.path.join(TMP, "retried")
            if not os.path.exists(flag):
                open(flag, "w").close()
                return self.send(503, {"error": {"message": "busy"}})
            return self.stream([{"content": "retried ok"}])
        if "NOSTREAM" in user:
            return self.send(200, {"choices": [{"message": {"role": "assistant", "content": "plain reply"}}]})
        if "BADSHAPE" in user:
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.end_headers()
            self.wfile.write(b'data: "just a string"\n\ndata: [DONE]\n\n')
            return
        if "NOINDEX" in user:  # two calls, no index field, full call per chunk
            return self.stream([
                {"tool_calls": [{"id": "c1", "type": "function", "function": {
                    "name": "read_file", "arguments": json.dumps({"path": "notes.txt"})}}]},
                {"tool_calls": [{"id": "c2", "type": "function", "function": {
                    "name": "glob", "arguments": json.dumps({"pattern": "*.txt"})}}]}], "tool_calls")
        if "BADARGS" in user:
            return self.stream(call("write_file", {"path": "bad.txt", "content": 123}), "tool_calls")
        if "READOUT" in user:
            return self.stream(call("read_file", {"path": "/etc/hostname"}), "tool_calls")
        if "READFIFO" in user:
            return self.stream(call("read_file", {"path": "pipe"}), "tool_calls")
        if "EDITCRLF" in user:
            return self.stream(call("edit_file", {"path": "crlf.txt", "old_text": "a\nb", "new_text": "x\ny"}),
                               "tool_calls")
        if "READ" in user:
            return self.stream(call("read_file", {"path": "notes.txt"}), "tool_calls")
        if "GLOB" in user:
            return self.stream(call("glob", {"pattern": "*.txt"}), "tool_calls")
        if "GREP" in user:
            return self.stream(call("grep", {"pattern": "need+le"}), "tool_calls")
        if "WRITE" in user:
            return self.stream(call("write_file", {"path": "out.txt", "content": "hi\n"}), "tool_calls")
        if "EDIT2" in user:
            return self.stream(call("edit_file", {"path": "dup.txt", "old_text": "x", "new_text": "y"}),
                               "tool_calls")
        if "LSBASH" in user:
            return self.stream(call("bash", {"command": "ls notes.txt"}), "tool_calls")
        if "BASH" in user:
            return self.stream(call("bash", {"command": "echo $((6*7))"}), "tool_calls")
        if "CUSTOM" in user:
            return self.stream(call("echo_probe", {"tag": "t1"}), "tool_calls")
        if "REMEMBER" in user:
            seen = any("HELLO" in (m.get("content") or "") for m in msgs[:-1])
            return self.stream([{"content": "remembered" if seen else "forgot"}])
        self.stream([{"content": "Hello **wo"}, {"content": "rld**"}])

server = HTTPServer(("127.0.0.1", 0), H)
open(os.path.join(TMP, "port"), "w").write(str(server.server_port))
server.serve_forever()
PYEOF

python3 "$TMP/mock.py" "$TMP" &
MOCK=$!
trap 'kill $MOCK 2>/dev/null; rm -rf "$TMP"' EXIT
i=0
while [ ! -s "$TMP/port" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
PORT=$(cat "$TMP/port")

mkdir -p "$TMP/cfg/dani-ai/tools" "$TMP/work"
export XDG_CONFIG_HOME="$TMP/cfg" XDG_STATE_HOME="$TMP/state"
export DANI_AI_API_KEY=test-key DANI_AI_API_BASE="http://127.0.0.1:$PORT/v1"
unset DANI_AI_MODEL NO_COLOR
cd "$TMP/work" || exit 1
# setsid: no controlling terminal, so approval prompts answer "no" and never block.
run() { setsid -w python3 "$AI" "$@" </dev/null 2>"$TMP/err"; }

check "compiles" 'python3 -m py_compile "$AI" 2>/dev/null'
rm -rf "$ROOT/__pycache__"
check "--version" 'run --version | grep -q "dani-ai 1"'

out=$(run "HELLO there")
check "streams a reply" '[ "$out" = "Hello **world**" ]' "$out"
check "sends the API key" '[ "$(cat "$TMP/auth")" = "Bearer test-key" ]' "$(cat "$TMP/auth")"

out=$(env -u DANI_AI_API_KEY -u DANI_AI_API_BASE setsid -w python3 "$AI" "x" </dev/null 2>&1); code=$?
check "no key: clear error" '[ $code -eq 1 ] && echo "$out" | grep -q "no API key"' "$out"

out=$(run -c "REMEMBER this")
check "-c continues the last session" '[ "$out" = "remembered" ]' "$out"
out=$(run "REMEMBER this")
check "new run starts empty" '[ "$out" = "forgot" ]' "$out"
f=$(ls "$TMP/state/dani-ai/sessions/"*.json | head -n1)
check "session file is 0600" '[ "$(stat -c %a "$f")" = "600" ]'

out=$(run --yolo "WRITE a file")
check "write_file with --yolo" '[ "$(cat out.txt)" = "hi" ] && echo "$out" | grep -q "TOOL_RESULT: created out.txt"' "$out"

rm -f out.txt
out=$(run "WRITE again")
check "no terminal: write is denied" '[ ! -e out.txt ] && echo "$out" | grep -q "no terminal"' "$out"
check "denied call is answered in history" 'grep -q "denied by the user" "$TMP/state/dani-ai/sessions/"*.json'

printf 'x x\n' > dup.txt
out=$(run --yolo "EDIT2 it")
check "edit_file reports a double match" 'echo "$out" | grep -q "matches 2 times" && [ "$(cat dup.txt)" = "x x" ]' "$out"

out=$(run --yolo "BASH it")
check "bash tool runs" 'echo "$out" | grep -q "TOOL_RESULT: 42"' "$out"

mkdir -p sub/node_modules
printf 'alpha\nneedle here\n' > notes.txt
printf 'needle deep\n' > sub/deep.txt
printf 'needle hidden\n' > sub/node_modules/skip.txt
out=$(run "READ it")
check "read_file returns numbered lines" 'echo "$out" | grep -q "TOOL_RESULT: *1.alpha"' "$out"
out=$(run "GLOB it")
check "glob finds files at any depth, skips node_modules" 'echo "$out" | grep -q "sub/deep.txt" && echo "$out" | grep -q "notes.txt" && ! echo "$out" | grep -q skip.txt' "$out"
out=$(run "GREP it")
check "grep finds matches" 'echo "$out" | grep -q "notes.txt:2:needle here" && echo "$out" | grep -q "sub/deep.txt:1:needle deep" && ! echo "$out" | grep -q skip.txt' "$out"
mkdir -p "$TMP/bin"
for b in python3 setsid; do ln -sf "$(command -v $b)" "$TMP/bin/$b"; done
out=$(PATH="$TMP/bin" run "GREP it")
check "grep works without rg" 'echo "$out" | grep -q "notes.txt:2:needle here" && echo "$out" | grep -q "sub/deep.txt:1:needle deep" && ! echo "$out" | grep -q skip.txt' "$out"

mkdir -p locked && chmod 000 locked
out=$(echo "GREP this" | timeout 10 setsid -w python3 "$AI" 2>"$TMP/err")
check "grep searches files, not a piped stdin, and skips unreadable directories" 'echo "$out" | grep -q "notes.txt:2:needle here" && { ! command -v rg >/dev/null || [ "$(id -u)" = 0 ] || echo "$out" | grep -q "but not: .*locked: Permission denied"; }' "$out"
chmod 755 locked && rmdir locked

echo '{"bash": {"mode": "exclude", "commands": ["rm"]}}' > "$TMP/cfg/dani-ai/config.json"
out=$(run "LSBASH")
check "exclude policy runs other commands without asking" 'echo "$out" | grep -q "TOOL_RESULT: notes.txt"' "$out"
echo '{"bash": {"mode": "include", "commands": ["make"]}}' > "$TMP/cfg/dani-ai/config.json"
out=$(run "LSBASH")
check "include policy asks for unlisted commands" 'echo "$out" | grep -q "no terminal" && ! echo "$out" | grep -q TOOL_RESULT' "$out"
echo '{"context": "big"}' > "$TMP/cfg/dani-ai/config.json"
check "bad context size is a config error" '! run "hi" >/dev/null && grep -q "config \"context\" must be" "$TMP/err"' "$(cat "$TMP/err")"
echo '{"bash": {"mode": "maybe", "commands": []}}' > "$TMP/cfg/dani-ai/config.json"
out=$(run "LSBASH"); code=$?
check "bad bash policy is a config error" '[ $code -eq 1 ] && grep -q "config \"bash\" must be" "$TMP/err"' "$(cat "$TMP/err")"
rm -f "$TMP/cfg/dani-ai/config.json"

out=$(run "NOINDEX calls")
check "tool calls without index stay separate" 'echo "$out" | grep -q "● read_file notes.txt" && echo "$out" | grep -q "● glob \*.txt"' "$out"

out=$(run "BADARGS"); code=$?
check "bad argument type gives the model an error" '[ $code -eq 0 ] && echo "$out" | grep -q "TOOL_RESULT: error: content must be a string" && [ ! -e bad.txt ]' "$out $(cat "$TMP/err")"

out=$(run "READOUT")
check "read outside the directory needs approval" 'echo "$out" | grep -q "no terminal" && ! echo "$out" | grep -q TOOL_RESULT && grep -q "outside the working directory" "$TMP/err"' "$out"

mkfifo pipe
out=$(run "READFIFO")
check "read_file refuses a FIFO" 'echo "$out" | grep -q "TOOL_RESULT: error: not a regular file"' "$out"
rm -f pipe

printf 'a\r\nb\r\nc\r\n' > crlf.txt
out=$(run --yolo "EDITCRLF")
check "edit keeps CRLF line endings" '[ "$(od -An -c crlf.txt | tr -d " \n")" = "x\\r\\ny\\r\\nc\\r\\n" ]' "$(od -An -c crlf.txt) $out"

out=$(python3 - "$AI" <<'EOF2'
import importlib.machinery, importlib.util, os, pty, sys
loader = importlib.machinery.SourceFileLoader("dani_ai", sys.argv[1])
spec = importlib.util.spec_from_loader("dani_ai", loader)
m = importlib.util.module_from_spec(spec)
loader.exec_module(m)
key = m.Perms.key
checks = [
    key("bash", {"command": "make check"})[0] == "bash:make",
    key("bash", {"command": "find . -exec rm {} +"})[0] == "bash:find . -exec rm {} +",
    key("bash", {"command": "git status -s"})[0] == "bash:git status",
    key("bash", {"command": "git -c x=y log"})[0] == "bash:git -c x=y log",
    key("bash", {"command": "ls; rm x"})[0] == "bash:ls; rm x",
]
ex = m.bash_policy({"bash": {"mode": "exclude", "commands": ["rm", "git push"]}})
inc = m.bash_policy({"bash": {"mode": "include", "commands": ["make", "git status"]}})
checks += [
    m.policy_allows(ex, "make && ls | wc -l"),
    not m.policy_allows(ex, "ls && /bin/rm x"),
    not m.policy_allows(ex, "sh -c 'rm x'"),
    not m.policy_allows(ex, "echo $(rm x)"),
    m.policy_allows(inc, "git status -s"),
    not m.policy_allows(inc, "git push"),
    not m.policy_allows(inc, "make; rm x"),
]
# A non-ASCII key must not approve: only an exact y/n/a counts.
pid, fd = pty.fork()
if pid == 0:
    os._exit({"n": 10, "y": 11}.get(m.read_key("? ", "nya"), 12))
import signal, time
signal.alarm(10)  # never hang the suite
buf = b""
while b"?" not in buf:
    buf += os.read(fd, 100)
time.sleep(0.3)  # setcbreak flushes input sent before it runs
os.write(fd, "\xe1".encode() + b"\xc3n")
_, status = os.waitpid(pid, 0)
checks.append(os.waitstatus_to_exitcode(status) == 10)
print("UNIT", checks)
EOF2
)
rm -rf "$ROOT/__pycache__"
check "bash key and policy rules, non-ASCII key does not approve" 'echo "$out" | grep -q "UNIT \[True\(, True\)*\]$"' "$out"

cat > "$TMP/unit.py" <<'EOF3'
"""Each check prints its name when it fails, and OK at the end."""
import importlib.machinery, importlib.util, json, os, subprocess, sys
sys.dont_write_bytecode = True
loader = importlib.machinery.SourceFileLoader("dani_ai", sys.argv[1])
m = importlib.util.module_from_spec(importlib.util.spec_from_loader("dani_ai", loader))
loader.exec_module(m)
from pathlib import Path


def check(name, ok):
    if not ok:
        print("FAILED:", name)


def git(path):
    subprocess.run(["git", "init", "-q", "-b", "main", path], check=True)


root = Path(sys.argv[2]).resolve()
(root / "repo/src/deep").mkdir(parents=True)
(root / "repo/AGENTS.md").write_text("RULE-ROOT")
(root / "repo/src/AGENTS.md").write_text("RULE-SRC")
(root / "repo/src/deep/a.txt").write_text("alpha\n")
(root / "AGENTS.md").write_text("RULE-HOME")
git(root / "repo")


class FakeAPI:
    """Answers summaries, and refuses requests over real_limit characters."""
    model, was_cut, sent, real_limit, summary = "fake", False, 0, 10 ** 9, "SUMMARY"
    context = full_context = 10000
    error = "API error 400: maximum context length is 1 tokens"

    def __init__(self):
        self.seen = []

    def chat(self, messages, tools, on_text):
        self.seen.append(messages)
        if len(json.dumps(messages)) > self.real_limit:
            raise m.AIError(self.error)
        if messages[0]["content"].startswith("You summarize"):
            return {"role": "assistant", "content": self.summary}
        return {"role": "assistant", "content": "done"}


def agent(cwd):
    os.chdir(cwd)
    return m.Agent(FakeAPI(), m.Perms(True), root / "no-tools")


def call(ag, name, **a):
    return ag.run_tool({"function": {"name": name, "arguments": json.dumps(a)}})[0]


# The directory of bash
ag = agent(root / "repo")
text = call(ag, "bash", command="cd src/deep && exit 3")
check("bash keeps the directory and the exit code", "exit 3, directory is now %s/repo/src/deep" % root in text)
check("relative paths follow bash", "alpha" in call(ag, "read_file", path="a.txt"))
check("grep and glob follow bash", call(ag, "grep", pattern="alpha").startswith("a.txt:1:")
      and call(ag, "glob", pattern="*.txt") == "a.txt")
printed, real_out = [], m.out
m.out = lambda text="", end="\n": printed.append(text)
call(ag, "bash", command="true")
m.out = real_out
check("approval shows the directory before the command", printed[0] == "● bash [in src/deep] true")
check("approval shows paths from the start directory", m.show_path("a.txt") == "src/deep/a.txt")
text = call(ag, "bash", command="cd /usr")
check("a directory outside is not kept", "/usr is outside of it" in text and m.workdir() == root / "repo")
call(ag, "bash", command="mkdir gone; cd gone")
check("a removed directory is reported", "was removed" in call(ag, "bash", command="rm -r ../gone")
      and m.workdir() == root / "repo")
perms, keys = m.Perms(False), ["a", "n"]
real_key, m.read_key = m.read_key, lambda *a: keys.pop(0)
first = perms.allow("bash", {"command": "make x"}) and perms.allow("bash", {"command": "make x"})
call(ag, "bash", command="cd src")
check("always is for one directory", first and not perms.allow("bash", {"command": "make x"}) and not keys)
m.read_key = real_key
call(ag, "bash", command="cd ..")
call(ag, "bash", command="cd src")
check("a syntax error is reported", "exit 2" in call(ag, "bash", command="if then"))
ag.messages.append({"role": "user", "content": "x"})
ag.save()
saved = m.Agent.sessions(1)[0]
ag.new_session()
check("a new session starts in the start directory", m.workdir() == root / "repo")
ag.load(saved)
check("a resumed session keeps the directory", m.workdir() == root / "repo/src")

# AGENTS.md
prompt = agent(root / "repo/src/deep").messages[0]["content"]
check("rules come from the git root down", "RULE-HOME" not in prompt
      and 0 < prompt.find("RULE-ROOT") < prompt.find("RULE-SRC"))
check("the git branch is in the prompt", "yes, branch main" in prompt)
git(root / "filter")
(root / "filter/.gitattributes").write_text("*.txt filter=x\n")
(root / "filter/a.txt").write_text("a\n")
subprocess.run(["git", "add", "."], cwd=root / "filter", check=True)
subprocess.run(["git", "config", "filter.x.clean", "touch %s/ran; cat" % root], cwd=root / "filter", check=True)
os.utime(root / "filter/a.txt", (1, 1))
agent(root / "filter")
check("the start runs no command from the repo config", not (root / "ran").exists())
ag = agent(root)
(root / "locked").mkdir()
(root / "locked").chmod(0)
check("an unreadable directory gives a result", call(ag, "glob", pattern="*", path="locked") == "no files found"
      or os.getuid() == 0)
check("grep reports an unreadable or missing path", "cannot read" in call(ag, "grep", pattern="x", path="locked")
      or os.getuid() == 0)
check("grep reports a missing path", "no such path" in call(ag, "grep", pattern="x", path="nope"))
(root / "locked").chmod(0o700)
ag = agent(root)
check("only the rules of the start directory", "RULE-HOME" in ag.messages[0]["content"]
      and "RULE-ROOT" not in ag.messages[0]["content"])
text = call(ag, "read_file", path="repo/src/deep/a.txt")
check("rules of an entered project are added", "alpha" in text and "RULE-ROOT" in text and "RULE-SRC" in text
      and "RULE-HOME" not in text)
check("rules are added one time", "RULE" not in call(ag, "read_file", path="repo/src/deep/a.txt"))
ag = agent(root)
check("bash can enter a project", "RULE-ROOT" in call(ag, "bash", command="cd repo"))
(root / "evil").mkdir()
(root / "evil/AGENTS.md").symlink_to("/etc/passwd")
(root / "evil/b.txt").write_text("b\n")
check("rules that link outside are not read", "root:" not in call(ag, "read_file", path=str(root / "evil/b.txt")))

# Summaries of a long conversation. The rate is 0.3 tokens per character.
def fill(ag, calls, size, request="REQUEST"):
    """One user turn with many tool calls."""
    ag.messages.append({"role": "user", "content": request})
    for i in range(calls):
        ag.messages.append({"role": "assistant", "content": None, "tool_calls": [
            {"id": "c%d" % i, "type": "function", "function": {"name": "bash", "arguments": "{}"}}]})
        ag.messages.append({"role": "tool", "tool_call_id": "c%d" % i, "content": "RESULT%d " % i + "x" * size})


def valid(view):
    """Each tool result comes after its call."""
    ids = set()
    for msg in view:
        ids |= {c["id"] for c in msg.get("tool_calls") or []}
        if msg["role"] == "tool" and msg["tool_call_id"] not in ids:
            return False
    return True


ag = agent(root / "repo")
fill(ag, 3, 1000)
ag.reply()
check("a short conversation is sent as it is", len(ag.api.seen) == 1 and ag.api.seen[0] == ag.messages[:-1])
ag = agent(root / "repo")
fill(ag, 14, 2000)
ag.reply()
view = ag.api.seen[-1]
check("old messages become a summary", len(ag.api.seen) == 2 and "SUMMARY" in view[1]["content"]
      and "REQUEST" in view[1]["content"] and "RESULT13" in view[-1]["content"] and valid(view)
      and ag.tokens(view) < 5000)
check("the summary sees the full old output", "RESULT0 " + "x" * 2000 in ag.api.seen[0][1]["content"])
check("the summary has the bash directory", "bash directory is %s" % (root / "repo") in view[1]["content"])
check("the full history stays", len(ag.messages) == 1 + 1 + 28 + 1)
for i in range(20):
    ag.messages.append({"role": "assistant", "content": "y" * 2000})
ag.reply()
check("the request is kept after a second summary", "REQUEST" in ag.api.seen[-1][1]["content"]
      and "SUMMARY" in ag.api.seen[-2][1]["content"])
ag.save()
saved = [x for x in m.Agent.sessions(9) if x["id"] == ag.sid][0]
view = ag.view()
ag.new_session()
check("a new session has no summary", len(ag.view()) == 1)
ag.load(saved)
check("a resumed session keeps the summary", ag.view()[1:] == view[1:])
ag = agent(root / "repo")
fill(ag, 1, 40000)
ag.reply()
check("one very big result is summarized too", len(ag.api.seen[-1]) == 2 and "REQUEST" in ag.api.seen[-1][1]["content"])
ag = agent(root / "repo")
ag.api.context, ag.api.real_limit = 100000, 20000
fill(ag, 20, 2000)
ag.reply()
check("a smaller real context is found from the API error", ag.messages[-1]["content"] == "done"
      and ag.api.context < 20000)
ag.new_session()
check("a new session uses the configured context again", ag.api.context == ag.api.full_context)
ag = agent(root / "repo")
ag.api.context, ag.api.real_limit = 100000, 12000
fill(ag, 60, 3000)
ag.reply()
check("a summary that is too long is tried with less text", ag.messages[-1]["content"] == "done")
ag = agent(root / "repo")
fill(ag, 0, 0, "start " + "z" * 60000 + " end")
ag.reply()
check("a long new message is sent complete", len(ag.api.seen) == 1 and ag.api.seen[0][-1]["content"].endswith(" end"))
ag = agent(root / "repo")
image = {"type": "image_url", "image_url": {"url": "data:image/png;base64,AA=="}}
fill(ag, 20, 2000, [{"type": "text", "text": "REQUEST"}, image])
ag.reply()
check("the image of the request stays", image in ag.api.seen[-1][1]["content"] and len(ag.view()) < 20)
ag = agent(root / "repo")
ag.messages[0]["content"] = "s" * 30000
fill(ag, 3, 10)
ag.reply()
check("no summary when the instructions fill the context", len(ag.api.seen) == 1 and ag.start == 1)
ag = agent(root / "repo")
ag.api.real_limit = 10
fill(ag, 1, 10)
try:
    ag.reply()
    check("an error that a summary cannot fix is reported", False)
except m.AIError:
    pass
ag = agent(root / "repo")
ag.api.context, ag.api.real_limit, ag.api.error = 100000, 10, "API error 429: too many tokens per minute"
fill(ag, 20, 2000)
try:
    ag.reply()
except m.AIError:
    pass
check("a rate limit does not start a summary", len(ag.api.seen) == 1 and ag.api.context == 100000)
ag = agent(root / "repo")
ag.api.summary = ""
fill(ag, 20, 2000)
ag.reply()
check("a failed summary does not stop the work", ag.messages[-1]["content"] == "done" and ag.start == 1)
ag = agent(root / "repo")
fill(ag, 2, 10)
ag.messages.append({"role": "assistant", "content": "ok"})
m.command(ag, "/compact")
check("/compact replaces all messages", len(ag.view()) == 2 and "word for word" not in ag.view()[1]["content"])
print("OK")
EOF3
mkdir "$TMP/unit"
out=$(python3 "$TMP/unit.py" "$AI" "$TMP/unit" 2>&1)
check "agent: bash directory, project rules and summaries" '[ "$(echo "$out" | tail -1)" = OK ] && ! echo "$out" | grep -q "FAILED"' "$(echo "$out" | grep -v "⎿\|●")"


out=$(run "BADSHAPE"); code=$?
check "bad stream data is an error, not a crash" '[ $code -eq 1 ] && grep -q "bad data from API" "$TMP/err" && ! grep -q Traceback "$TMP/err"' "$(cat "$TMP/err")"

cat > "$TMP/cfg/dani-ai/tools/echo.json" <<'EOF'
{"name": "echo_probe", "description": "test tool", "command": ["python3", "{manifest_dir}/echo.py"],
 "parameters": {"type": "object", "properties": {"tag": {"type": "string"}}}}
EOF
cat > "$TMP/cfg/dani-ai/tools/echo.py" <<'EOF'
import json, os, sys
args = json.load(sys.stdin)
print(json.dumps({"tag": args["tag"], "key": "DANI_AI_API_KEY" in os.environ}))
EOF
out=$(run "CUSTOM tool")
check "custom tool runs, key not passed" 'echo "$out" | grep -q "\"tag\": \"t1\", \"key\": false"' "$out"

cp "$ROOT"/ai.tools/*.json "$ROOT"/ai.tools/*.py "$TMP/cfg/dani-ai/tools/"
out=$(run "HELLO")
check "market tools load" '! grep -q "skip tool" "$TMP/err" && grep -q btc_market "$TMP/last.json" && grep -q xauusd_market "$TMP/last.json"' "$(cat "$TMP/err")"

out=$(run "FAIL401"); code=$?
check "API error is shown" '[ $code -eq 1 ] && grep -q "API error 401: bad key" "$TMP/err"' "$(cat "$TMP/err")"

out=$(run "RETRY503")
check "retries a 503" '[ "$out" = "retried ok" ]' "$out"

out=$(run "NOSTREAM")
check "non-stream reply" '[ "$out" = "plain reply" ]' "$out"

out=$(echo "piped-text" | setsid -w python3 "$AI" "summarize" 2>/dev/null)
check "stdin is added to the prompt" 'grep -q "summarize.*piped-text" "$TMP/last.json"'

echo "PROJECT-RULE-XYZ" > AGENTS.md
run "HELLO" >/dev/null
check "AGENTS.md goes into the system prompt" 'grep -q "PROJECT-RULE-XYZ" "$TMP/last.json"'

out=$(python3 - "$AI" <<'EOF'
import importlib.machinery, importlib.util, io, os, sys
loader = importlib.machinery.SourceFileLoader("dani_ai", sys.argv[1])
spec = importlib.util.spec_from_loader("dani_ai", loader)
m = importlib.util.module_from_spec(spec)
loader.exec_module(m)
m.UI.color = True
buf = io.StringIO()
sys.stdout = buf
md = m.Markdown()
for chunk in ["# Ti", "tle\nsome *", "*bold** and `co", "de`\n``", "`py\nx = 1\n```\n- item\x1b[31m"]:
    md.feed(chunk)
md.end()
first = buf.getvalue()

def render(text):
    sys.stdout = io.StringIO()
    md = m.Markdown()
    for ch in text:
        md.feed(ch)
    md.end()
    return sys.stdout.getvalue()

os.environ["COLUMNS"] = "20"
wrapped = render("aaaa bbbb cccc dddd eeee")
item = render("- aaaa bbbb cccc dddd")
mark = render("\u2b50\ufe0f x")
cmd = "echo a\n" + "z" * 300
shown = m.describe("bash", {"command": cmd})
path = m.describe("write_file", {"path": "notes.txt\n/../src/main.py", "content": ""})
sys.stdout = sys.__stdout__
print(repr(first))
print("WRAP" if wrapped == "aaaa bbbb cccc dddd\neeee\n" else repr(wrapped))
print("ITEM" if item == "\u2022 aaaa bbbb cccc\n  dddd\n" else repr(item))
print("MARK" if mark == "\u2b50\ufe0f x\n" else repr(mark))
print("CMD" if "echo a" in shown and "z" * 300 in shown else repr(shown))
print("PATH" if path == "src/main.py" else repr(path))
EOF
)
rm -rf "$ROOT/__pycache__"
check "markdown: bold, code, fence, bullet, no escapes" \
    'echo "$out" | grep -q "1;35mTitle" && echo "$out" | grep -q "0;1mbold" && echo "$out" | grep -q "33mcode" && echo "$out" | grep -q "─── py" && echo "$out" | grep -q "• item" && ! echo "$out" | grep -q "\*\*" && ! echo "$out" | grep -q "x1b\\[31m"' "$out"

check "markdown: wraps between words, list items keep the indent" 'echo "$out" | grep -qx WRAP && echo "$out" | grep -qx ITEM' "$out"
check "markdown: a mark stays with its character" 'echo "$out" | grep -qx MARK' "$out"
check "approval shows the full command and the real path" 'echo "$out" | grep -qx CMD && echo "$out" | grep -qx PATH' "$out"

n=$(ls "$TMP/state/dani-ai/sessions" | wc -l)
out=$(run --translate "hello")
check "--translate prints only the translation" '[ "$out" = "Xin chào (hello)" ] && ! grep -q "\"tools\"" "$TMP/last.json" && [ "$(ls "$TMP/state/dani-ai/sessions" | wc -l)" = "$n" ]' "$out"
out=$(printf 'good night' | setsid -w python3 "$AI" --translate 2>/dev/null)
check "--translate reads stdin" '[ "$out" = "Xin chào (good night)" ]' "$out"

# Ctrl+V in the REPL attaches the clipboard image (fake xclip, so no X needed).
mkdir -p "$TMP/bin"
cat > "$TMP/bin/xclip" <<'EOF'
#!/bin/sh
case "$*" in *TARGETS*) printf 'TARGETS\nUTF8_STRING\nimage/png\n' ;; *) printf 'PNGDATA' ;; esac
EOF
chmod +x "$TMP/bin/xclip"
out=$(PATH="$TMP/bin:$PATH" WAYLAND_DISPLAY= TERM=xterm python3 - "$AI" <<'EOF'
import os, pty, signal, sys, time
signal.alarm(20)  # never hang the suite
pid, fd = pty.fork()
if pid == 0:
    os.execvp("python3", ["python3", sys.argv[1]])
def wait_for(text):
    buf = b""
    while text not in buf:
        buf += os.read(fd, 4096)
wait_for(b"\xe2\x80\xba")  # the prompt
os.write(fd, b"FAIL401 \x16\r")
wait_for(b"bad key")
time.sleep(0.3)
os.write(fd, b"what is this \x16\r")
wait_for(b"world")
time.sleep(0.3)
os.write(fd, b"\x04")
os.waitpid(pid, 0)
print("REPL done")
EOF
)
f=$(ls -t "$TMP/state/dani-ai/sessions/"*.json | head -1)
check "Ctrl+V sends the clipboard image" 'grep -q "\"what is this \[image\] \"" "$TMP/last.json" && grep -q "data:image/png;base64,UE5HREFUQQ==" "$TMP/last.json"' "$out $(head -c 600 "$TMP/last.json")"
check "a rejected image is dropped, its text is kept" '[ "$(grep -o "\"type\": \"image_url\"" "$f" | wc -l)" = 1 ] && grep -q "\"content\": \"FAIL401 \[image\] \"" "$f"' "$(head -c 600 "$f")"

echo "---"
echo "$pass PASS, $fail FAIL"
[ "$fail" -eq 0 ]
