import "AgentStyle.js" as AgentStyle
import QtQuick
import QtQuick.Controls
import "Mac.js" as Mac

Item {
    id:strip
    objectName:"tabStrip"
    implicitHeight:28
    readonly property var tabs:workspace.tabs
    readonly property var projects:workspace.agents.projects
    readonly property int per:Mac.minTab+2
    readonly property int count:tabs.length*per+Mac.plusWidth<=width?tabs.length:Math.max(1,Math.floor((width-Mac.plusWidth-Mac.moreWidth-4)/per))
    readonly property int first:Math.max(0,Math.min(tabs.length-count,workspace.active-count+1))
    readonly property int hidden:tabs.length-count
    readonly property var widths:{
        let room=width-Mac.plusWidth-(hidden?Mac.moreWidth+4:0)-count*2
        const ideals=tabs.slice(first,first+count).map((t,i)=>Math.min(Mac.maxTab,Math.max(metrics.advanceWidth(t.name),projects[first+i]?.agent_state?116:0)+
            (tabs.length>1 || !t.blank?41:26)+(t.dirty?11:0)))
        const order=ideals.map((_,i)=>i).sort((x,y)=>ideals[x]-ideals[y])
        for(let j=0;j<order.length;j++) {
            let k=order[j]
            ideals[k]=Math.max(Mac.minTab,Math.min(ideals[k],room/(order.length-j)))
            room-=ideals[k]
        }
        return ideals
    }
    FontMetrics {id:metrics;font.pixelSize:13;font.weight:Font.Medium}
    Row {
        spacing:2
        Tool {
            visible:strip.hidden>0;width:Mac.moreWidth
            text:strip.hidden+" more tab"+(strip.hidden===1?"":"s")+" ⌄"
            onClicked:more.popup()
            Menu {
                id:more
                Instantiator {
                    model:strip.hidden
                    delegate:MenuItem {
                        required property int index
                        property int i:index<strip.first?index:index+strip.count
                        text:(strip.tabs[i]?.name||"")+(strip.tabs[i]?.dirty?" •":"")
                        onTriggered:workspace.select(i)
                    }
                    onObjectAdded:(index,obj)=>more.insertItem(index,obj)
                    onObjectRemoved:(index,obj)=>more.removeItem(obj)
                }
            }
        }
        Repeater {
            model:strip.count
            Rectangle {
                id:tab;required property int index
                property int at:index+strip.first
                property var info:strip.tabs[at]||{}
                readonly property var agent:strip.projects[at]||{}
                property bool single:strip.tabs.length===1
                property bool current:workspace.active===at
                property bool closable:!single || !info.blank
                objectName:"tab"+at
                height:28;radius:14;width:strip.widths[index]||Mac.minTab
                color:single?"transparent":current?uiTheme.well:hover.hovered?uiTheme.raised:"transparent"
                HoverHandler {id:hover}
                ToolTip.visible:hover.hovered && !closeButton.hovered
                ToolTip.delay:700
                ToolTip.text:info.path||info.name||""
                MouseArea {
                    anchors.fill:parent;acceptedButtons:Qt.LeftButton|Qt.RightButton
                    onClicked:e=>e.button===Qt.RightButton?tabMenu.popup():workspace.select(tab.at)
                }
                Text {
                    id:caption;x:13;y:tab.agent.agent_state?0:(parent.height-height)/2
                    width:Math.max(0,parent.width-(tab.closable?41:26)-(tab.info.dirty?11:0));textFormat:Text.PlainText
                    text:tab.info.name||"";font.pixelSize:13;font.weight:Font.Medium;elide:Text.ElideRight
                    color:tab.current&&!tab.single?uiTheme.text:uiTheme.textDim
                }
                Row {
                    id:badge;x:13;y:15;spacing:3;width:caption.width;visible:!!tab.agent.agent_state
                    Text {text:AgentStyle.agentSymbol(tab.agent.agent_state);color:AgentStyle.agentTint(tab.agent.agent_name,tab.agent.agent_state);font.pixelSize:10}
                    Text {
                        objectName:"agentBadge"+tab.at;width:Math.max(0,badge.width-15)
                        readonly property string stateName:tab.agent.agent_state||""
                        text:[tab.agent.agent_name,tab.agent.agent_progress!==undefined?Math.round(tab.agent.agent_progress*100)+"%":
                            stateName==="completed"?"":stateName.charAt(0).toUpperCase()+stateName.slice(1)].filter(Boolean).join(" ")
                        font.pixelSize:10;color:uiTheme.textDim;elide:Text.ElideRight
                    }
                }
                Rectangle {x:caption.x+caption.width+6;y:12;width:5;height:5;radius:3;color:uiTheme.textDim;visible:!!tab.info.dirty}
                Tool {
                    id:closeButton;text:"×";hint:"Close Tab "+root.hint("closeTab");flatStyle:true
                    width:16;height:16;y:6;x:parent.width-22
                    visible:tab.closable && (hover.hovered || (!tab.single && tab.current))
                    onClicked:workspace.closeTab(tab.at)
                }
                Menu {
                    id:tabMenu
                    MenuItem {text:"Close Tab";enabled:tab.closable;onTriggered:workspace.closeTab(tab.at)}
                    MenuItem {text:"Close Other Tabs";visible:!tab.single;height:visible?implicitHeight:0;onTriggered:workspace.closeTab(tab.at,true)}
                }
            }
        }
        Tool {objectName:"newTab";text:"+";width:Mac.plusWidth;height:26;flatStyle:true;hint:"New Tab "+root.hint("new");onClicked:workspace.newTab()}
    }
}
