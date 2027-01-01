import "AgentStyle.js" as AgentStyle
import "Mac.js" as Mac
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Tool {
    id:button
    objectName:"projectAgentsButton"
    iconName:"people";iconSize:17;flatStyle:true;checked:panel.visible
    hint:"Project Agents"
    readonly property var projects:workspace.agents.projects
    function label(item) {
        const tool=(item.tool||"").split("_").map(word=>word.charAt(0).toUpperCase()+word.slice(1)).join(" ")
        const state=item.state||""
        return [item.agent,tool,state.charAt(0).toUpperCase()+state.slice(1),
            item.progress===undefined?"":Math.round(item.progress*100)+"%"].filter(Boolean).join(" · ")
    }
    onClicked:panel.visible?panel.close():panel.open()
    Popup {
        id:panel;objectName:"projectAgentsPanel";y:button.height+5;x:(button.width-width)/2
        width:Mac.agentsWidth;padding:16;margins:10;focus:true
        height:body.implicitHeight+32
        background:Rectangle {radius:12;color:uiTheme.panel;border.color:uiTheme.well}
        contentItem:Column {
            id:body;spacing:12
            Text {text:"Project Agents";color:uiTheme.text;font.pixelSize:14;font.bold:true}
            Flickable {
                width:358;height:Math.min(368,rows.height);clip:true
                contentWidth:width;contentHeight:rows.height;boundsBehavior:Flickable.StopAtBounds
                ScrollBar.vertical:ScrollBar {policy:rows.height>368?ScrollBar.AsNeeded:ScrollBar.AlwaysOff}
                Column {
                    id:rows;spacing:8;width:parent.width
                    Repeater {
                        model:button.projects.length
                        Rectangle {
                            id:row
                            required property int index
                            readonly property var project:button.projects[index]||{}
                            readonly property var tasks:project.tasks||[]
                            width:358;height:Math.max(66,details.implicitHeight+16)
                            color:uiTheme.raised;radius:9
                            Column {
                                id:details;x:12;anchors.verticalCenter:parent.verticalCenter;spacing:4
                                width:action.x-24
                                Text {
                                    width:parent.width;elide:Text.ElideRight;color:uiTheme.text
                                    leftPadding:row.project.active?11:0
                                    Rectangle {visible:!!row.project.active;width:6;height:6;radius:3;color:uiTheme.accent;anchors.verticalCenter:parent.verticalCenter}
                                    text:row.project.title||""
                                    textFormat:Text.PlainText;font.pixelSize:13;font.weight:Font.DemiBold
                                    MouseArea {anchors.fill:parent;onClicked:workspace.select(row.index)}
                                    HoverHandler {id:hover}
                                    ToolTip.visible:hover.hovered;ToolTip.delay:500
                                    ToolTip.text:row.project.path||row.project.title||""
                                }
                                Text {visible:!row.tasks.length;text:"No agent activity";color:uiTheme.textDim;font.pixelSize:11}
                                Repeater {
                                    model:row.tasks.length
                                    Column {
                                        required property int index
                                        readonly property var task:row.tasks[index]||{}
                                        width:details.width;spacing:4
                                        Row {
                                            spacing:5
                                            Text {text:AgentStyle.agentSymbol(task.state);font.pixelSize:12;color:AgentStyle.agentTint(task.agent,task.state)}
                                            Text {
                                                width:details.width-20;wrapMode:Text.Wrap;maximumLineCount:2
                                                elide:Text.ElideRight;text:button.label(task)
                                                color:uiTheme.textDim;font.pixelSize:12
                                            }
                                        }
                                        Rectangle {
                                            height:4;width:parent.width;radius:2;color:uiTheme.well
                                            visible:task.progress!==undefined
                                            Rectangle {width:parent.width*(task.progress||0);height:4;radius:2;color:AgentStyle.agentTint(task.agent,task.state)}
                                        }
                                    }
                                }
                            }
                            Tool {
                                id:action;objectName:"agentStop"+row.index
                                anchors.right:parent.right;anchors.rightMargin:12;anchors.verticalCenter:parent.verticalCenter
                                enabled:!row.project.agent_stopping
                                text:row.project.agent_stopping?"Stopping…":row.project.agent_writes_stopped?"Resume":"Stop"
                                hint:text+" agents for "+row.project.title
                                onClicked:workspace.agents.toggleStop(row.project.project_id)
                            }
                        }
                    }
                }
            }
            Text {
                width:358;font.pixelSize:11;color:uiTheme.textDim;wrapMode:Text.Wrap
                text:"Stop blocks new agent edits and cancels agent jobs for this project. Completed edits are kept."
            }
        }
    }
}
