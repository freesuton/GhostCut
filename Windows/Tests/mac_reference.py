"""Capture the Mac values used by the Windows subset. Run --write after reviewing a Mac change."""
import json
import re
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[2]
def source(path):
    return (root / "GhostCut" / (path + ".swift")).read_text(encoding="utf-8")

def number(file, name):
    return int(re.search(r"\b" + name + r"(?:\s*:\s*CGFloat)?\s*=\s*(\d+)", source(file))[1])

magic = source("UI/MagicPopover")
panel = (root / "Windows/UI/MagicPanel.qml").read_text(encoding="utf-8")
tab_order = re.search(r"enum Tab:.*?case ([a-z, ]+)", source("Magic/MagicAgent"), re.S)[1]
assert tab_order == "claude, chatgpt, local, gemini, antigravity, deepseek"
assert ".frame(width: 380)" in magic and "width:380" in panel
# The Windows panel deliberately omits the Apple-only Local tab.
assert "count: 3" in magic and "cells:index<2?2:3" in panel and "model:panel.clients" in panel
assert 'key:"local"' not in panel and 'panel.local' not in panel
assert ".frame(height: 26)" in magic and "height:26" in panel
ideas = (root / "Windows/UI/MagicIdeas.js").read_text(encoding="utf-8")
for title, text in json.loads(ideas.split("var suggestions = ",1)[1]):
    assert title in magic and text in magic, f"Review changed Magic suggestion {title}"

palettes = {}
for name in ["dark","grey","amber","light"]:
    theme = source("UI/Theme").split(f"static let {name} = Palette(",1)[1].split(")",1)[0]
    palettes[name] = {k:'#'+v for k,v in re.findall(r"(\w+): 0x([A-F0-9]{6})",theme)}
colors = palettes["dark"]
assert all(set(p)==set(colors) for p in palettes.values())
sizes = source("UI/InspectorView").split("private static let sizes:",1)[1].split("private var sequenceSection",1)[0]
presets = [{"name":name,"sizes":[[int(w),int(h)] for w,h in re.findall(r"\.init\((\d+), (\d+)\)",items)]}
    for name,items in re.findall(r'\("([^"]+)", \[([^\]]+)\]',sizes)]
assert len(presets)==12 and "accent" in colors
layout = source("UI/TimelineLayout")
toolbar = source("UI/TimelinePanel").split("struct TimelineToolbar:",1)[1].split("private struct TimelineAgentActivity",1)[0]
transport = source("UI/PreviewView").split("struct TransportBar:",1)[1]
marker = source("Model/Project").split("struct Marker:",1)[1].split("extension Project",1)[0]
tints = ["#"+v for v in re.findall(r"case \.\w+: 0x([A-F0-9]{6})",marker)]
assert len(tints)==6 and "var tint: Tint = .yellow" in marker
values = dict(palettes=palettes,
    minTab=number("UI/TabStrip","minTab"),maxTab=number("UI/TabStrip","maxTab"),
    moreWidth=number("UI/TabStrip","moreWidth"),plusWidth=number("UI/TabStrip","plusWidth"),
    presets=presets,markerColors=tints,captionRow=number("UI/TimelineLayout","captionRow"),
    libraryWidth=number("Model/Workspace","libraryWidth"),inspectorWidth=number("UI/InspectorView","width"),
    timelineHeight=number("Model/Workspace","timelineHeight"),rowHeight=number("Model/EditorModel","rowHeight"),
    markerRow=number("UI/TimelineLayout","markerRow"),ruler=number("UI/TimelineLayout","timeRuler"),
    zone=number("UI/TimelineLayout","zone"),divider=number("UI/TimelineLayout","divider"),
    pps=number("Model/EditorModel","pps"),headerWidth=int(re.search(r'\? \d+ : (\d+)',layout)[1]),
    transportHeight=int(re.search(r'height: CGFloat = (\d+)',transport)[1]),
    toolbarHeight=int(re.search(r'\.frame\(height: (\d+)\)',toolbar)[1]),
    modes=re.findall(r'ToggleChip\(title: "(\w+)"',toolbar),
    insertionDistance=int(re.search(r'insertionActivationDistance: Double \{ (\d+)',source("UI/TimelineCanvas"))[1]))
model = source("Model/EditorModel")
values["frameRates"] = json.loads(re.search(r'frameRates: \[Double\] = (\[[^\]]+\])',model)[1])
values["rowMin"],values["rowMax"] = map(int,re.search(r'rowRange: ClosedRange<CGFloat> = (\d+)\.\.\.(\d+)',model).groups())
# Compare the action as well as the key so swapped bindings cannot pass.
bindings = {"split":'root.command("Split")', "groupClips":'root.command("Group")',
    "ungroupClips":'root.command("Ungroup")', "detachAudio":'root.command("Detach audio")',
    "addDissolve":"editor.addDissolve(root.frame)", "freezeFrame":"editor.freezeFrame(root.frame)",
    "reverse":"editor.timing(1,true,false,[])",
    "snapping":"root.snap=!root.snap", "sticky":"root.sticky=!root.sticky",
    "skimming":"root.skim=!root.skim", "audioScrubbing":"root.audioScrub=!root.audioScrub",
    "addMarker":"timeline.addMarker()", "cutTool":"root.blade=true",
    "selectBackwardTool":'root.trackSelect="backward"', "selectForwardTool":'root.trackSelect="forward"',
    "loop":"root.loop=!root.loop",
    "addText":"root.addText()", "duplicate":"editor.duplicate()", "revealInMedia":"root.revealSelected()",
    "copyProperties":'editor.properties("copy")',"pasteProperties":'editor.properties("paste")',
    "copyGrade":'editor.properties("copyGrade")',"pasteGrade":'editor.properties("pasteGrade")',
    "setIn":"editor.range(root.frame,true)","setOut":"editor.range(root.frame,false)",
    "clearInOut":"editor.range(-1,false)", "rippleTrimStart":"root.ripple(true)", "rippleTrimEnd":"root.ripple(false)"}
shortcuts = source("App/Shortcuts")
qml = (root / "Windows/UI/Main.qml").read_text(encoding="utf-8")
for action, handler in bindings.items():
    assert f'action:"{action}";onActivated:{handler}' in qml, action
# Use the Mac action order, labels, groups and default combinations directly.
actions = set(re.findall(r'Key \{action:"(\w+)"',qml))
titles = dict(re.findall(r'case \.(\w+): "([^"]+)"',shortcuts))
groups = re.findall(r'case ([.\w, ]+): \.(\w+)',shortcuts.split("var group: Group {")[1].split("    }")[0])
keys = {}
for members, group in groups:
    for action in members.replace(".","").split(", "):
        if action not in actions:
            continue
        line = re.search(r'case \.'+action+r': \[(.*)\]',shortcuts)[1]
        defaults = []
        for kind,key,shift in re.findall(r'(\.cmd|KeyCombo)\("([^"]+)"(, (?:shift|option|control): true)?\)',line):
            key = {"delete":"Backspace","forwardDelete":"Delete","\\\\":"\\"}.get(key,key.capitalize())
            defaults.append(("Ctrl+" if kind==".cmd" else "")+("Ctrl+Alt+" if "control" in shift else "Alt+" if "option" in shift else "Shift+" if shift else "")+key)
        assert defaults, action
        keys[action] = dict(group=group.title(),title=titles[action],defaults=defaults)
assert set(keys)==actions and set(keys)==set(titles) and len(keys)==53
# Match the project agents popover and use the same provider tints as the Mac timeline.
agents = source("UI/ProjectAgentsView")
agent_panel = (root / "Windows/UI/ProjectAgents.qml").read_text(encoding="utf-8")
for label in ("Project Agents", "Stop", "Resume", "No agent activity"):
    assert label in agents and label in agent_panel, label
values["agentsWidth"] = int(re.search(r'padding\(16\)\.frame\(width: (\d+)\)', agents)[1])
assert "width:Mac.agentsWidth" in agent_panel
colors_by_agent = {}
for labels, red, green, blue in re.findall(r'case ("[^:]+"): return NSColor\(srgbRed: ([\d.]+), green: ([\d.]+), blue: ([\d.]+)', source("MCP/MCPTools")):
    for label in re.findall(r'"([^"]+)"', labels):
        colors_by_agent[label] = "#" + "".join(f"{round(float(c)*255):02x}" for c in (red,green,blue))
assert {"Claude", "ChatGPT", "Antigravity", "Gemini", "DeepSeek"} <= colors_by_agent.keys()
values["agentColors"] = colors_by_agent
values["keys"]=keys
values["defaultSettings"] = re.search(r'@AppStorage\("settingsTab"\) private var tabKey = "(\w+)"',source("UI/SettingsView"))[1]
data = '// Generated by Windows/Tests/mac_reference.py from GhostCut Swift sources.\n.pragma library\n' + ''.join(
    f'var {name} = {json.dumps(value,ensure_ascii=False)}\n' for name,value in values.items())
target=root/'Windows/UI/Mac.js'
if '--write' in sys.argv:
    target.write_text(data,encoding='utf-8')
if target.read_text(encoding='utf-8') != data:
    sys.exit("The Mac reference changed. Review UI and interactions before regenerating Mac.js.")
print("Mac reference matches", len(presets), "preset groups,",len(colors),"colors and",values["modes"])
