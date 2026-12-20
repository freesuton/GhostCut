"""Compare the live MCP tools/list from the Qt bridge with the Swift definitions."""
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from editor_coverage import check

root = Path(__file__).resolve().parents[2] / "GhostCut"
tools = (root / "MCP/MCPTools.swift").read_text(encoding="utf-8")
stabilization = (root / "MCP/StabilizationTools.swift").read_text(encoding="utf-8")
actual = {t["name"]: t for t in json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))}
extensions = set("""magic_draft inspect_timeline get_workspace workspace_action set_preferences select_clips selection_action effect_section
    track_action media_action timeline_gesture job_action get_editor_view set_editor_view set_shortcut""".split())
names = set(re.findall(r'\btool\("(\w+)"', tools))
names.update(re.findall(r'\("(\w*stabilization\w*)","', stabilization))
if actual.keys() != names | extensions:
    sys.exit(f"Missing {sorted((names | extensions)-actual.keys())}, unexpected {sorted(actual.keys()-names-extensions)}")
print(f"Available {len(names)} Mac tools and {len(extensions)} editor controls.")

check(root.parent / "Windows", actual)

if sys.platform == "darwin":
    # Compile just the Swift declarations, without linking the app, network or media engines.
    project = (root / "Model/Project.swift").read_text(encoding="utf-8")
    tints = re.search(r'enum Tint: String, Codable, CaseIterable \{\s+case ([a-z, ]+)', project)[1]
    def section(start, stop):
        offset = tools.index(start)
        return tools[offset:tools.index(stop, offset)]
    swift = ("import Foundation\nenum Marker {enum Tint: String, CaseIterable {case " + tints + "}}\n"
             + stabilization[stabilization.index("enum StabilizationTools"):stabilization.index("    static func summary")]
             + "}\nenum MCPTools {\n"
             + section("    private static func tool(", "    /// What an export")
             + section("    private static func num(", "    // MARK: Calls")
             + section("    static var moreDefinitions:", "    static func hex(")
             + "}\nFileHandle.standardOutput.write(try JSONSerialization.data(withJSONObject: MCPTools.definitions))\n")
    with tempfile.TemporaryDirectory() as directory:
        source = Path(directory) / "Reference.swift"
        source.write_text(swift, encoding="utf-8")
        mac = {t["name"]: t for t in json.loads(subprocess.check_output(["swift", source]))}
    def compare(path, local, reference):
        if local["type"] != reference["type"]:
            sys.exit(f"{path}: type mismatch")
        if "enum" in reference and set(local.get("enum", [])) != set(reference["enum"]):
            sys.exit(f"{path}: choice mismatch")
        if local["type"] == "array":
            compare(path + "[]", local["items"], reference["items"])
        if local["type"] == "object":
            for key, prop in reference.get("properties", {}).items():
                if path == "set_effects" and key == "voice_isolation" and sys.argv[2] == "0":
                    continue
                if key not in local["properties"]:
                    sys.exit(f"{path}: missing {key}")
                compare(path + "." + key, local["properties"][key], prop)
    for name in sorted(names):
        tool, declared = actual[name], mac[name]
        if declared["annotations"]["readOnlyHint"] != tool["annotations"]["readOnlyHint"]:
            sys.exit(f"{name}: read-only mismatch")
        schema, reference = tool["inputSchema"], declared["inputSchema"]
        compare(name, schema, reference)
        if set(schema["required"]) != set(reference["required"]):
            sys.exit(f"{name}: required parameters differ")
