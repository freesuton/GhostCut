import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import "Mac.js" as Mac

Dialog {
    id:settings;objectName:"settingsPanel"
    width:600;height:640;modal:true;anchors.centerIn:Overlay.overlay
    padding:0
    background:Rectangle {color:uiTheme.panel;radius:14;border.color:uiTheme.outline}
    component Caption:Text {color:uiTheme.text;font.pixelSize:13;font.weight:Font.Medium}
    component Section:Caption {color:uiTheme.textDim;font.bold:true;font.pixelSize:11;font.letterSpacing:1.4;Layout.topMargin:7}
    component Choice:Row {
        required property var items
        required property bool second
        signal pick(bool value)
        spacing:2
        Repeater {
            model:parent.items
            Tool {required property int index;required property string modelData;text:modelData;checked:(index===1)===parent.second;onClicked:parent.pick(index===1)}
        }
    }
    readonly property string page:["general","shortcuts","magic","updates"].includes(workspace.settingsPage)?workspace.settingsPage:Mac.defaultSettings
    property string recording:""
    property string message:""
    property string magicMessage:""
    property string editing:""
    onClosed:{recording="";message="";magicMessage=""}
    function start(action) {recording=action;message="";capture.forceActiveFocus()}
    function apply(action, combo) {
        const chosen=combo==="default"?Mac.keys[action].defaults:[combo]
        const conflict=Object.keys(Mac.keys).find(a=>a!==action && root.keys(a).some(k=>k && chosen.includes(k)))
        const reserved={"Ctrl+,":"Settings","Ctrl+C":"Copy","Ctrl+X":"Cut","Ctrl+V":"Paste"}
        const fixed=chosen.find(k=>reserved[k])
        if (conflict || fixed) {
            message="Already used by "+(conflict?Mac.keys[conflict].title:reserved[fixed])
            return
        }
        workspace.bind(action,combo)
        message="";recording=""
    }
    Menu {
        id:options
        MenuItem {text:"Change Shortcut";onTriggered:settings.start(settings.editing)}
        MenuItem {text:"Remove Shortcut";onTriggered:settings.apply(settings.editing,"")}
        MenuItem {text:"Restore Default";onTriggered:settings.apply(settings.editing,"default")}
    }
    contentItem:ColumnLayout {
        spacing:0
        Item {
            Layout.fillWidth:true;Layout.preferredHeight:70
            Row {
                anchors.centerIn:parent;spacing:2
                Repeater {
                    model:[{key:"general",label:"General",icon:"⚙"},{key:"shortcuts",label:"Shortcuts",icon:"⌨"},{key:"magic",label:"Magic",icon:"✧"},{key:"updates",label:"Updates",icon:"↻"}]
                    Rectangle {
                        id:tab;required property int index;required property var modelData
                        objectName:"settingsTab_"+modelData.key
                        width:90;height:56;radius:8
                        color:modelData.key===settings.page?uiTheme.well:over.containsMouse?uiTheme.raised:"transparent"
                        Column {
                            anchors.centerIn:parent;spacing:1
                            Caption {text:tab.modelData.icon;font.pixelSize:20;anchors.horizontalCenter:parent.horizontalCenter}
                            Caption {text:tab.modelData.label;anchors.horizontalCenter:parent.horizontalCenter}
                        }
                        MouseArea {
                            id:over;anchors.fill:parent;hoverEnabled:true
                            onClicked:{settings.recording="";settings.message="";settings.magicMessage="";workspace.settingsPage=tab.modelData.key}
                        }
                    }
                }
            }
            Tool {text:"×";anchors.right:parent.right;anchors.margins:12;anchors.verticalCenter:parent.verticalCenter;flatStyle:true;onClicked:settings.close()}
        }
        Rectangle {Layout.fillWidth:true;height:1;color:uiTheme.outline}
        ColumnLayout {
            visible:settings.page==="shortcuts";Layout.fillWidth:true;Layout.fillHeight:true;Layout.margins:24;spacing:12
            Caption {text:"Shortcuts";font.pixelSize:19;font.bold:true}
            TextField {
                id:search;Layout.fillWidth:true;placeholderText:"Search";color:uiTheme.text;placeholderTextColor:uiTheme.textDim
                background:Rectangle {radius:8;color:uiTheme.field}
                onActiveFocusChanged:if(activeFocus)settings.recording=""
            }
            ListView {
                id:capture;Layout.fillHeight:true;Layout.fillWidth:true;clip:true
                model:Object.keys(Mac.keys).filter(a=>Mac.keys[a].title.toLowerCase().includes(search.text.toLowerCase())
                    || root.keys(a).join(" ").toLowerCase().includes(search.text.toLowerCase()))
                ScrollBar.vertical:ScrollBar {}
                Keys.onPressed:event=>{
                    if(!settings.recording)return
                    event.accepted=true
                    if(event.key===Qt.Key_Escape){settings.recording="";settings.message="";return}
                    const combo=workspace.combination(event.key,event.modifiers)
                    if(combo)settings.apply(settings.recording,combo)
                }
                delegate:Column {
                    id:row;required property string modelData;required property int index
                    property var item:Mac.keys[modelData]
                    width:capture.width-10
                    Section {
                        height:32;verticalAlignment:Text.AlignVCenter;text:row.item.group.toUpperCase()
                        visible:row.index===0 || Mac.keys[capture.model[row.index-1]]?.group!==row.item.group
                    }
                    Rectangle {
                        width:parent.width;height:35;color:over.containsMouse?uiTheme.well:uiTheme.field;radius:5
                        Caption {x:10;anchors.verticalCenter:parent.verticalCenter;text:row.item.title+(workspace.shortcuts[row.modelData]!==undefined?"  •":"")}
                        Caption {
                            anchors.right:parent.right;anchors.rightMargin:12;anchors.verticalCenter:parent.verticalCenter
                            text:settings.recording===row.modelData?"Press keys…":root.keys(row.modelData).join("    ")||"Add"
                            color:settings.recording===row.modelData?uiTheme.accent:uiTheme.textDim
                        }
                        MouseArea {
                            id:over;anchors.fill:parent;hoverEnabled:true;acceptedButtons:Qt.LeftButton|Qt.RightButton
                            onClicked:e=>{
                                if(e.button===Qt.RightButton){settings.editing=row.modelData;options.popup()}
                                else settings.start(row.modelData)
                            }
                        }
                    }
                    RowLayout {
                        visible:row.modelData==="playPause";width:parent.width
                        Caption {Layout.leftMargin:18;text:"While skimming, play from";color:uiTheme.textDim;Layout.fillWidth:true}
                        Choice {items:["Playhead","Skimmer"];second:workspace.playFromSkimmer;onPick:v=>workspace.playFromSkimmer=v}
                    }
                }
            }
            RowLayout {
                Caption {Layout.fillWidth:true;wrapMode:Text.Wrap;font.pixelSize:11;color:uiTheme.textDim;text:settings.message||(settings.recording?"Press the new shortcut, or Esc to cancel.":"Click a shortcut to change it. Right-click for more.")}
                Tool {text:"Restore Defaults";enabled:Object.keys(workspace.shortcuts).length>0;onClicked:{workspace.bind("","");settings.recording="";settings.message=""}}
            }
        }
        ColumnLayout {
            visible:settings.page==="general";Layout.fillWidth:true;Layout.fillHeight:true;Layout.margins:24;spacing:14
            Caption {text:"General";font.pixelSize:19;font.bold:true}
            Section {text:"THEME"}
            RowLayout {
                spacing:10
                Repeater {
                    model:["auto","dark","grey","amber","light"]
                    ColumnLayout {
                        id:swatch;required property string modelData
                        property var sample:Mac.palettes[modelData]||Mac.palettes.dark
                        Rectangle {
                            Layout.preferredWidth:102;Layout.preferredHeight:62;radius:8
                            color:swatch.sample.panel;border.color:workspace.theme===swatch.modelData?uiTheme.accent:uiTheme.outline;border.width:2
                            Repeater {
                                model:swatch.modelData==="auto"?["light","dark"]:[swatch.modelData]
                                Item {
                                    id:part;required property string modelData;required property int index
                                    property var ink:Mac.palettes[modelData]
                                    width:swatch.modelData==="auto"?48:96;height:56;x:3+index*48;y:3;clip:true
                                    Rectangle {
                                        width:96;height:56;x:-part.index*48;color:part.ink.bg
                                        Rectangle {width:96;height:6;color:part.ink.panel}
                                        Rectangle {x:81;y:2;width:12;height:3;radius:2;color:part.ink.text}
                                        Rectangle {y:6;width:21;height:25;color:part.ink.panel}
                                        Rectangle {x:75;y:6;width:21;height:25;color:part.ink.panel}
                                        Rectangle {x:28;y:9;width:40;height:18;color:"black"}
                                        Rectangle {x:47;y:28;width:3;height:3;radius:2;color:part.ink.text}
                                        Repeater {
                                            model:3
                                            Item {
                                                required property int index
                                                Rectangle {x:3;y:9+index*6;width:8;height:4;color:part.ink.video}
                                                Rectangle {x:12;y:10+index*6;width:7;height:2;color:part.ink.textDim}
                                                Rectangle {x:78;y:10+index*5;width:15;height:2;color:part.ink.control}
                                                Rectangle {x:4+index*24;y:37;width:23;height:6;radius:2;color:part.ink.video}
                                                Rectangle {x:4+index*24;y:44;width:23;height:6;radius:2;color:part.ink.audio}
                                            }
                                        }
                                        Rectangle {x:35;y:33;width:1;height:23;color:part.ink.accent}
                                    }
                                }
                            }
                            MouseArea {anchors.fill:parent;onClicked:workspace.theme=swatch.modelData}
                        }
                        Caption {Layout.alignment:Qt.AlignHCenter;text:swatch.modelData[0].toUpperCase()+swatch.modelData.slice(1);font.pixelSize:11}
                    }
                }
            }
            Section {text:"VIEW"}
            RowLayout {
                Caption {text:"Media";Layout.fillWidth:true}
                Choice {items:["Thumbnails","List"];second:workspace.listView;onPick:v=>workspace.listView=v}
            }
            RowLayout {
                Caption {text:"Show time as";Layout.fillWidth:true}
                Choice {items:["00:00:05:15","0:05.50"];second:workspace.simpleTime;onPick:v=>workspace.simpleTime=v}
            }
            Section {text:"SAVING"}
            RowLayout {
                Layout.fillWidth:true
                ColumnLayout {
                    Layout.fillWidth:true
                    Caption {text:"Auto-save"}
                    Caption {Layout.fillWidth:true;wrapMode:Text.Wrap;color:uiTheme.textDim;font.pixelSize:11;text:workspace.autosave?"Saved projects save themselves as you edit.":"Projects change only when you save (Ctrl+S)."}
                }
                Switch {
                    id:autosave;checked:workspace.autosave;onClicked:workspace.autosave=checked
                    indicator:Rectangle {
                        width:34;height:20;radius:10;color:autosave.checked?uiTheme.accent:uiTheme.control
                        Rectangle {x:autosave.checked?16:2;y:2;width:16;height:16;color:"white";radius:8}
                    }
                }
            }
            Section {text:"EXPORT"}
            RowLayout {
                Layout.fillWidth:true
                ColumnLayout {
                    Layout.fillWidth:true
                    Caption {text:"FCPXML timeline"}
                    Caption {
                        Layout.fillWidth:true;color:uiTheme.textDim;font.pixelSize:11;wrapMode:Text.Wrap
                        text:"Adds FCPXML (.fcpxml) to the Export format list for Final Cut Pro and DaVinci Resolve."
                    }
                }
                Switch {
                    id:xmlToggle;objectName:"fcpxmlToggle"
                    checked:workspace.fcpxmlEnabled;onClicked:workspace.fcpxmlEnabled=checked
                    indicator:Rectangle {
                        width:34;height:20;radius:10;color:xmlToggle.checked?uiTheme.accent:uiTheme.control
                        Rectangle {x:xmlToggle.checked?16:2;y:2;width:16;height:16;color:"white";radius:8}
                    }
                }
            }
            Item {Layout.fillHeight:true}
        }
        ColumnLayout {
            visible:settings.page==="magic";Layout.fillWidth:true;Layout.fillHeight:true;Layout.margins:24;spacing:12
            objectName:"settingsMagicPage"
            Caption {text:"Magic";font.pixelSize:19;font.bold:true}
            Caption {
                Layout.fillWidth:true;wrapMode:Text.Wrap;color:uiTheme.textDim;font.pixelSize:12
                text:"Connect AI apps to GhostCut over local MCP. GhostCut stores no model API keys."
            }
            Section {text:"AI APPS"}
            ListView {
                Layout.fillWidth:true;Layout.fillHeight:true;clip:true;spacing:8
                model:workspace.agents.clients
                ScrollBar.vertical:ScrollBar {}
                delegate:Rectangle {
                    id:agentRow;required property var modelData
                    readonly property string note:agentRow.modelData.count>0?("Connected ("+agentRow.modelData.count+" active)"):
                        agentRow.modelData.enabled?(agentRow.modelData.key==="gemini"?"Import the MCP file in Gemini · "+workspace.magic.path(agentRow.modelData.key):
                            "Configured · "+workspace.magic.path(agentRow.modelData.key)):
                        ({claude:"Adds GhostCut to Claude Desktop and uses Claude Code for Magic drafts.",
                          codex:"Adds GhostCut to Codex (~/.codex/config.toml) for ChatGPT and Magic drafts.",
                          gemini:"Creates an MCP file to import in Gemini Local MCP.",
                          antigravity:"Adds GhostCut to Antigravity (~/.gemini/config/mcp_config.json).",
                          deepseek:"Adds GhostCut to DeepSeek Harness desktop profile."})[agentRow.modelData.key]||"Not connected"
                    width:ListView.view.width-10;height:72;radius:8;color:uiTheme.field;border.color:uiTheme.outline
                    RowLayout {
                        anchors.fill:parent;anchors.margins:12;spacing:8
                        Rectangle {
                            width:10;height:10;radius:5
                            color:agentRow.modelData.count>0?agentRow.modelData.color:agentRow.modelData.enabled?uiTheme.accent:uiTheme.textFaint
                        }
                        ColumnLayout {
                            Layout.fillWidth:true;spacing:2
                            Caption {text:agentRow.modelData.name;font.weight:Font.DemiBold}
                            Caption {
                                Layout.fillWidth:true;elide:Text.ElideMiddle;font.pixelSize:11;color:uiTheme.textDim
                                text:agentRow.note
                            }
                        }
                        Tool {
                            visible:agentRow.modelData.enabled && agentRow.modelData.key==="gemini";flatStyle:true;text:"Show File"
                            onClicked:settings.magicMessage=workspace.magic.showFile("gemini")||"Opened the Gemini MCP folder."
                        }
                        Tool {
                            visible:agentRow.modelData.enabled;flatStyle:true;text:"Copy"
                            onClicked:{
                                magicConfigCopy.text=workspace.agents.config(agentRow.modelData.key)
                                magicConfigCopy.selectAll();magicConfigCopy.copy();magicConfigCopy.clear()
                                settings.magicMessage="Copied "+agentRow.modelData.name+" MCP config."
                            }
                        }
                        Tool {
                            objectName:"settingsAgent_"+agentRow.modelData.key
                            primary:!agentRow.modelData.enabled
                            text:agentRow.modelData.enabled?"Disconnect":"Connect"
                            onClicked:settings.magicMessage=workspace.magic.setup(agentRow.modelData.key,!agentRow.modelData.enabled)||
                                (agentRow.modelData.enabled?"Disconnected "+agentRow.modelData.name+".":"Connected "+agentRow.modelData.name+".")
                        }
                    }
                }
            }
            RowLayout {
                visible:workspace.agents.clients.some(c=>c.count>0)
                Layout.fillWidth:true;spacing:8
                Caption {text:"Active sessions:";font.pixelSize:11;color:uiTheme.textDim}
                Repeater {
                    model:workspace.agents.clients.filter(c=>c.count>0)
                    Row {
                        required property var modelData
                        spacing:4
                        Rectangle {width:7;height:7;radius:4;anchors.verticalCenter:parent.verticalCenter;color:modelData.color}
                        Caption {text:modelData.name+" ("+modelData.count+")";font.pixelSize:11}
                    }
                }
            }
            TextEdit {id:magicConfigCopy;visible:false}
            Caption {
                visible:!!settings.magicMessage;Layout.fillWidth:true;wrapMode:Text.Wrap
                font.pixelSize:11;color:uiTheme.textDim;text:settings.magicMessage
            }
        }
        ColumnLayout {
            visible:settings.page==="updates";Layout.fillWidth:true;Layout.fillHeight:true;Layout.margins:24;spacing:14
            objectName:"settingsUpdatesPage"
            Caption {text:"Updates";font.pixelSize:19;font.bold:true}
            Rectangle {
                Layout.fillWidth:true;implicitHeight:softwareUpdateBox.implicitHeight+28;radius:10;color:uiTheme.field;border.color:uiTheme.outline
                ColumnLayout {
                    id:softwareUpdateBox;anchors.fill:parent;anchors.margins:14;spacing:10
                    Caption {text:"Software Update";font.weight:Font.DemiBold}
                    RowLayout {
                        Caption {text:"Installed version";color:uiTheme.textDim;Layout.fillWidth:true}
                        Caption {objectName:"installedVersionLabel";text:"GhostCut "+workspace.updates.currentVersion}
                    }
                    RowLayout {
                        Caption {text:"Last checked";color:uiTheme.textDim;Layout.fillWidth:true}
                        Caption {text:workspace.updates.lastChecked}
                    }
                    Rectangle {Layout.fillWidth:true;height:1;color:uiTheme.outline}
                    RowLayout {
                        Layout.fillWidth:true
                        Caption {text:"Automatic checks";color:uiTheme.textDim;Layout.fillWidth:true}
                        Caption {objectName:"autoCheckUpdatesLabel";text:"Every launch"}
                    }
                    RowLayout {
                        spacing:8
                        Tool {
                            objectName:"checkUpdatesButton"
                            text:workspace.updates.checking?"Checking…":"Check for Updates…"
                            enabled:!workspace.updates.checking && !workspace.updates.installing
                            onClicked:workspace.updates.check(true)
                        }
                        Tool {
                            objectName:"downloadUpdateButton"
                            visible:workspace.updates.hasUpdate;primary:true
                            enabled:!workspace.updates.installing
                            text:workspace.updates.readyToRestart?"Restart & Install"
                                :workspace.updates.hasPatch?(workspace.updates.patchSizeText?"Install "+workspace.updates.availableVersion+" ("+workspace.updates.patchSizeText+")":"Install "+workspace.updates.availableVersion)
                                :"Download "+workspace.updates.availableVersion+"…"
                            onClicked:{
                                if (workspace.updates.hasPatch || workspace.updates.readyToRestart) workspace.updates.installUpdate()
                                else workspace.updates.openDownload()
                            }
                        }
                        Tool {
                            visible:workspace.updates.hasPatch && !workspace.updates.installing
                            flatStyle:true;text:"Full ZIP"
                            onClicked:workspace.updates.openDownload()
                        }
                    }
                    ProgressBar {
                        visible:workspace.updates.installing
                        Layout.fillWidth:true;from:0;to:1;value:workspace.updates.progress
                    }
                    Caption {
                        visible:!!workspace.updates.message;Layout.fillWidth:true;wrapMode:Text.Wrap;font.pixelSize:12
                        color:workspace.updates.status==="error"?"#e5735c":workspace.updates.hasUpdate?uiTheme.accent:uiTheme.textDim
                        text:workspace.updates.message
                    }
                    Caption {
                        visible:workspace.updates.hasUpdate && !!workspace.updates.releaseNotes
                        Layout.fillWidth:true;wrapMode:Text.Wrap;font.pixelSize:11;color:uiTheme.textDim;maximumLineCount:5;elide:Text.ElideRight
                        text:workspace.updates.releaseNotes
                    }
                }
            }
            Rectangle {
                Layout.fillWidth:true;implicitHeight:releaseNotesBox.implicitHeight+28;radius:10;color:uiTheme.field;border.color:uiTheme.outline
                ColumnLayout {
                    id:releaseNotesBox;anchors.fill:parent;anchors.margins:14;spacing:10
                    Caption {text:"Release Notes";font.weight:Font.DemiBold}
                    Caption {
                        Layout.fillWidth:true;wrapMode:Text.Wrap;font.pixelSize:12;color:uiTheme.textDim
                        text:"Each update lists what’s new before you install it. Every version’s notes and checksums are on GitHub."
                    }
                    Tool {text:"View GitHub Releases";onClicked:workspace.updates.openReleases()}
                }
            }
            Item {Layout.fillHeight:true}
        }
    }
}
