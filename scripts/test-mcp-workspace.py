"""Integration check for a dedicated GhostCut Dev build. Only uses temporary projects."""
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import plistlib
import select
import socket
import subprocess
import sys
import tempfile
import time
from urllib.request import Request, urlopen
from urllib.error import HTTPError
from uuid import uuid4

ENDPOINT = "http://127.0.0.1:47921/mcp"


def project(path):
    def track(kind):
        return dict(kind=kind, id=str(uuid4()), hidden=False, muted=False, solo=False, locked=False, gainDB=0)
    path.write_text(json.dumps(dict(version=1, project=dict(
        width=640, height=360, fps=30, settingsLocked=True, clips=[], assets=[],
        videoTracks=[track("video"), track("video")], audioTracks=[track("audio")]))))
    return path


class Client:
    def __init__(self, name):
        self.headers = {"Content-Type": "application/json"}
        self.rpc("initialize", {"clientInfo": {"name": name, "version": "1"}})

    def rpc(self, method, params):
        body = json.dumps(dict(jsonrpc="2.0", id=1, method=method, params=params)).encode()
        with urlopen(Request(ENDPOINT, body, self.headers), timeout=60) as response:
            self.headers["Mcp-Session-Id"] = response.headers["Mcp-Session-Id"]
            return json.load(response)["result"]

    def close(self):
        with urlopen(Request(ENDPOINT, headers=self.headers, method="DELETE")) as response:
            assert response.status == 200

    def call(self, tool, fail=False, **args):
        result = self.rpc("tools/call", dict(name=tool, arguments=args))
        assert result["isError"] == fail, (tool, result)
        text = result["content"][0].get("text", "")
        return json.loads(text) if text.startswith(("{", "[")) else text


def check_bridge(app, project_id):
    # Each local client starts its own stdio bridge. Closing stdin releases its binding.
    commands = [
        ("initialize", {"clientInfo": {"name": "WorkspaceTest", "version": "1"}}),
        ("tools/call", {"name": "bind_project", "arguments": {"project_id": project_id}}),
        ("tools/call", {"name": "get_project", "arguments": {}}),
    ]
    payload = "".join(json.dumps(dict(jsonrpc="2.0", id=i, method=m, params=p)) + "\n"
                      for i, (m, p) in enumerate(commands, 1))
    result = subprocess.run([app / "Contents/MacOS/GhostCut", "--mcp"], text=True, input=payload,
                            capture_output=True, check=True, timeout=20)
    replies = [json.loads(line)["result"] for line in result.stdout.splitlines()]
    assert len(replies) == 3 and not replies[1]["isError"]
    assert json.loads(replies[2]["content"][0]["text"])["project_id"] == project_id
    print("PASS stdio bridge project targeting and EOF")


def exercise(folder, front, a, app):
    b = Client("Claude")
    legacy = Client("Other")
    tools = {t["name"]: t["inputSchema"]["properties"] for t in a.rpc("tools/list", {})["tools"]}
    controls = {"list_projects", "open_project", "bind_project", "unbind_project", "get_project_status", "activate_project"}
    assert controls <= tools.keys()
    assert all("project_id" in tools[name] for name in tools.keys() - controls)
    original = legacy.call("get_project")
    assert original["name"] == front.stem
    files = [project(folder / name) for name in ("沙巴.ghostcut", "Tokyo.room")]
    clients = [a, b]
    with ThreadPoolExecutor(2) as pool:
        def parallel(fn):
            return list(pool.map(fn, range(2)))
        ids = parallel(lambda i: clients[i].call("open_project", path=str(files[i]))["project_id"])
        assert len(set(ids + [original["project_id"]])) == 3
        assert legacy.call("get_project") == original
        assert a.call("get_project_status")["bound"]
        assert a.call("get_project", project_id=ids[1])["name"] == files[1].stem
        b.call("bind_project", project_id=ids[0], fail=True)
        b.call("add_title", project_id=ids[0], text="wrong", fail=True)
        a.call("save_project", project_id=str(uuid4()), fail=True)
        a.call("add_title", project_id=None, text="invalid", fail=True)
        a.call("open_project", path=str(folder / "missing.ghostcut"), fail=True)
        broken = folder / "broken.ghostcut"
        broken.write_text("not a project")
        a.call("open_project", path=str(broken), fail=True)
        alias = folder / "alias.ghostcut"
        alias.symlink_to(files[0])
        assert a.call("open_project", path=str(alias))["project_id"] == ids[0]
        assert len(a.call("list_projects")["projects"]) == 3
        parallel(lambda i: clients[i].call("add_title", text=files[i].stem, duration=1.0, start=0))
        assert legacy.call("get_project") == original
        for agent in clients:
            status = agent.call("get_project_status")
            assert status["agent_name"] == status["bound_agent"]
            assert status["agent_tool"] == "add_title" and status["agent_state"] == "completed", status
            assert not status["agent_writes_stopped"]
        a.call("history", action="undo")
        assert not a.call("get_project")["clips"] and len(b.call("get_project")["clips"]) == 1
        a.call("history", action="redo")
        for n in range(10):
            legacy.call("activate_project", project_id=ids[n % 2])
            parallel(lambda i: clients[i].call("set_marker", name=f"{i}-{n}", time=n/10))
        legacy.call("activate_project", project_id=original["project_id"])
        parallel(lambda i: clients[i].call("save_project"))
        for i, path in enumerate(files):
            saved = json.loads(path.read_text())["project"]
            assert [c["text"]["string"] for c in saved["clips"]] == [path.stem]
            assert {m["name"] for m in saved["markers"]} == {f"{i}-{n}" for n in range(10)}
        print("PASS sessions, background opens, routing, tab switches, undo, saves, conflicts")
        exports = parallel(lambda i: clients[i].call("export", name="workspace", wait=True))
        assert len({x["file"] for x in exports}) == 2, exports
        assert all(x["status"] == "done" and Path(x["file"]).stat().st_size > 0 for x in exports), exports
        assert legacy.call("get_project") == original
        print("PASS concurrent background MP4 exports to distinct files")
        # Same connection, two explicit targets, no changes to the default binding.
        parallel(lambda i: a.call("get_project", project_id=ids[i]))
        assert a.call("get_project")["project_id"] == ids[0]
    if "--media" in sys.argv:
        source = folder / "synthetic.mp4"
        subprocess.run(["ffmpeg", "-loglevel", "error", "-f", "lavfi", "-i",
                        "testsrc2=duration=2:size=640x360:rate=30", "-f", "lavfi", "-i",
                        "anoisesrc=duration=2:amplitude=0.05", "-c:v", "libx264", "-pix_fmt",
                        "yuv420p", "-c:a", "aac", "-ac", "2", str(source)], check=True)
        def insert(agent):
            item = agent.call("import_media", paths=[str(source)])["imported"][0]
            placed = agent.call("add_clip", asset_id=item["id"], start=0)["added"]
            return {c["track"]: c["id"] for c in placed}
        a_ids, b_ids = insert(a), insert(b)
        a.call("analyze_stabilization", clip_ids=[a_ids["V1"]], mode="Translation", force=True)
        b.call("set_effects", clip_id=b_ids["A1"], voice_isolation={"mode": "voice"})
        for _ in range(240):
            stabil = a.call("get_stabilization_status")
            sound = next(c for c in b.call("get_project")["clips"] if c["id"] == b_ids["A1"])
            if stabil["state"] != "running" and sound.get("separation_status") in ("ready", "failed"):
                break
            time.sleep(.25)
        assert stabil["applied"] == 1, stabil
        assert sound.get("separation_status") == "ready", sound
        assert b.call("get_stabilization_status")["state"] == "idle"
        assert legacy.call("get_project") == original
        print("PASS background stabilization and voice separation")
    a.call("unbind_project")
    b.call("bind_project", project_id=ids[0])
    b.close()
    try:
        b.call("get_project")
        raise AssertionError("closed session silently followed visible tab")
    except HTTPError as exc:
        assert exc.code == 404
    check_bridge(app, ids[0])
    a.call("bind_project", project_id=ids[0])
    a.close()
    legacy.close()
    print("PASS unbind, disconnect, stale session and lock release")


class Bridge:
    """A persistent client that keeps its stdio helper alive across app restarts."""
    def __init__(self, app):
        self.process = subprocess.Popen([app / "Contents/MacOS/GhostCut", "--mcp"],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.sequence = 0
        self.rpc("initialize", {"clientInfo": {"name": "ReconnectTest", "version": "1"}})

    def rpc(self, method, params):
        self.sequence += 1
        request = dict(jsonrpc="2.0", id=self.sequence, method=method, params=params)
        self.process.stdin.write(json.dumps(request) + "\n")
        self.process.stdin.flush()
        assert select.select([self.process.stdout], [], [], 25)[0], method
        response = json.loads(self.process.stdout.readline())
        assert response["id"] == self.sequence and "result" in response, response
        return response["result"]

    def call(self, name, fail=False, **args):
        result = self.rpc("tools/call", {"name": name, "arguments": args})
        assert result["isError"] == fail, (name, result)
        text = result["content"][0]["text"]
        return text if fail else json.loads(text)

    def close(self):
        self.process.stdin.close()
        assert self.process.wait(timeout=10) == 0


def check_restart(app, folder, old):
    bridges = []
    replacement = None
    try:
        for _ in range(4):
            bridges.append(Bridge(app))
        plain, writer, bound, idle = bridges
        original = plain.call("get_project")
        assert original["name"] == "Foreground"
        bound.call("bind_project", project_id=original["project_id"])
        old.terminate()
        old.wait(timeout=10)
        # A new client can also discover tools while the editor is closed.
        bridges.append(Bridge(app))
        assert bridges[-1].rpc("tools/list", {})["tools"]
        next_file = project(folder / "Other.ghostcut")
        replacement = subprocess.Popen([app / "Contents/MacOS/GhostCut", "--open", next_file,
                                        "-agentsEnabled", "YES", "--selftest"])
        for _ in range(150):
            assert replacement.poll() is None
            try:
                check = Client("Observer")
                if check.call("get_project")["name"] == next_file.stem:
                    break
                check.close()
            except OSError:
                pass
            time.sleep(.1)
        else:
            raise AssertionError("Second launch failed")
        before = check.call("get_project")
        assert plain.call("get_project") == before
        assert plain.call("list_media", project_id=before["project_id"]) is not None
        assert idle.rpc("ping", {}) == {}
        assert idle.call("get_project") == before
        assert bridges[-1].call("get_project") == before
        assert "get_project" in writer.call("add_title", fail=True, text="unsafe", duration=1)
        assert "binding" in bound.call("get_project", fail=True)
        assert "binding" in bound.call("add_title", fail=True, text="unsafe", duration=1)
        assert plain.call("get_project", fail=True, project_id=original["project_id"])
        assert check.call("get_project") == before
        assert writer.call("get_project", project_id=before["project_id"]) == before
        assert "get_project" in writer.call("add_title", fail=True, text="wrong scope", duration=1)
        assert check.call("get_project") == before
        assert bound.call("list_projects")["projects"]
        assert bound.call("bind_project", project_id=before["project_id"])["bound"]
        assert bound.call("get_project") == before
        bound.call("add_title", text="confirmed", duration=1)
        assert len(check.call("get_project")["clips"]) == 1
        bound.close()
        bridges.remove(bound)
        assert writer.call("bind_project", project_id=before["project_id"])["bound"]
        check.close()
        print("PASS app restart, get_project, ping, offline initialize, stale writes, rebind and EOF")
    finally:
        for client in bridges:
            client.close()
        if replacement is not None and replacement.poll() is None:
            replacement.terminate()
            replacement.wait(timeout=10)


def main(app):
    info = plistlib.loads((app / "Contents/Info.plist").read_bytes())
    assert info["CFBundleIdentifier"].endswith(".Dev")
    with socket.socket() as sock:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        sock.bind(("127.0.0.1", 47921))
    subprocess.run([app / "Contents/MacOS/GhostCut", "--workspace-check", "--selftest",
                    "-magicShowWork", "YES"], check=True, timeout=30)
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp).resolve()
        front = project(folder / "Foreground.ghostcut")
        data = front.read_bytes()
        process = subprocess.Popen([app / "Contents/MacOS/GhostCut", "--open", front, "-agentsEnabled", "YES", "--selftest"])
        try:
            for _ in range(150):
                assert process.poll() is None, "GhostCut Dev stopped"
                try:
                    a = Client("Codex")
                    break
                except OSError:
                    time.sleep(0.1)
            else:
                raise AssertionError("GhostCut Dev did not start")
            for _ in range(60):
                if a.call("get_project")["name"] == front.stem:
                    break
                time.sleep(0.1)
            exercise(folder, front, a, app)
            assert front.read_bytes() == data
            if "--restart" in sys.argv:
                check_restart(app, folder, process)
        finally:
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=10)


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve())
