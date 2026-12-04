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
        if last["role"] == "tool":
            return self.stream([{"content": "TOOL_RESULT: " + last["content"]}])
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
import importlib.machinery, importlib.util, io, sys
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
sys.stdout = sys.__stdout__
print(repr(buf.getvalue()))
EOF
)
rm -rf "$ROOT/__pycache__"
check "markdown: bold, code, fence, bullet, no escapes" \
    'echo "$out" | grep -q "1;35mTitle" && echo "$out" | grep -q "0;1mbold" && echo "$out" | grep -q "33mcode" && echo "$out" | grep -q "─── py" && echo "$out" | grep -q "• item" && ! echo "$out" | grep -q "\*\*" && ! echo "$out" | grep -q "x1b\\[31m"' "$out"

echo "---"
echo "$pass PASS, $fail FAIL"
[ "$fail" -eq 0 ]
