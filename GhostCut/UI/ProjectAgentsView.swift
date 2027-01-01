import SwiftUI

private extension ProjectAgents.Activity {
    var symbol: String {
        switch state {
        case "completed": return "checkmark.circle.fill"
        case "failed", "partial": return "exclamationmark.triangle.fill"
        case "stopped", "cancelled": return "stop.circle.fill"
        case "bound": return "link"
        case "waiting": return "clock"
        default: return "sparkles"
        }
    }

    @MainActor var tint: Color {
        switch state {
        case "failed", "partial": return .orange
        case "stopped", "cancelled": return Theme.textFaint
        default: return Color(nsColor: MCPTools.color(for: agent))
        }
    }
}

struct AgentTabLabel: View {
    let model: EditorModel
    @ObservedObject var agents: ProjectAgents
    @ObservedObject private var router = MCPWorkspace.shared

    var body: some View {
        if let item = router.summary(model) {
            HStack(spacing: 3) {
                Image(systemName: item.symbol).foregroundStyle(item.tint)
                Text(item.agent.isEmpty ? item.state.capitalized : item.agent)
                if let progress = item.progress {
                    Text(progress, format: .percent.precision(.fractionLength(0))).monospacedDigit()
                } else if !item.agent.isEmpty && item.state != "completed" {
                    Text(item.state.capitalized).foregroundStyle(Theme.textFaint)
                }
            }
            .font(.system(size: 10, weight: .medium))
            .foregroundStyle(Theme.textDim)
            .lineLimit(1)
            .help(item.label)
            .accessibilityLabel(item.label)
        }
    }
}

struct ProjectAgentsButton: View {
    let workspace: Workspace
    @State private var showing = false

    var body: some View {
        Button { showing.toggle() } label: {
            Image(systemName: "person.2")
                .font(.system(size: 13, weight: .medium))
                .frame(width: 28, height: 26)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .foregroundStyle(showing ? Theme.text : Theme.textDim)
        .help("Project Agents")
        .accessibilityLabel("Project Agents")
        .popover(isPresented: $showing, arrowEdge: .bottom) {
            ProjectAgentsPanel(workspace: workspace)
        }
    }
}

private struct ProjectAgentsPanel: View {
    @ObservedObject var workspace: Workspace

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("Project Agents").font(.headline)
            ScrollView {
                VStack(spacing: 8) {
                    ForEach(workspace.tabs, id: \.slot) { model in
                        ProjectAgentRow(model: model, agents: model.agents, active: model === workspace.active)
                    }
                }
            }
            .frame(height: min(368, CGFloat(workspace.tabs.count * 78)))
            Text("Stop blocks new agent edits and cancels agent jobs for this project. Completed edits are kept.")
                .font(.caption).foregroundStyle(Theme.textDim).fixedSize(horizontal: false, vertical: true)
        }
        .padding(16).frame(width: 390)
        .foregroundStyle(Theme.text).background(Theme.panel)
    }
}

private struct ProjectAgentRow: View {
    @ObservedObject var model: EditorModel
    @ObservedObject var agents: ProjectAgents
    let active: Bool
    @ObservedObject private var router = MCPWorkspace.shared

    var body: some View {
        let busy = router.inProgress(model)
        let rows = busy.isEmpty || agents.stopped ? [router.summary(model)].compactMap { $0 } : busy
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 4) {
                Button { Workspace.shared.select(model) } label: {
                    HStack(spacing: 5) {
                        if active { Circle().fill(Theme.accent).frame(width: 6, height: 6) }
                        Text(model.title).font(.system(size: 13, weight: .semibold)).lineLimit(1)
                    }
                }
                .buttonStyle(.plain).help(model.openPath ?? model.title)
                if rows.isEmpty {
                    Text("No agent activity").foregroundStyle(Theme.textFaint)
                }
                ForEach(rows.indices, id: \.self) { i in
                    let row = rows[i]
                    HStack(spacing: 5) {
                        Image(systemName: row.symbol).foregroundStyle(row.tint)
                        Text(row.label).foregroundStyle(Theme.textDim).lineLimit(2)
                    }
                    if let progress = row.progress {
                        ProgressView(value: min(1, max(0, progress))).tint(row.tint)
                    }
                }
            }
            Spacer(minLength: 0)
            Button(router.stopping(model) ? "Stopping…" : (agents.stopped ? "Resume" : "Stop")) {
                router.toggleStop(model)
            }
            .disabled(router.stopping(model))
            .accessibilityLabel((agents.stopped ? "Resume agents for " : "Stop agents for ") + model.title)
        }
        .font(.system(size: 11.5))
        .padding(.horizontal, 12).padding(.vertical, 8)
        .frame(minHeight: 66)
        .background(RoundedRectangle(cornerRadius: 9).fill(Theme.ink.opacity(0.05)))
    }
}

/// Anchored to project coordinates so switching tabs, zooming and scrolling never move the playhead.
struct ProjectAgentCursor: View {
    let model: EditorModel
    @ObservedObject var agents: ProjectAgents
    @ObservedObject var view: TimelineViewState
    @Environment(\.displayScale) private var scale

    var body: some View {
        if let cursor = agents.cursor, let clip = model.project.clip(cursor.clip),
           let band = TimelineLayout(project: model.project, rowHeight: view.rowHeight).band(for: clip.trackID) {
            let x = CGFloat(clip.start + clip.duration / 2) * view.pps - view.scrollX
            let y = TimelineLayout.ruler + band.y + band.height / 2 - view.scrollY
            let color = MCPTools.color(for: cursor.agent)
            GeometryReader { g in
                if x >= 0, x < g.size.width, y >= TimelineLayout.ruler, y < g.size.height,
                   let image = MagicShow.cursorImage(color, scale: scale) {
                    Image(decorative: image, scale: scale)
                        .offset(x: x - 2, y: y - 2)
                    Text(cursor.agent)
                        .font(.system(size: 10, weight: .semibold))
                        .foregroundStyle(.white)
                        .padding(.horizontal, 6).frame(height: 16)
                        .background(RoundedRectangle(cornerRadius: 4).fill(Color(nsColor: color)).brightness(-0.12))
                        .offset(x: max(0, min(x + 10, g.size.width - 76)), y: min(y + 17, g.size.height - 16))
                }
            }
            .allowsHitTesting(false).accessibilityHidden(true)
        }
    }
}
