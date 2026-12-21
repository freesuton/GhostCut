import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import "MagicIdeas.js" as Ideas

Popup {
    id:panel
    objectName:"magicPanel"
    parent:Overlay.overlay
    x:parent.width-width-16;y:54
    padding:14;width:380;height:layout.implicitHeight+28
    focus:true
    background:Rectangle {radius:14;color:uiTheme.panel;border.color:uiTheme.outline}
    signal previewStarted()
    readonly property var ai:workspace.magic
    readonly property var clients:workspace.agents.clients
    property string key:ai.lastTab
    readonly property var client:clients.find(p=>p.key===panel.key)||clients[0]
    readonly property bool external:["gemini","antigravity","deepseek"].includes(key)
    readonly property bool idle:ai.stage==="idle"
    readonly property bool compose:idle && client.enabled && !manage
    property bool manage:false
    property string afterChoice:""
    function chooseFor(action) {afterChoice=action;choose.open()}
    function launch(){
        if (!options.app && key!=="antigravity") {chooseFor("launch");return}
        message=ai.openApp(key,"")
        if (message && !options.app) chooseFor("launch")
    }
    property string message:""
    property var options:({})
    property string modelId:"Default"
    property string effort:"Default"
    function refresh() {
        options=ai.options(key)
        modelId=options.models.includes(options.model)?options.model:"Default"
        effort=options.efforts.includes(options.effort)?options.effort:"Default"
    }
    function focusRequest() {
        if (!compose) return
        if (request.text.trim()==="" || request.text.trim()==="@selected")
            request.text=editor.selected && !external?"@selected ":""
        request.forceActiveFocus()
        request.cursorPosition=request.length
    }
    function submit() {
        if (!compose || request.inputMethodComposing) return
        if (external && !request.text.trim()) {launch();return}
        if (!options.app && key!=="antigravity") {chooseFor("submit");return}
        message=ai.start(key,request.text,modelId,effort)
        if (!message) request.clear()
        else if (message && external && !options.app && message.startsWith("Choose the installed")) chooseFor("submit")
    }
    onOpened:{refresh();focusRequest()}
    Connections {
        target:panel.ai
        function onChanged(){
            if (!panel.idle && panel.ai.provider && panel.key!==panel.ai.provider) {
                panel.key=panel.ai.provider;panel.refresh()
            }
        }
    }
    onClosed:{draftPlayer.stop();message="";manage=false}
    Connections {
        target:workspace
        function onSwitched(){request.clear();panel.close()}
    }
    FileDialog {
        id:choose
        title:panel.external?"Choose "+panel.client.name+" or its Start menu shortcut":"Choose "+(panel.key==="claude"?"claude.exe":"codex.exe")
        nameFilters:panel.external?["Applications (*.exe *.lnk)"]:["Command line runners (*.exe)"]
        onAccepted:{
            panel.message=panel.ai.chooseApp(panel.key,selectedFile);panel.refresh()
            if (!panel.message && panel.afterChoice==="launch") panel.launch()
            else if (!panel.message && panel.afterChoice==="submit") panel.submit()
            panel.afterChoice=""
        }
    }
    FileDialog {
        id:save
        fileMode:FileDialog.SaveFile
        defaultSuffix:panel.key==="codex"?"toml":panel.key==="deepseek"?"yml":"json"
        title:"Save a new GhostCut MCP configuration"
        onAccepted:panel.message=workspace.agents.saveConfig(panel.key,selectedFile)||"Configuration saved."
    }
    component Note:Text {
        Layout.fillWidth:true;horizontalAlignment:Text.AlignHCenter
        wrapMode:Text.Wrap;color:uiTheme.textDim;font.pixelSize:12;textFormat:Text.PlainText
    }
    component Logo:Rectangle {
        required property string provider
        required property color ink
        property int size:15
        implicitWidth:size;implicitHeight:size;radius:size*.24
        Image {
            id:appIcon;anchors.fill:parent
            source:panel.ai.icon(parent.provider)
            smooth:true
        }
        color:appIcon.status===Image.Ready?"transparent":provider==="claude"?"#d97757":provider==="codex"?"#efefee":"transparent"
        Text {
            anchors.centerIn:parent
            visible:appIcon.status!==Image.Ready
            text:({claude:"✳",codex:"◌",gemini:"✦",antigravity:"⌃",deepseek:"≈"})[parent.provider]||""
            color:parent.provider==="claude"?"white":parent.provider==="codex"?"black":parent.ink
            font.pixelSize:Math.round(parent.size*.84);font.bold:true
        }
    }
    contentItem:ColumnLayout {
        id:layout;spacing:10
        Rectangle {
            Layout.fillWidth:true;implicitHeight:60;radius:9;color:uiTheme.bg
            Item {
                id:clientTabs
                anchors.fill:parent;anchors.margins:3
                Repeater {
                    model:panel.clients
                    Tool {
                        id:tabButton
                        required property int index
                        // Two runners on top, three desktop apps below.
                        readonly property int cells:index<2?2:3
                        width:(clientTabs.width+2)/cells-2;height:26
                        x:(index<2?index:index-2)*(width+2)
                        y:index<2?0:28
                        required property var modelData
                        objectName:"provider"+modelData.key
                        checked:modelData.key===panel.key;flatStyle:!checked;enabled:panel.idle
                        Accessible.name:modelData.name
                        contentItem:Item {
                            Row {
                                anchors.centerIn:parent;spacing:4
                                Logo {provider:tabButton.modelData.key;ink:tabButton.modelData.color;opacity:tabButton.checked?1:.8}
                                Text {anchors.verticalCenter:parent.verticalCenter;text:tabButton.modelData.name;font.pixelSize:12;font.weight:Font.DemiBold;color:tabButton.tint}
                            }
                            Rectangle {visible:tabButton.modelData.count>0;width:4;height:4;radius:2;color:tabButton.modelData.color;x:parent.width-6;y:2}
                        }
                        onClicked:{
                            panel.key=modelData.key;panel.ai.lastTab=panel.key;panel.manage=false;panel.message=""
                            panel.refresh();panel.focusRequest()
                        }
                    }
                }
            }
        }
        ColumnLayout {
            visible:panel.idle && !panel.compose;spacing:9;Layout.fillWidth:true
            Logo {size:36;provider:panel.key;ink:panel.client.color;Layout.alignment:Qt.AlignHCenter;Layout.topMargin:6}
            Note {
                font.pixelSize:14;font.bold:true;color:uiTheme.text
                text:!panel.client.enabled?"Connect "+panel.client.name:panel.client.name+(panel.client.count>0?" connected":" · Waiting for connection")
            }
            Note {
                text:panel.key==="gemini"?"Import the local MCP file in Gemini if supported. Review and send your request there.":
                     panel.key==="deepseek"?"Connect DeepSeek Harness to GhostCut. Restart the client after setup.":
                     panel.external?"Connect "+panel.client.name+" to GhostCut. Restart the client after setup.":
                     "Let "+panel.client.name+" edit for you, with your "+panel.client.name+" plan. "+(panel.key==="claude"?"Magic uses Claude Code.":"Magic uses Codex.")
            }
            Note {text:panel.ai.path(panel.key);font.pixelSize:11;wrapMode:Text.WrapAnywhere;visible:panel.manage}
            RowLayout {
                Layout.alignment:Qt.AlignHCenter
                Tool {visible:panel.client.enabled;text:"Back";onClicked:{panel.manage=false;panel.message="";panel.focusRequest()}}
                Tool {
                    objectName:"toggleAgent";primary:!panel.client.enabled
                    text:panel.client.enabled?"Disconnect":"Connect "+panel.client.name
                    hint:panel.ai.path(panel.key)
                    onClicked:{
                        panel.message=panel.ai.setup(panel.key,!panel.client.enabled)
                        if (!panel.message) {panel.manage=false;panel.refresh();panel.focusRequest()}
                    }
                }
            }
            Note {visible:!panel.client.enabled;text:"No API key needed";font.pixelSize:11}
            Tool {
                Layout.alignment:Qt.AlignHCenter;flatStyle:true;visible:panel.external
                objectName:"magicLaunch";text:"Open "+panel.client.name;onClicked:panel.launch()
            }
            RowLayout {
                Layout.alignment:Qt.AlignHCenter
                Tool {
                    flatStyle:true;text:panel.client.enabled?"Save file…":"Manual setup"
                    onClicked:{
                        if (!panel.client.enabled) panel.message=workspace.agents.enable(panel.key)
                        if (panel.client.enabled) {panel.manage=true;save.open()}
                    }
                }
                Tool {
                    visible:panel.client.enabled;flatStyle:true;text:"Copy configuration"
                    onClicked:{config.text=workspace.agents.config(panel.key);config.selectAll();config.copy();config.clear();panel.message="Copied. Keep this configuration private."}
                }
                TextEdit {id:config;visible:false}
            }
        }
        ColumnLayout {
            visible:panel.compose;spacing:8;Layout.fillWidth:true
            RowLayout {
                Note {
                    text:panel.external?"What should "+panel.client.name+" do?":editor.duration?"What should change?":"What should it make?"
                    horizontalAlignment:Text.AlignLeft;color:uiTheme.text;font.weight:Font.DemiBold;font.pixelSize:13
                }
                Tool {
                    text:"✧";flatStyle:true;hint:"Ideas";onClicked:ideas.popup()
                    Menu {
                        id:ideas
                        Repeater {
                            model:Ideas.suggestions
                            MenuItem {required property var modelData;text:modelData[0];onTriggered:{request.text=modelData[1];panel.focusRequest()}}
                        }
                    }
                }
                Tool {
                    text:"◷";flatStyle:true;hint:"History";enabled:panel.ai.history.length>0;onClicked:historyMenu.popup()
                    Menu {
                        id:historyMenu
                        Repeater {
                            model:panel.ai.history
                            MenuItem {required property string modelData;text:modelData.slice(0,46);onTriggered:{request.text=modelData;panel.focusRequest()}}
                        }
                    }
                }
            }
            Note {
                visible:panel.external && !panel.client.count;text:panel.key==="gemini"?"Import the GhostCut MCP file in a Gemini client with local MCP support.":"Restart or refresh MCP in "+panel.client.name+" after connecting."
                horizontalAlignment:Text.AlignLeft
            }
            ScrollView {
                Layout.fillWidth:true;Layout.preferredHeight:Math.min(198,Math.max(66,request.contentHeight+18))
                clip:true
                ScrollBar.horizontal.policy:ScrollBar.AlwaysOff
                TextArea {
                    id:request;objectName:"magicRequest"
                    placeholderText:panel.external?"Describe an edit. Type @ to point to clips or the playhead.":
                        "Describe the edit, or leave this empty for the best cut. Type @ to point to clips."
                    placeholderTextColor:uiTheme.textDim;selectByMouse:true;color:uiTheme.text;font.pixelSize:13
                    textFormat:TextEdit.PlainText;wrapMode:TextEdit.Wrap;padding:8
                    background:Rectangle {color:uiTheme.field;radius:7;border.color:uiTheme.outline}
                    readonly property string partial:(text.slice(0,cursorPosition).match(/(?:^|\s)@([^\s@]*)$/)||[])[1]||""
                    readonly property bool pointing:activeFocus && !inputMethodComposing && /(?:^|\s)@[^\s@]*$/.test(text.slice(0,cursorPosition))
                    function pick(label) {
                        let start=cursorPosition-partial.length
                        remove(start,cursorPosition);insert(start,label+" ");cursorPosition=start+label.length+1
                    }
                    Keys.onPressed:event=>{
                        if (inputMethodComposing) return
                        if (suggestions.visible && (event.key===Qt.Key_Up || event.key===Qt.Key_Down)) {
                            suggestions.currentIndex=(suggestions.currentIndex+(event.key===Qt.Key_Up?-1:1)+suggestions.count)%suggestions.count
                            event.accepted=true
                        } else if ((event.key===Qt.Key_Return || event.key===Qt.Key_Enter) && !(event.modifiers&Qt.ShiftModifier)) {
                            event.accepted=true
                            if (suggestions.visible) pick(suggestions.model[suggestions.currentIndex])
                            else panel.submit()
                        }
                    }
                }
            }
            ListView {
                id:suggestions;visible:count>0;clip:true
                Layout.fillWidth:true;Layout.preferredHeight:Math.min(4,count)*24
                model:request.pointing?panel.ai.mentions(request.partial):[]
                onModelChanged:currentIndex=0
                delegate:Tool {
                    required property string modelData
                    text:"@"+modelData.slice(0,42);width:suggestions.width;height:24;flatStyle:!ListView.isCurrentItem
                    onClicked:request.pick(modelData)
                }
            }
            RowLayout {
                visible:!panel.external
                Tool {
                    text:panel.modelId.replace("claude-","").slice(0,24);hint:"Model";onClicked:modelMenu.popup()
                    Menu {
                        id:modelMenu
                        Repeater {model:panel.options.models||[];MenuItem {required property string modelData;text:modelData;onTriggered:panel.modelId=modelData}}
                    }
                }
                Tool {
                    text:panel.effort==="Default"?"Effort":panel.effort;onClicked:effortMenu.popup()
                    Menu {
                        id:effortMenu
                        Repeater {model:panel.options.efforts||[];MenuItem {required property string modelData;text:modelData;onTriggered:panel.effort=modelData}}
                    }
                }
            }
            RowLayout {
                Tool {flatStyle:true;text:"Manage connection";onClicked:{panel.manage=true;panel.message=""}}
                Tool {
                    visible:panel.key==="gemini";text:"Show File";flatStyle:true
                    onClicked:panel.message=panel.ai.showFile(panel.key)
                }
                Tool {flatStyle:true;text:panel.external?"Choose app…":"Runner…";hint:panel.options.app||"";onClicked:panel.chooseFor("")}
            }
            RowLayout {
                Layout.fillWidth:true
                Note {
                    horizontalAlignment:Text.AlignLeft;font.pixelSize:11
                    text:panel.external?(!request.text.trim()?"Opens the app. Enter a request here to work on a draft.":panel.key==="antigravity"?"Review and send in Antigravity.":"Opens "+panel.client.name+". Paste and send your request there."):"Uses your "+panel.client.name+" plan"
                }
                Tool {
                    objectName:"magicSubmit";primary:true
                    text:!panel.external?"Make it":request.text.trim()?"Start draft":"Open "+panel.client.name
                    enabled:!request.inputMethodComposing
                    onClicked:panel.submit()
                }
            }
        }
        ColumnLayout {
            visible:!panel.idle;spacing:9;Layout.fillWidth:true
            Note {
                color:uiTheme.text;font.bold:true;font.pixelSize:14
                text:({external:"Waiting for "+panel.client.name,running:"Making a draft",rendering:"Preparing preview",review:"Review draft",done:"Done",error:"Check Magic"})[panel.ai.stage]||""
            }
            Rectangle {
                visible:panel.ai.stage==="review" && draftPlayer.source.toString().length>0
                color:"black";Layout.fillWidth:true;Layout.preferredHeight:198
                VideoOutput {id:screen;anchors.fill:parent}
            }
            RowLayout {
                visible:panel.ai.stage==="review" && draftPlayer.source.toString().length>0
                Tool {text:draftPlayer.playbackState===MediaPlayer.PlayingState?"Ⅱ":"▶";onClicked:{
                    if (draftPlayer.playbackState===MediaPlayer.PlayingState) draftPlayer.pause()
                    else {panel.previewStarted();draftPlayer.play()}
                }}
                Slider {Layout.fillWidth:true;from:0;to:Math.max(1,draftPlayer.duration);value:draftPlayer.position;onMoved:draftPlayer.position=value}
            }
            Note {
                visible:panel.ai.stage==="external"
                text:panel.client.count>0?"MCP connected · "+panel.client.name:"Waiting for "+panel.client.name+" to connect to MCP"
            }
            RowLayout {
                Layout.alignment:Qt.AlignHCenter
                visible:panel.ai.stage==="external" && panel.external
                Tool {
                    visible:panel.ai.canCopyRequest;text:"Copy request";flatStyle:true
                    onClicked:panel.ai.copyRequest()
                }
                Tool {
                    visible:panel.key==="gemini";text:"Show MCP file";flatStyle:true
                    onClicked:panel.message=panel.ai.showFile("gemini")
                }
                Tool {text:"Reopen";flatStyle:true;onClicked:panel.launch()}
            }
            Note {text:panel.ai.status;maximumLineCount:5;elide:Text.ElideRight}
            RowLayout {
                Layout.alignment:Qt.AlignHCenter
                Tool {
                    objectName:"magicCancel"
                    text:panel.ai.stage==="review"?"Discard":panel.ai.stage==="done"?"Undo":panel.ai.stage==="error"?"Back":"Cancel"
                    onClicked:{draftPlayer.stop();if (panel.ai.stage==="done") panel.ai.undo();else panel.ai.discard()}
                }
                Tool {visible:panel.ai.stage==="external";objectName:"magicReview";text:"Review draft";primary:true;onClicked:panel.ai.finishExternal()}
                Tool {
                    visible:panel.ai.stage==="review";objectName:"magicApply";text:"Apply";primary:true
                    onClicked:{draftPlayer.stop();panel.ai.apply()}
                }
                Tool {visible:panel.ai.stage==="done";text:"Done";primary:true;onClicked:{panel.ai.discard();panel.close()}}
            }
        }
        Note {text:panel.message;visible:!!text;color:uiTheme.accent}
    }
    MediaPlayer {id:draftPlayer;source:panel.ai.preview;videoOutput:screen;audioOutput:AudioOutput {}}
}
