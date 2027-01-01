import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "Mac.js" as Mac

Rectangle {
    id: panel
    required property var appRoot
    objectName:"inspector"
    enabled:!editor.restricted
    color:uiTheme.panel
    readonly property var chosen:editor.clips.filter(c=>c.selected)
    readonly property var visual:chosen.find(c=>c.track>0)
    readonly property var sound:chosen.find(c=>c.track<0)
    readonly property var first:visual||sound
    readonly property bool captions:!!appRoot.captionKey && !!editor.captionTrack.style
    readonly property int count:new Set(chosen.map(c=>c.linkId||c.id)).size
    readonly property var next:visual?editor.clips.find(c=>c.track===visual.track && c.start===visual.start+visual.length):null
    readonly property var previous:visual?editor.clips.find(c=>c.track===visual.track && c.start+c.length===visual.start):null
    component TransitionRow:ColumnLayout {
        id:tr
        required property bool out
        readonly property var target:out?panel.next:panel.visual
        readonly property var kinds:["","dissolve","dipToBlack","wipe"]
        Layout.fillWidth:true
        Choice {
            label:tr.out?"Out":"In";options:["None","Cross Dissolve","Dip to Black","Wipe"]
            current:tr.kinds.indexOf(tr.target?.transition||"")
            onPick:i=>editor.transition(panel.visual.id,tr.out,tr.kinds[i],tr.target?.transitionSeconds||.5)
        }
        Parameter {
            visible:!!tr.target?.transition;label:"Duration";amount:tr.target?.transitionSeconds||.5;low:.04;high:10;step:.01;suffix:"s"
            onChange:v=>editor.transition(panel.visual.id,tr.out,tr.target.transition,v)
        }
    }
    component Curves:ColumnLayout {
        id:curves;required property bool audio
        readonly property var clip:audio?panel.sound:panel.visual
        Layout.fillWidth:true
        Repeater {
            model:["fadeInCurve","fadeOutCurve"]
            Choice {
                required property int index;required property string modelData
                readonly property var values:["linear","easeIn","easeOut","smooth"]
                visible:!!(index?curves.clip?.fadeOut:curves.clip?.fadeIn)
                label:index?"Out Curve":"In Curve";options:["Linear","Exponential","Logarithmic","S-Curve"]
                current:values.indexOf(curves.clip?.effects?.[modelData]||"linear")
                onPick:i=>editor.effect(curves.audio,modelData,{curve:values[i]})
            }
        }
    }
    component Section: ColumnLayout {
        id: section
        property string title
        property bool defaultExpanded:true
        readonly property string foldKey:"section/"+title
        property bool expanded:workspace.windowLayout.read(foldKey,defaultExpanded)
        spacing:8
        Layout.fillWidth:true
        Text {
            objectName:"section"+section.title
            text:(section.expanded?"⌄  ":"›  ")+section.title.toUpperCase()
            color:uiTheme.textFaint; font.pixelSize:10; font.letterSpacing:1.4; font.bold:true
            MouseArea {anchors.fill:parent; onClicked:{section.expanded=!section.expanded;workspace.windowLayout.write(section.foldKey,section.expanded)}}
        }
    }
    component AnalysisProgress: ColumnLayout {
        Layout.fillWidth:true
        RowLayout {
            ProgressBar {Layout.fillWidth:true;value:editor.analysis.progress/100}
            Text {text:editor.analysis.progress+"%";font.pixelSize:11;color:uiTheme.textDim}
            Tool {text:editor.analysis.zh?"取消":"Cancel";onClicked:editor.cancelAnalysis()}
        }
        Text {
            Layout.fillWidth:true;wrapMode:Text.Wrap;color:uiTheme.textDim;font.pixelSize:11
            text:editor.analysis.kind==="video"?"Stabilizing…":
                (editor.analysis[editor.analysis.mode]||editor.analysis.title)+(editor.analysis.zh?" · 处理中，完成前播放原声。":" · Original plays until ready.")
        }
    }
    component Field: TextField {
        Layout.fillWidth:true; implicitHeight:28
        horizontalAlignment:Text.AlignHCenter; color:uiTheme.text
        font.pixelSize:12; font.weight:Font.DemiBold; selectByMouse:true
        background:Rectangle {radius:7; color:uiTheme.field; border.color:parent.activeFocus?uiTheme.textDim:"transparent"}
        Keys.onEscapePressed:panel.forceActiveFocus()
        onAccepted:panel.forceActiveFocus()
    }
    component ValueRow: RowLayout {
        id: control
        required property string label
        required property bool audio
        readonly property var c:audio?panel.sound:panel.visual
        readonly property bool volume:label==="Volume"
        readonly property real val:!c?0:volume?c.gain:(label==="Fade In"?c.fadeIn:c.fadeOut)/editor.fps
        spacing:10
        Text {text:control.label; color:uiTheme.text; font.pixelSize:12; Layout.preferredWidth:70}
        Slider {
            id:slider; Layout.fillWidth:true; implicitHeight:26; focusPolicy:Qt.NoFocus
            from:control.volume?-60:0; to:control.volume?12:Math.max(0.04,(control.c?.length||1)/editor.fps)
            value:control.val; stepSize:control.volume?0.1:1/editor.fps
            onPressedChanged:if (!pressed) editor.clipValue(control.audio,control.label,value)
            background: Rectangle {
                x:slider.leftPadding; y:slider.height/2-1; width:slider.availableWidth; height:2; color:uiTheme.control
                Rectangle {width:parent.width*slider.visualPosition; height:2; color:uiTheme.text}
            }
            handle:Rectangle {x:slider.leftPadding+slider.visualPosition*(slider.availableWidth-width); y:slider.height/2-6; width:12; height:12; radius:6; color:uiTheme.text}
        }
        Field {
            id:number; Layout.fillWidth:false; Layout.preferredWidth:72
            text:(slider.pressed?slider.value:control.val).toFixed(control.volume?1:2)+(control.volume?" dB":"s")
            onEditingFinished:{
                const v=parseFloat(text)
                if (isFinite(v)) editor.clipValue(control.audio,control.label,v)
                text=Qt.binding(()=> (slider.pressed?slider.value:control.val).toFixed(control.volume?1:2)+(control.volume?" dB":"s"))
            }
        }
    }
    RowLayout {
        anchors.left:parent.left;anchors.right:parent.right;anchors.margins:16;spacing:6;height:44
        Text {visible:panel.captions || !!panel.first?.isTitle;text:panel.captions?"CC":"Aa";color:uiTheme.textDim;font.pixelSize:13}
        Glyph {visible:!panel.captions && !panel.first?.isTitle;Layout.preferredWidth:16;Layout.preferredHeight:16; symbol:panel.first?"film":"sequence"; ink:uiTheme.textDim}
        Text {
            Layout.fillWidth:true;Layout.minimumWidth:0
            textFormat:Text.PlainText;text:panel.captions?"Captions":!panel.first?"Sequence":panel.count>1?panel.count+" clips":panel.first.isTitle?panel.first.title.string.replace(/\n/g," "):editor.assets[panel.first.asset]?.name||""
            color:uiTheme.text; elide:Text.ElideRight; font.pixelSize:13; font.weight:Font.DemiBold
        }
        Tool {
            id:addEffect;objectName:"addEffect"
            readonly property var missing:Object.keys(effects.names).filter(k=>editor.effectOptions[k])
            readonly property var pastes:missing.filter(k=>editor.effectOptions.sections.includes(k))
            visible:!panel.captions && (missing.length>0 || editor.effectOptions.pasteGrade)
            text:"+";hint:"Add effect";flatStyle:true;Layout.preferredWidth:24
            onClicked:effectMenu.popup(width-effectMenu.width,height)
            function apply(key,action) {
                if(action==="pasteGrade")editor.properties(action)
                else editor.effectAction(key,action)
                const item=effects.reveal(key)
                Qt.callLater(()=>{
                    if(item && item.visible)
                        scroll.contentY=Math.max(0,Math.min(scroll.contentHeight-scroll.height,item.mapToItem(sections,0,0).y-8))
                })
            }
            Menu {
                id:effectMenu;objectName:"addEffectMenu"
                Repeater {
                    model:addEffect.missing
                    MenuItem {
                        required property string modelData
                        text:effects.names[modelData];objectName:"add_"+modelData
                        onTriggered:addEffect.apply(modelData,"add")
                    }
                }
                MenuSeparator {visible:addEffect.missing.length>0 && (editor.effectOptions.pasteGrade || addEffect.pastes.length>0)}
                MenuItem {
                    visible:editor.effectOptions.pasteGrade;height:visible?implicitHeight:0
                    text:"Paste Grade";onTriggered:addEffect.apply("grade","pasteGrade")
                }
                Repeater {
                    model:addEffect.pastes
                    MenuItem {
                        required property string modelData
                        text:"Paste "+effects.names[modelData]
                        onTriggered:addEffect.apply(modelData,"paste")
                    }
                }
            }
        }
        Tool {
            objectName:"clipProperties";visible:!!panel.first && !panel.captions
            text:"⋮";hint:"Clip properties";flatStyle:true;Layout.preferredWidth:24
            onClicked:props.popup(width-props.width,height)
            Menu {
                id:props;objectName:"clipPropertiesMenu"
                MenuItem {text:"Copy Properties";enabled:panel.count===1;onTriggered:editor.properties("copy")}
                MenuItem {text:"Paste Properties";enabled:editor.copiedProperties;onTriggered:editor.properties("paste")}
                MenuItem {text:"Copy Grade";enabled:editor.effectOptions.copyGrade;onTriggered:editor.properties("copyGrade")}
                MenuItem {text:"Paste Grade";enabled:editor.effectOptions.pasteGrade;onTriggered:editor.properties("pasteGrade")}
                MenuSeparator {}
                MenuItem {text:"Reset All";enabled:editor.effectOptions.reset;onTriggered:editor.properties("reset")}
                MenuItem {text:"Remove All Effects";enabled:editor.effectOptions.remove;onTriggered:editor.properties("removeEffects")}
            }
        }
    }
    Flickable {
        id:scroll
        anchors.fill:parent; anchors.topMargin:48; clip:true
        contentHeight:sections.implicitHeight+20; boundsBehavior:Flickable.StopAtBounds
        ScrollBar.vertical:ScrollBar {}
        ColumnLayout {
            id:sections; x:16; width:parent.width-32; spacing:22
            Section {
                title:"Frame"; visible:!panel.first && !panel.captions
                Tool {
                    visible:parent.expanded; Layout.fillWidth:true
                    contentItem:Text {leftPadding:11; color:uiTheme.text; verticalAlignment:Text.AlignVCenter
                        text:editor.frameWidth+" × "+editor.frameHeight; font.pixelSize:12
                        Text {text:"⌄"; anchors.right:parent.right; rightPadding:10; color:uiTheme.textDim}
                    }
                    onClicked:sizes.popup()
                    Menu {
                        id:sizes
                        Repeater {
                            model:Mac.presets
                            MenuItem {
                                required property var modelData
                                text:modelData.name+"    ›"
                                onTriggered:{choices.group=modelData;choices.popup()}
                            }
                        }
                        MenuSeparator {}
                        MenuItem {text:"Custom…";onTriggered:{w.forceActiveFocus();w.selectAll()}}
                    }
                    Menu {
                        id:choices
                        property var group
                        Repeater {
                            model:choices.group?choices.group.sizes:[]
                            MenuItem {
                                required property var modelData
                                text:modelData[0]+" × "+modelData[1]
                                onTriggered:editor.frameSize(modelData[0],modelData[1])
                            }
                        }
                    }
                }
                RowLayout {
                    visible:parent.expanded
                    Field {id:w; text:editor.frameWidth; validator:IntValidator {bottom:16;top:8192}
                        onEditingFinished:{editor.frameSize(Number(text),editor.frameHeight);text=Qt.binding(()=>editor.frameWidth)}}
                    Text {text:"×"; color:uiTheme.textFaint}
                    Field {text:editor.frameHeight; validator:IntValidator {bottom:16;top:8192}
                        onEditingFinished:{editor.frameSize(editor.frameWidth,Number(text));text=Qt.binding(()=>editor.frameHeight)}}
                }
            }
            Section {title:"Frame rate"; visible:!panel.first && !panel.captions
                Tool {
                    visible:parent.expanded;Layout.fillWidth:true;objectName:"frameRate"
                    text:Number(editor.fps.toFixed(3))+" fps   ⌄";onClicked:rates.popup()
                    Menu {
                        id:rates
                        Repeater {
                            model:Mac.frameRates
                            MenuItem {
                                required property real modelData
                                text:modelData+" fps";checkable:true;checked:editor.fps===modelData
                                onTriggered:editor.setRate(modelData)
                            }
                        }
                        MenuSeparator {}
                        MenuItem {text:"Custom…";onTriggered:{customRate.forceActiveFocus();customRate.selectAll()}}
                    }
                }
                RowLayout {
                    visible:parent.expanded
                    Field {
                        id:customRate;objectName:"customRate";text:Number(editor.fps.toFixed(3))
                        validator:DoubleValidator {bottom:1;top:240;decimals:3;notation:DoubleValidator.StandardNotation;locale:"C"}
                        onEditingFinished:{editor.setRate(Number(text));text=Qt.binding(()=>Number(editor.fps.toFixed(3)))}
                    }
                    Text {text:"fps";color:uiTheme.textDim;font.pixelSize:12}
                }
                Text {
                    visible:parent.expanded && !editor.settingsLocked && !editor.assets.some(a=>a.video && !a.image)
                    text:"Matches the first video you import.";color:uiTheme.textFaint;font.pixelSize:11
                }
            }
            Section {
                title:"Dynamic range";defaultExpanded:false;visible:!panel.first && !panel.captions
                Choice {visible:parent.expanded;label:"";options:["SDR (Rec. 709)","HDR (HLG)"];current:editor.hdr?1:0;onPick:i=>editor.setHDR(i===1)}
                Text {visible:parent.expanded;Layout.fillWidth:true;wrapMode:Text.Wrap;font.pixelSize:11;color:uiTheme.textDim
                    text:editor.hdr?"10-bit HLG preview and HEVC export.":"HDR footage is converted to SDR."}
            }
            Section {
                title:"Solid";visible:!!panel.visual?.solid
                Tool {visible:parent.expanded;Layout.fillWidth:true;text:"Color";onClicked:{let c=panel.visual.effects.color;solidPicker.selectedColor=Qt.rgba(c.r,c.g,c.b,1);solidPicker.open()}}
                ColorDialog {id:solidPicker;onAccepted:editor.effect(false,"color",{color:selectedColor})}
            }
            Section {
                id:playback;title:"Playback";visible:!!panel.sound || !!panel.visual?.timed
                ValueRow {visible:playback.expanded && !!panel.sound;label:"Volume";audio:true}
                SpeedControl {visible:playback.expanded && !!panel.first?.timed;clip:panel.first;appRoot:panel.appRoot}
            }
            Section {
                id:camera;title:"Stabilization";visible:!!panel.visual?.timed
                readonly property var path:panel.visual?.stabilization||({})
                readonly property bool hasPath:!!path.settings
                readonly property bool running:editor.analysis.kind==="video"
                readonly property bool locked:editor.tracks.some(t=>t.lane===panel.visual?.track && t.locked)
                readonly property int total:panel.chosen.filter(c=>c.track>0 && c.timed).length
                readonly property var key:hasPath && path.adjustable && total===1 ? editor.strengthKey(clipID,panel.appRoot.frame):({})
                function setKey(value) {
                    if(key.time===undefined)return
                    let keys=(opts.keys||[]).filter(k=>Math.abs(k.time-key.time)>=0.000001)
                    if(value!==undefined)keys.push({time:key.time,value:value})
                    update("keys",keys.sort((a,b)=>a.time-b.time))
                }
                property var draft:({})
                property string modeTab:"ai"
                readonly property var opts:hasPath?path.settings:draft
                property int clipID:panel.visual?.id||0
                onClipIDChanged:draft=({})
                function update(key,value){
                    let patch={};patch[key]=value
                    if(hasPath)editor.stabilize("adjust",patch)
                    else draft=Object.assign({},draft,patch)
                }
                ColumnLayout {
                    visible:camera.expanded;Layout.fillWidth:true;spacing:8
                    RowLayout {
                        visible:camera.total===1 && camera.hasPath && !camera.running && !workspace.magic.smartRunning
                        enabled:!camera.locked
                        Tool {
                            visible:!!camera.path.covers
                            checked:!!camera.path.enabled;flatStyle:true
                            text:!checked?"Off":camera.opts.autoZoom===false?"Zoom off":"Zoom "+((camera.path.zoom||1)*100).toFixed(1)+"%"
                            hint:"Toggle stabilization";onClicked:editor.stabilize("toggle",{})
                        }
                        Item {Layout.fillWidth:true}
                        Tool {text:"Reset";onClicked:{camera.draft=({});editor.stabilize("reset",{})}}
                    }
                    RowLayout {
                        Layout.fillWidth:true;spacing:4
                        enabled:!camera.locked && !camera.running && !workspace.magic.smartRunning
                        Tool {
                            objectName:"stabilizeTabAI"
                            Layout.fillWidth:true;text:"✧  AI Smart"
                            checked:camera.modeTab==="ai"
                            onClicked:camera.modeTab="ai"
                        }
                        Tool {
                            objectName:"stabilizeTabManual"
                            Layout.fillWidth:true;text:"Manual"
                            checked:camera.modeTab==="manual"
                            onClicked:camera.modeTab="manual"
                        }
                    }
                    ColumnLayout {
                        visible:camera.modeTab==="ai"
                        Layout.fillWidth:true;spacing:8
                        ColumnLayout {
                            visible:!camera.running && !workspace.magic.smartRunning;enabled:!camera.locked
                            Layout.fillWidth:true;spacing:6
                            RowLayout {
                                Layout.fillWidth:true;spacing:4
                                Repeater {
                                    model:[{tier:108,label:"Light",hint:"Light — minimal cropping to protect portraits & edge captions"},
                                           {tier:116,label:"Balanced",hint:"Balanced — recommended blend of smoothness & framing"},
                                           {tier:128,label:"Strong",hint:"Strong — maximum stabilization for heavy handheld shake"}]
                                    Tool {
                                        required property var modelData
                                        objectName:"smartZoom"+modelData.tier
                                        Layout.fillWidth:true
                                        text:modelData.label
                                        checked:workspace.magic.smartZoomTier===modelData.tier
                                        enabled:editor.analysis.count===0 && !workspace.magic.smartRunning
                                        hint:modelData.hint
                                        onClicked:workspace.magic.smartZoomTier=modelData.tier
                                    }
                                }
                            }
                            Tool {
                                objectName:"smartStabilize"
                                Layout.fillWidth:true
                                enabled:editor.analysis.count===0 && !workspace.magic.smartRunning
                                text:workspace.magic.connectedClientName
                                    ?(camera.total>1?"✧  AI Stabilize "+camera.total+" clips · "+workspace.magic.connectedClientName:"✧  AI Stabilize · "+workspace.magic.connectedClientName)
                                    :"✧  Connect AI for Smart Stabilize…"
                                hint:workspace.magic.connectedClientName
                                    ?"Analyze frames and motion with "+workspace.magic.connectedClientName+" to tune stabilization parameters"
                                    :"Connect Claude, ChatGPT, Antigravity, Gemini or DeepSeek in Magic settings"
                                onClicked:{
                                    const r=workspace.magic.smartStabilize()
                                    if (r==="unconnected") panel.appRoot.openMagicSetup()
                                }
                            }
                        }
                        RowLayout {
                            visible:workspace.magic.smartRunning
                            Layout.fillWidth:true;spacing:8
                            BusyIndicator {running:visible;Layout.preferredWidth:16;Layout.preferredHeight:16}
                            Text {
                                Layout.fillWidth:true;elide:Text.ElideRight;font.pixelSize:11;color:uiTheme.textDim
                                text:workspace.magic.smartStatus||"AI analyzing frames…"
                            }
                            Tool {text:"Cancel";onClicked:workspace.magic.cancelSmartStabilize()}
                        }
                        Text {
                            objectName:"smartStabilizeNote"
                            visible:!!text;Layout.fillWidth:true;wrapMode:Text.Wrap;font.pixelSize:11;color:uiTheme.textDim
                            text:workspace.magic.smartNote
                        }
                        Text {
                            visible:!!text;Layout.fillWidth:true;wrapMode:Text.Wrap;font.pixelSize:11;color:uiTheme.accent
                            text:workspace.magic.smartError
                        }
                    }
                    ColumnLayout {
                        visible:camera.modeTab==="manual"
                        Layout.fillWidth:true;spacing:8
                        RowLayout {
                            visible:!camera.running && !workspace.magic.smartRunning;enabled:!camera.locked
                            Item {Layout.fillWidth:true}
                            Tool {
                                objectName:"stabilize";text:camera.total>1?"Stabilize "+camera.total+" clips":camera.hasPath?"Reanalyze":"Stabilize"
                                enabled:editor.analysis.count===0 && !workspace.magic.smartRunning
                                onClicked:editor.stabilize("start",camera.hasPath?{}:camera.draft)
                            }
                        }
                        AnalysisProgress {visible:camera.running && !workspace.magic.smartRunning}
                        Text {
                            visible:!!text;Layout.fillWidth:true;wrapMode:Text.Wrap;font.pixelSize:11;color:uiTheme.textDim
                            text:editor.analysis.cameraError||(camera.hasPath && !camera.path.covers?"Range changed. Reanalyze to stabilize this clip.":
                                camera.hasPath && !camera.path.adjustable?"Reanalyze once to unlock all controls.":"")
                        }
                        ColumnLayout {
                            enabled:!camera.locked && !(camera.running && !editor.analysis.adjusting) && !workspace.magic.smartRunning && (!camera.hasPath || (camera.path.adjustable && camera.path.enabled && camera.path.covers))
                            Layout.fillWidth:true
                            Choice {
                                label:"Mode";options:["Translation","Similarity","Perspective"]
                                current:options.indexOf(camera.opts.mode||"Similarity")
                                onPick:i=>camera.update("mode",options[i])
                            }
                            RowLayout {
                                Tool {text:"Camera Lock";checked:!!camera.opts.cameraLock;onClicked:camera.update("cameraLock",!checked)}
                                Tool {text:"Zoom";checked:camera.opts.autoZoom!==false;onClicked:camera.update("autoZoom",!checked)}
                            }
                            Tool {text:"Optimize path (L1)";enabled:!camera.opts.cameraLock;checked:camera.opts.optimizePath!==false;onClicked:camera.update("optimizePath",!checked)}
                            Parameter {label:"Cropping Ratio";enabled:camera.opts.autoZoom!==false;amount:camera.opts.croppingRatio??0.5;high:1;step:0.01;onChange:v=>camera.update("croppingRatio",v)}
                            Parameter {label:"Smooth";enabled:!camera.opts.cameraLock;amount:camera.opts.smooth??0.25;high:1;step:0.01;onChange:v=>camera.update("smooth",v)}
                            RowLayout {
                                visible:camera.hasPath && camera.total===1
                                Tool {
                                    text:camera.key.has?"◆ Remove strength key":"◇ Add strength key"
                                    enabled:camera.key.time!==undefined
                                    onClicked:camera.setKey(camera.key.has?undefined:camera.key.value)
                                }
                                Tool {text:"Clear";visible:!!camera.opts.keys?.length;onClicked:camera.update("keys",[])}
                            }
                            Parameter {
                                label:"Strength";high:1;step:0.01
                                enabled:!camera.opts.keys?.length || camera.key.time!==undefined
                                amount:camera.opts.keys?.length?(camera.key.value??1):(camera.opts.strength??1)
                                onChange:v=>camera.opts.keys?.length?camera.setKey(v):camera.update("strength",v)
                            }
                        }
                    }
                }
            }
            Typography {
                visible:!!panel.visual?.isTitle || panel.captions
                Layout.fillWidth:true;captions:panel.captions;titleClip:panel.visual;appRoot:panel.appRoot
            }
            TransformControls {
                visible:!!panel.visual && !panel.chosen.some(c=>c.isTitle);Layout.fillWidth:true
                appRoot:panel.appRoot;clips:panel.chosen.filter(c=>c.track>0)
            }
            Section {
                id:transitions;title:"Transitions";defaultExpanded:false;visible:!!panel.visual && (!!panel.next || !!panel.previous || !!panel.visual?.transition)
                TransitionRow {visible:transitions.expanded && (!!panel.previous || !!panel.visual?.transition);out:false}
                TransitionRow {visible:transitions.expanded && !!panel.next;out:true}
            }
            Section {title:panel.sound?"Video fade":"Fade";visible:!!panel.visual
                ValueRow {visible:parent.expanded;label:"Fade In";audio:false}
                ValueRow {visible:parent.expanded;label:"Fade Out";audio:false}
                Curves {visible:parent.expanded;audio:false}}
            Section {title:panel.visual?"Audio fade":"Fade";visible:!!panel.sound
                ValueRow {visible:parent.expanded;label:"Fade In";audio:true}
                ValueRow {visible:parent.expanded;label:"Fade Out";audio:true}
                Curves {visible:parent.expanded;audio:true}}
            EffectsPanel {id:effects;visual:panel.visual;sound:panel.sound;visible:!!panel.sound || (!!panel.visual && !panel.visual.isTitle)}
        }
    }
}
