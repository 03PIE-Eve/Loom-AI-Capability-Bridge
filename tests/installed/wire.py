"""隔离回环验证。校对真实工作台的计量、工具定义和投影，只有 live 才转发给本机模型。"""
import contextlib
import hashlib
import http.client
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
from types import SimpleNamespace

exe, runtime, packages, helpers, mode, live_model, upstream = sys.argv[1:]
sys.path.insert(0, helpers)
from loopback_audit import Audit, assistant, audit

CHAT = "/v1/chat/completions"
LIVE = mode.endswith("live")
EXPORT = mode.startswith(("export", "crash"))
INTERRUPT = {"crash-dispatched": 81, "crash-committed": 82, "crash-receipt": 83}
DIRECT = mode in ("services", "services-live")
REISSUED = mode == "reissued"
EXPORT_PROMPT = "Call the only provided function now with the JSON arguments {\"path\":\"report.txt\"} to export the current document. " \
                "When the result confirms completion reply only OK."
PROJECTION = '{"completed":true}' if EXPORT else '{"words":5}'
TOOL = "document.export" if EXPORT else "document.stats"
ARGS = {"path": "report.txt"} if EXPORT else {}
MODEL = live_model if LIVE else "platform-fixture"
STATS = "Call the document.stats tool with {} once to count the words in the open document. " \
        "After you get the result, answer with the number only."
PROMPT = "仅回复数字 42。" if DIRECT else EXPORT_PROMPT if EXPORT else STATS


def compact(value):
    return json.dumps(value, separators=(",", ":"), ensure_ascii=False)


def inspect_request(proof, path, packet):
    """每次推理必须与紧邻的会话计量使用相同的工具与消息。"""
    assert packet["model"] == MODEL and path in (CHAT, "/tokenize")
    assert "private-fixture" not in compact(packet) and str(proof.root) not in compact(packet)
    messages = packet["messages"]
    tools = packet.get("tools", [])
    assert messages[0] == {"role": "user", "content": PROMPT}, messages
    if DIRECT:
        assert len(messages) == 1 and not tools
    elif len(messages) == 1:
        assert len(tools) == 1 and tools[0]["type"] == "function", tools
        fn = tools[0]["function"]
        assert fn["name"].startswith("loom_") and TOOL in fn["description"]
        assert fn["parameters"] == {"type": "object", "additionalProperties": False,
                                    "properties": {"path": {"type": "string"}} if EXPORT else {},
                                    "required": ["path"] if EXPORT else []}
        proof.tool = fn["name"]
    else:
        assert len(messages) == 3 and not tools and messages[1] == proof.assistant, messages
        assert messages[2] == {"role": "tool", "content": PROJECTION,
                               "tool_call_id": proof.assistant["tool_calls"][0]["id"]}
    if path == "/tokenize":
        assert packet.get("add_generation_prompt") and not packet["return_token_strs"]
        proof.measured = messages, tools
        proof.meters += 1
    else:
        assert packet["stream"] and packet["stream_options"]["include_usage"]
        assert DIRECT or (messages, tools) == proof.measured, "generation differs from last measured step"
        proof.measured = None
        proof.requests += 1


def stream(output):
    """模拟与实际 vLLM 一致的增量调用和用量终帧。"""
    response = {"choices": [{"index": 0, "delta": output,
                            "finish_reason": "tool_calls" if "tool_calls" in output else "stop"}]}
    usage = {"choices": [], "usage": {"prompt_tokens": 61, "completion_tokens": 4, "total_tokens": 65}}
    return ("data: " + compact(response) + "\n\ndata: " + compact(usage) + "\n\ndata: [DONE]\n\n").encode()


def response(proof, path, body):
    choosing = proof.requests == 1 or (REISSUED and proof.requests == 2)
    if LIVE:
        with contextlib.closing(http.client.HTTPConnection("127.0.0.1", int(upstream), timeout=90)) as connection:
            connection.request("POST", path, body, {"Content-Type": "application/json"})
            upstream_response = connection.getresponse()
            data = upstream_response.read()
            assert upstream_response.status == 200, (upstream_response.status, data[:240])
    elif path == "/tokenize":
        data = compact({"count": 61, "max_model_len": 8192}).encode()
    elif DIRECT:
        data = stream({"content": "42"})
    elif choosing:
        arguments = '{"extra":1}' if mode == "invalid" else compact(ARGS)
        call = {"index": 0, "id": "wire-1", "type": "function", "function": {
            "name": "loom_0" if mode == "unlisted" else proof.tool, "arguments": arguments}}
        data = stream({"tool_calls": [call]})
    else:
        data = stream({"content": "OK" if EXPORT else "5"})
    if path == CHAT:
        # 取每轮流的最终用量，冷重开后或落盘后与历史逐项核对。
        frames = (json.loads(line[5:]) for line in data.splitlines()
                  if line.startswith(b"data:") and line[5:].strip() != b"[DONE]")
        usage = [frame["usage"] for frame in frames if frame.get("usage")]
        assert len(usage) == 1, "expected one usage frame per request"
        proof.usage.append(tuple(usage[0][key] for key in ("prompt_tokens", "completion_tokens", "total_tokens")))
    if path == CHAT and choosing and not DIRECT:
        proof.assistant = assistant(data.splitlines())
        calls = proof.assistant["tool_calls"]
        assert len(calls) == 1, ("expected exactly one tool call", len(calls), proof.assistant["content"][:100])
        if LIVE:
            assert calls[0]["function"]["name"] == proof.tool and json.loads(calls[0]["function"]["arguments"]) == ARGS
    return data


class Handler(Audit):
    def do_POST(self):
        proof = self.server.permitted
        self.server.events.append(False)
        try:
            assert "Authorization" not in self.headers
            body = self.rfile.read(int(self.headers["Content-Length"]))
            inspect_request(proof, self.path, json.loads(body))
            data = response(proof, self.path, body)
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream" if self.path == CHAT else "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            self.server.events[-1] = True
        except Exception:
            self.send_error(400, "Unexpected platform tool projection")
            raise


def verify_history(proof):
    """在工作台退出后以只读方式检查实际历史和动作回执。"""
    uri = (proof.root / "history/history.sqlite3").as_uri() + "?mode=ro"
    with contextlib.closing(sqlite3.connect(uri, uri=True)) as db:
        rows = db.execute("SELECT r.id, t.preset, r.status FROM runs r JOIN tasks t ON t.id=r.task").fetchall()
        assert len(rows) == (2 if REISSUED else 1), rows
        assert all(preset == ("" if DIRECT else "platform") and status != "running" for _, preset, status in rows), rows
        assert not db.execute("SELECT id FROM materials").fetchall()
        if DIRECT or mode in ("allow", "live", "export", "export-live"):
            actual = db.execute("""
                SELECT calls, reported, input_tokens, output_tokens, total_tokens
                FROM run_usage WHERE run=?
            """, (rows[0][0],)).fetchall()
            expected = tuple(map(sum, zip(*proof.usage)))
            assert len(proof.usage) == proof.requests and actual == [(proof.requests, proof.requests, *expected)], actual
            print("run", rows[0][0], "calls", proof.requests, "tokens", proof.usage, "persisted", expected)
            if DIRECT:
                assert db.execute("SELECT text FROM runs").fetchall() == [("42",)]
    records = list((proof.root / "actions").glob("*.json"))
    if DIRECT:
        assert not records and rows[0][2] == "completed"
        return
    if mode in ("invalid", "unlisted"):
        assert not records
        return
    assert len(records) == len(rows), records
    items = [json.loads(record.read_bytes()) for record in records]
    if REISSUED:
        old, item = sorted(items, key=lambda record: int(record["revision"]))
        assert old["status"] == "failed" and old["operation"] == "0" and old["errorCode"] == "unavailable"
        assert old["effect"] == "not_dispatched" and old["name"] != item["name"] and old["run"] != item["run"]
        assert any(run == old["run"] and status == "failed" for run, _, status in rows), rows
    else:
        item = items[0]
    assert item["action"] == "step-1-action-1"
    status = next(status for run, _, status in rows if run == item["run"])
    assert item["wireCallId"] == proof.assistant["tool_calls"][0]["id"]
    assert item["name"] == proof.tool and item["capability"] == TOOL
    assert not any(key in item for key in ("grant", "path", "input", "output", "arguments"))
    if EXPORT:
        file = proof.root / "authorized/report.txt"
        assert file.exists() == (mode not in ("export-cancel", "crash-dispatched"))
        if file.exists():
            assert file.read_bytes() == b"private-fixture alpha beta gamma delta"
        assert "report.txt" not in compact(item)
    if mode in INTERRUPT:
        assert item["status"] == "dispatching" and item["operation"] != "0"
        assert item["effect"] == "unknown" and not item["errorCode"]
        assert status in ("interrupted", "failed"), rows
    elif mode in ("allow", "live", "export", "export-live", "reissued"):
        assert item["status"] == item["effect"] == status == "completed" and not item["errorCode"]
        assert item["resultSha256"] == hashlib.sha256(PROJECTION.encode()).hexdigest()
    else:
        assert item["status"] != "completed" and not item["resultSha256"] and item["errorCode"]
        if item["status"] == "withheld":
            assert item["effect"] == "completed" and item["errorCode"] == "disclosure_withheld"
    print("receipt", item["status"], "revision", item["revision"], "operation", item["operation"],
          "action", item["action"], "call", item["wireCallId"], "effect", item["effect"], "history", rows)


def run():
    if not __debug__:
        raise RuntimeError("Platform audit requires assertions")
    with tempfile.TemporaryDirectory(prefix="loom-platform-") as trial:
        root = Path(trial).resolve(strict=True)
        (root / ".isolated").touch()
        proof = SimpleNamespace(root=root, measured=None, requests=0, meters=0, usage=[])
        env = dict(os.environ, TMP=str(root.parent), TEMP=str(root.parent))
        with audit(upstream, proof, None, Handler) as port:
            def launch(stage):
                command = [exe, runtime, packages, stage, MODEL, str(port), str(root)]
                child = subprocess.run(command, env=env, timeout=210)
                if child.returncode != INTERRUPT.get(stage, 0):
                    raise RuntimeError(f"unexpected termination {stage} ({child.returncode})")
            launch(mode)
            if mode in INTERRUPT:
                calls = proof.requests, proof.meters
                launch("reopen")
                assert calls == (proof.requests, proof.meters), "replayed a model call after interruption"
        count = 3 if REISSUED else 2 if mode in ("live", "allow", "export", "export-live") else 1
        assert proof.requests == count and proof.meters == (0 if DIRECT else count), (proof.requests, proof.meters)
        verify_history(proof)
        print("model", MODEL, "inference", proof.requests, "measurements", proof.meters)


if __name__ == "__main__":
    run()
