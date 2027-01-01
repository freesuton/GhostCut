"""Check the documented editor feature routes against QML, C++ and live MCP schemas."""
from pathlib import Path
import re


def check(windows: Path, tools: dict) -> None:
    expected = set()
    for cls in ("Workspace", "Editor"):
        header = (windows / "App" / f"{cls}.h").read_text(encoding="utf-8")
        for method in re.findall(r"Q_INVOKABLE\s+\w+\s+(\w+)\s*\(", header):
            expected.add(f"{cls}.{method}")
        expected.update(f"{cls}.{w}" for w in re.findall(r"Q_PROPERTY\([^\n]*?\bWRITE\s+(\w+)", header))
    main = (windows / "UI/Main.qml").read_text(encoding="utf-8")
    expected.update("Key." + key for key in re.findall(r'Key\s*\{\s*action:\s*"(\w+)"', main))

    internal = {"Workspace.combination", "Workspace.restore", "Workspace.answer", "Workspace.answerAgentClose"}
    mapped = set()
    for line in (windows / "MCP_COVERAGE.md").read_text(encoding="utf-8").splitlines():
        if not re.match(r"\| (Workspace|Editor|Key)\.", line):
            continue
        inputs, _, routes = [part.strip() for part in line.strip("|").split("|")]
        for entry in inputs.split():
            if entry in mapped:
                raise AssertionError(f"Duplicate editor mapping {entry}")
            mapped.add(entry)
        for route in routes.split():
            tool, _, field = route.partition(".")
            if tool not in tools:
                raise AssertionError(f"Missing MCP tool for {inputs}: {tool}")
            if field:
                name, _, value = field.partition("=")
                prop = tools[tool]["inputSchema"]["properties"].get(name)
                if prop is None or (value and value not in prop.get("enum", [])):
                    raise AssertionError(f"Missing MCP parameter for {inputs}: {route}")
    if (mapped | internal) != expected:
        raise AssertionError(f"Unmapped {expected-mapped-internal}, stale {(mapped|internal)-expected}")
    print(f"Checked {len(mapped)} editor, preference and shortcut mappings.")
    bridge = (windows / "Tests/agents.cpp").read_text(encoding="utf-8")
    bridge += (windows / "Tests/magic.cpp").read_text(encoding="utf-8")
    bridge += (windows / "Tests/workspace.cpp").read_text(encoding="utf-8")
    ui = (windows / "Tests/ui.cpp").read_text(encoding="utf-8")
    calls = set(re.findall(r'\.(?:call|image)\("([a-z_]+)"', bridge))
    calls.update(re.findall(r'"method":"tools/call","params":\{"name":"([a-z_]+)"', ui))
    if tools.keys() - calls:
        raise AssertionError(f"Tools without a bridge or window test call: {sorted(tools.keys()-calls)}")
