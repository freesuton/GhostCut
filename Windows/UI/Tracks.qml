import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Mac.js" as Mac

Rectangle {
    id:timeline;objectName:"timeline"
    required property var appRoot
    color:uiTheme.panel
    property real scaleX:Mac.pps/editor.fps
    property real rowOverride:0
    readonly property int capHeight:editor.captionTrack.style?Mac.captionRow+1:0
    readonly property int laneHeight:rowOverride?Math.round(rowOverride)+1:Math.max(Mac.rowMin+1,Math.min(Mac.rowHeight+1,Math.floor((body.height+14-capHeight-2*Mac.zone-Mac.divider-6)/editor.tracks.length)))
    readonly property bool dialogOpen:markerBox.visible || rename.visible
    readonly property int selectedCount:new Set(editor.clips.filter(c=>c.selected).map(c=>c.linkId||c.id)).size
    property int contextLane:0
    property int contextFrame:-1
    property var contextMarker:null
    property int contextMarkerFrame:-1
    readonly property var markerColorNames:["Red","Yellow","Green","Blue","Purple","White"]
    readonly property var contextTrack:editor.tracks.find(t=>t.lane===contextLane)
    function openMarkerMenu(mark,frame) {
        if (editor.restricted) return
        contextMarker=mark
        contextMarkerFrame=Math.max(0,frame)
        if (mark) markerItemMenu.popup()
        else markerLaneMenu.popup()
    }
    function trackMenu(lane,frame) {
        if (editor.restricted) return
        contextLane=lane;contextFrame=frame
        if (contextTrack) laneMenu.popup()
    }
    function editName(lane) {
        if (editor.restricted) return
        contextLane=lane
        nameField.text=contextTrack?.name||""
        rename.open();nameField.forceActiveFocus();nameField.selectAll()
    }
    readonly property int ruler:Mac.markerRow+Mac.ruler
    readonly property int videos:editor.tracks.filter(t=>t.lane>0).length
    readonly property int audios:editor.tracks.length-videos
    readonly property real extent:Math.max(30*editor.fps,1.3*editor.duration+10*editor.fps)
    readonly property real minScale:Math.max(0.05/editor.fps,body.width/extent)
    readonly property real rowsAbove:capHeight+Mac.zone+videos*laneHeight+Mac.divider/2
    readonly property real rowsWorld:worldFor(laneHeight-1)
    function worldFor(row) {
        return Math.max(body.height*row/Mac.rowMin,2*Mac.zone+Mac.divider+2*Math.max(capHeight+videos*(row+1),audios*(row+1)))
    }
    readonly property int tolerance:appRoot.snap?Math.round(7/scaleX):0
    readonly property int gate:Math.ceil(Mac.insertionDistance/scaleX)
    readonly property real tick:([1,2,5,10,...[0.5,1,2,4,5,10,15,30,60,120,300,600,1800,3600].map(s=>s*editor.fps)].sort((a,b)=>a-b).find(f=>f*scaleX>=65)||3600*editor.fps)
    property var proposed:[]
    property int skimAt:-1
    readonly property var colors:Mac.markerColors
    property var contextClip:null
    readonly property var contextVideo:contextClip?.track>0?contextClip:editor.clips.find(c=>c.selected && c.track>0)
    readonly property var nextVideo:contextVideo?editor.clips.find(c=>c.track===contextVideo.track && c.start===contextVideo.start+contextVideo.length):null
    function yFor(track) {
        return capHeight+Mac.zone+laneHeight*(track>0?videos-track:videos-track-1)+(track<0?Mac.divider:0)
    }
    function lane(y) {
        const v=y-Mac.zone-capHeight
        if (v<videos*laneHeight) return Math.min(videos+1,videos-Math.floor(v/laneHeight))
        return -Math.min(audios+1,1+Math.max(0,Math.floor((v-videos*laneHeight-Mac.divider)/laneHeight)))
    }
    function fit() {
        scaleX=Math.min(2400/editor.fps,Math.max(minScale,(body.width-80)/Math.max(editor.fps,editor.duration)))
        body.contentX=0
    }
    function restoreView(v) {
        proposed=[];skimAt=-1;rowOverride=v.rows||0
        if (v.scale) {scaleX=Math.max(minScale,v.scale);body.contentX=v.left;body.contentY=v.top}
        else if(editor.duration) fit()
        else {scaleX=Mac.pps/editor.fps;body.contentX=0;body.contentY=0}
    }
    function rememberView() {return {scale:scaleX,rows:rowOverride,left:body.contentX,top:body.contentY}}
    function zoomBy(factor,leading) {
        const playhead=appRoot.frame*scaleX-body.contentX
        const visible=playhead>=0 && playhead<=body.width
        const pivot=visible?playhead:leading===undefined?body.width/2:leading?body.width:0
        const at=visible || leading===undefined?appRoot.frame:(body.contentX+pivot)/scaleX
        scaleX=Math.min(2400/editor.fps,Math.max(minScale,scaleX*factor))
        body.contentX=Math.min(body.contentWidth-body.width,Math.max(0,at*scaleX-pivot))
    }
    function zoomRows(fraction) {
        const center=body.contentY+body.height/2
        const local=center-Mac.zone-capHeight
        const video=Math.max(0,Math.min(videos,local/laneHeight))
        const audio=Math.max(0,Math.min(audios,(local-videos*laneHeight-Mac.divider)/laneHeight))
        let best=laneHeight-1,miss=Infinity
        for (let row=Mac.rowMin;row<=Mac.rowMax;++row) {
            const error=Math.abs(body.height/worldFor(row)-fraction)
            if (error<miss) {best=row;miss=error}
        }
        const shift=(video+audio)*(best+1-laneHeight)
        const y=body.contentY+shift
        rowOverride=best
        body.contentY=Math.max(-body.topMargin,Math.min(body.contentHeight+body.bottomMargin-body.height,y))
    }
    function locate(x) { forceActiveFocus();appRoot.seek(Math.round(x/scaleX),true) }
    function addMarker(openEditor,atFrame) {
        const f=atFrame===undefined?appRoot.frame:Math.max(0,atFrame)
        let mark=editor.markers.find(m=>m.frame===f)
        if (mark) { markerBox.edit(mark); return }
        editor.action("Marker",f)
        if (openEditor) {
            mark=editor.markers.find(m=>m.frame===f)
            if (mark) markerBox.edit(mark)
        }
    }
    function endSkim() {
        if (skimAt>=0 && !appRoot.playing) appRoot.scrub(appRoot.frame,false)
        skimAt=-1
    }
    Connections {
        target:timeline.appRoot
        function onSkimChanged(){ if(!timeline.appRoot.skim)timeline.endSkim() }
        function onPlayingChanged(){timeline.skimAt=-1}
        function onFrameChanged(){
            const x=timeline.appRoot.frame*timeline.scaleX
            if (timeline.appRoot.playing && (x>body.contentX+body.width || x<body.contentX))
                body.contentX=Math.max(0,x-body.width/4)
        }
    }
    RowLayout {
        id:bar;objectName:"timelineToolbar"
        anchors.left:parent.left;anchors.right:parent.right;anchors.margins:12
        height:Mac.toolbarHeight;spacing:8
        Rectangle {
            width:toolRow.implicitWidth+6;height:30;radius:9;color:uiTheme.bg
            Row {
                id:toolRow
                anchors.centerIn:parent;spacing:2
                Tool {objectName:"selectToolButton";width:30;height:24;iconName:"select";checked:!timeline.appRoot.blade && !timeline.appRoot.trackSelect;flatStyle:!checked;hint:"Select "+appRoot.keys("selectTool").join(" / ");onClicked:{timeline.appRoot.blade=false;timeline.appRoot.trackSelect=""}}
                Tool {objectName:"cutToolButton";width:30;height:24;iconName:"cut";checked:timeline.appRoot.blade;flatStyle:!checked;enabled:!editor.restricted;hint:"Cut "+appRoot.hint("cutTool");onClicked:timeline.appRoot.blade=true}
                Tool {objectName:"selectBackwardButton";width:30;height:24;iconName:"selectBackward";checked:timeline.appRoot.trackSelect==="backward";flatStyle:!checked;enabled:!editor.restricted;hint:"Select Backward "+appRoot.hint("selectBackwardTool")+" · Shift for single track";onClicked:timeline.appRoot.trackSelect="backward"}
                Tool {objectName:"selectForwardButton";width:30;height:24;iconName:"selectForward";checked:timeline.appRoot.trackSelect==="forward";flatStyle:!checked;enabled:!editor.restricted;hint:"Select Forward "+appRoot.hint("selectForwardTool")+" · Shift for single track";onClicked:timeline.appRoot.trackSelect="forward"}
            }
        }
        Tool {text:"Split";enabled:!editor.restricted;flatStyle:true;hint:"Split at Playhead "+appRoot.hint("split");onClicked:timeline.appRoot.command(text)}
        Tool {text:"Delete";flatStyle:true;enabled:editor.selected>0 && !editor.restricted;onClicked:timeline.appRoot.command(text)}
        Tool {objectName:"addMarkerButton";iconName:"flag";iconSize:12;text:"Marker";enabled:!editor.restricted;flatStyle:true;hint:"Add Marker "+appRoot.hint("addMarker");onClicked:timeline.addMarker(true)}
        Text {
            Layout.fillWidth:true;Layout.minimumWidth:0;horizontalAlignment:Text.AlignRight
            readonly property var jobs:workspace.agents.projects[workspace.active]?.tasks||[]
            text:Array.from(new Set(jobs.filter(j=>["running","waiting"].includes(j.state)).map(j=>j.agent))).join(", ")
            font.pixelSize:11;color:uiTheme.textDim;elide:Text.ElideRight
        }
        Repeater {
            model:Mac.modes
            Tool {
                required property int index
                required property string modelData
                property string setting:["strip","snap","sticky","skim","audioScrub"][index]
                objectName:"mode"+modelData
                text:modelData;flatStyle:true
                opacity:timeline.appRoot[setting]?1:hovered?0.65:0.25
                hint:{
                    const id=["","snapping","sticky","skimming","audioScrubbing"][index]
                    return index===0?"Filmstrip":Mac.keys[id].title+" "+timeline.appRoot.hint(id)
                }
                onClicked:timeline.appRoot[setting]=!timeline.appRoot[setting]
            }
        }
        Tool {iconName:"fit";flatStyle:true;hint:"Zoom to Fit "+appRoot.hint("zoomToFit");onClicked:timeline.fit()}
    }
    Item {
        anchors.top:bar.bottom;anchors.bottom:parent.bottom;anchors.left:parent.left;anchors.right:parent.right
        clip:true
        Rectangle {
            objectName:"trackHeaders";width:Mac.headerWidth;height:parent.height-14;clip:true;color:uiTheme.panel
            Item {
                y:timeline.ruler-body.contentY;width:parent.width
                Row {
                    visible:timeline.capHeight>0;height:timeline.capHeight;x:8;spacing:5
                    Tool {text:"Captions";flatStyle:true;onClicked:{editor.select(-1,false);timeline.appRoot.captionKey="track"}}
                    Tool {iconName:"eye";checked:!editor.captionTrack.hidden;hint:"Toggle captions";onClicked:editor.setCaptionStyle({hidden:!editor.captionTrack.hidden})}
                    Tool {text:"×";flatStyle:true;hint:"Remove caption track";onClicked:editor.removeCaptionTrack()}
                }
                Repeater {
                    model:[1,-1]
                    Tool {
                        required property int modelData
                        x:4;y:modelData>0?timeline.capHeight:timeline.yFor(-timeline.audios)+timeline.laneHeight
                        height:Mac.zone;text:modelData>0?"+  Video":"+  Audio";flatStyle:true
                        tint:uiTheme.textFaint;onClicked:editor.trackAction(modelData,"Add")
                    }
                }
                Repeater {
                    model:editor.tracks.length
                    Rectangle {
                        id:header;required property int index
                        property var t:editor.tracks[index]||{lane:1,gain:0,name:""}
                        width:Mac.headerWidth;height:timeline.laneHeight-1;y:timeline.yFor(t.lane)
                        color:uiTheme.panel
                        Row {
                            x:9;anchors.verticalCenter:parent.verticalCenter;anchors.verticalCenterOffset:trackName.visible?-8:0;spacing:3
                            Text {
                                width:25;height:20;verticalAlignment:Text.AlignVCenter
                                color:header.t.enabled && !header.t.locked?uiTheme.text:uiTheme.textFaint
                                font.pixelSize:12;font.weight:Font.Bold
                                text:(header.t.lane>0?"V":"A")+Math.abs(header.t.lane)
                            }
                            Tool {
                                width:20;height:20;iconSize:12;objectName:"mute"+header.t.lane
                                iconName:header.t.lane>0?"eye":"";text:header.t.lane<0?"M":""
                                tint:header.t.muted?uiTheme.accent:uiTheme.textDim
                                hint:header.t.lane>0?"Toggle video visibility":"Mute"
                                onClicked:editor.trackAction(header.t.lane,"Mute")
                            }
                            Tool {visible:header.t.lane<0;width:20;height:20;text:"S";hint:"Solo";tint:header.t.solo?"#f6b633":uiTheme.textDim;onClicked:editor.trackAction(header.t.lane,"Solo")}
                            Tool {width:20;height:20;iconSize:12;iconName:"lock";hint:"Lock track";tint:header.t.locked?uiTheme.accent:uiTheme.textDim;onClicked:editor.trackAction(header.t.lane,"Lock")}
                            TextField {
                                visible:header.t.lane<0;width:46;height:20;leftPadding:1;rightPadding:1;topPadding:0;bottomPadding:0
                                font.pixelSize:11;color:uiTheme.textDim;selectByMouse:true
                                text:header.t.gain.toFixed(1);horizontalAlignment:Text.AlignHCenter
                                background:Rectangle {color:uiTheme.field;radius:5}
                                onAccepted:timeline.forceActiveFocus()
                                onEditingFinished:{
                                    if(isFinite(Number(text)))editor.trackAction(header.t.lane,"Gain",Number(text))
                                    text=Qt.binding(()=>header.t.gain.toFixed(1))
                                }
                            }
                        }
                        Text {
                            id:trackName;x:9;anchors.bottom:parent.bottom;anchors.bottomMargin:4
                            visible:!!text && header.height>=43;width:parent.width-16;elide:Text.ElideRight
                            text:header.t.name||"";font.pixelSize:11;color:uiTheme.textDim
                        }
                        MouseArea {
                            anchors.fill:parent;acceptedButtons:Qt.RightButton
                            onClicked:timeline.trackMenu(header.t.lane,-1)
                        }
                        MouseArea {
                            objectName:"trackName"+header.t.lane
                            x:0;y:0;width:34;height:parent.height;hoverEnabled:true
                            ToolTip.visible:containsMouse && !!header.t.name;ToolTip.text:header.t.name||""
                            onDoubleClicked:timeline.editName(header.t.lane)
                        }
                        Rectangle {anchors.bottom:parent.bottom;width:parent.width;height:1;color:"#232323"}
                    }
                }
            }
            Rectangle {width:parent.width;height:timeline.ruler;color:uiTheme.panel}
            Rectangle {x:parent.width-1;height:parent.height;width:1;color:"#242424"}
        }
        Item {
            anchors.left:parent.left;anchors.leftMargin:Mac.headerWidth;anchors.right:parent.right
            anchors.rightMargin:14;height:timeline.ruler;clip:true
            Rectangle {anchors.fill:parent;color:uiTheme.panel}
            Rectangle {y:Mac.markerRow-1;width:parent.width;height:1;color:"#222"}
            Repeater {
                model:Math.ceil(body.width/(timeline.tick*timeline.scaleX))+2
                Item {
                    required property int index
                    property int at:(Math.floor(body.contentX/(timeline.tick*timeline.scaleX))+index)*timeline.tick
                    x:at*timeline.scaleX-body.contentX;y:Mac.markerRow
                    Text {
                        x:5;y:5;text:timeline.tick<editor.fps?timeline.appRoot.tc(parent.at).slice(3):Math.floor(parent.at/editor.fps/60)+":"+String(Math.floor(parent.at/editor.fps)%60).padStart(2,"0")
                        color:uiTheme.textFaint;font.pixelSize:10
                    }
                    Repeater {
                        model:4
                        Rectangle {
                            required property int index
                            x:index*timeline.tick*timeline.scaleX/4
                            y:index?22:18;height:index?4:8;width:1;color:index?"#363636":"#575757"
                        }
                    }
                }
            }
            MouseArea {
                objectName:"markerLane"
                anchors.left:parent.left;anchors.right:parent.right;y:0;height:Mac.markerRow
                acceptedButtons:Qt.LeftButton|Qt.RightButton
                onClicked:e=>{
                    if (e.button===Qt.RightButton)
                        timeline.openMarkerMenu(null,Math.round((e.x+body.contentX)/timeline.scaleX))
                }
                onDoubleClicked:e=>{
                    if (e.button===Qt.LeftButton && !editor.restricted)
                        timeline.addMarker(true,Math.round((e.x+body.contentX)/timeline.scaleX))
                }
            }
            Repeater {
                model:editor.markers
                Item {
                    id:flag;required property var modelData;required property int index
                    x:modelData.frame*timeline.scaleX-body.contentX;height:Mac.markerRow;clip:true
                    width:Math.max(8,Math.min(title.implicitWidth+18,((editor.markers[index+1]?.frame||Infinity)-modelData.frame)*timeline.scaleX))
                    Rectangle {x:0;y:4;height:15;width:1;color:timeline.colors[flag.modelData.color]}
                    Rectangle {x:0;y:4;height:8;width:8;color:timeline.colors[flag.modelData.color]}
                    Text {id:title;x:11;y:4;color:uiTheme.text;font.pixelSize:10;font.weight:Font.Bold;text:flag.modelData.name}
                    MouseArea {
                        anchors.fill:parent;acceptedButtons:Qt.LeftButton|Qt.RightButton;cursorShape:Qt.PointingHandCursor
                        onClicked:e=>{
                            if (e.button===Qt.RightButton) timeline.openMarkerMenu(flag.modelData,flag.modelData.frame)
                            else timeline.appRoot.seek(flag.modelData.frame,true)
                        }
                        onDoubleClicked:e=>{if(e.button===Qt.LeftButton) markerBox.edit(flag.modelData)}
                    }
                }
            }
            Rectangle {
                visible:editor.rangeIn>=0 || editor.rangeOut>=0
                x:Math.max(0,editor.rangeIn)*timeline.scaleX-body.contentX;y:Mac.markerRow
                width:Math.max(0,((editor.rangeOut<0?editor.duration:editor.rangeOut)-Math.max(0,editor.rangeIn))*timeline.scaleX)
                height:Mac.ruler;color:"#26ffffff"
            }
            Rectangle {
                width:11;height:12;radius:3;color:uiTheme.accent;y:timeline.ruler-20
                x:timeline.appRoot.frame*timeline.scaleX-body.contentX-5
                Rectangle {x:2;y:6;width:7;height:7;rotation:45;color:parent.color}
                Rectangle {x:5;y:12;width:1;height:8;color:parent.color}
            }
            MouseArea {
                anchors.fill:parent;anchors.topMargin:Mac.markerRow
                acceptedButtons:Qt.LeftButton|Qt.RightButton
                onPressed:e=>{
                    if (e.button===Qt.RightButton)
                        timeline.openMarkerMenu(null,Math.round((e.x+body.contentX)/timeline.scaleX))
                    else timeline.locate(e.x+body.contentX)
                }
                onPositionChanged:e=>{if(pressed && (e.buttons&Qt.LeftButton)) timeline.locate(e.x+body.contentX)}
            }
            Repeater {
                model:2
                Item {
                    id:point;required property int index
                    property int at:index===0?editor.rangeIn:editor.rangeOut
                    property int draft:-1
                    visible:at>=0;x:(draft>=0?draft:at)*timeline.scaleX-body.contentX;y:Mac.markerRow
                    Rectangle {width:2;height:Mac.ruler;color:uiTheme.textDim}
                    Rectangle {width:7;height:2;x:point.index?-5:0;color:uiTheme.textDim}
                    MouseArea {
                        x:-4;width:10;height:Mac.ruler;cursorShape:Qt.SizeHorCursor
                        enabled:!editor.restricted
                        onPositionChanged:e=>{if(pressed) point.draft=Math.max(0,Math.min(editor.duration,Math.round(mapToItem(body.contentItem,e.x,e.y).x/timeline.scaleX)))}
                        onReleased:{if(point.draft>=0)editor.range(point.draft,point.index===0);point.draft=-1}
                        onCanceled:point.draft=-1
                    }
                }
            }
        }
        Flickable {
            id:body;objectName:"trackBody"
            anchors.fill:parent;anchors.leftMargin:Mac.headerWidth;anchors.topMargin:timeline.ruler
            contentWidth:Math.max(width,timeline.extent*timeline.scaleX)
            contentHeight:timeline.capHeight+2*Mac.zone+editor.tracks.length*timeline.laneHeight+Mac.divider
            topMargin:timeline.rowsWorld/2-timeline.rowsAbove
            bottomMargin:timeline.rowsWorld/2+timeline.rowsAbove-contentHeight
            clip:true;boundsBehavior:Flickable.StopAtBounds
            onHeightChanged:contentY=Math.max(0,(contentHeight-height)/2)
            anchors.bottomMargin:14;anchors.rightMargin:14
            PinchHandler {
                target:null;property real previous:1
                onActiveChanged:previous=1
                onActiveScaleChanged:{if(active){timeline.zoomBy(activeScale/previous);previous=activeScale}}
            }
            WheelHandler {
                target:null;acceptedModifiers:Qt.ControlModifier;acceptedDevices:PointerDevice.Mouse|PointerDevice.TouchPad
                onWheel:e=>{timeline.zoomBy(Math.pow(1.2,e.angleDelta.y/120));e.accepted=true}
            }
            Rectangle {width:body.contentWidth;height:body.contentHeight;color:uiTheme.bg}
            Repeater {
                model:editor.tracks.length
                Rectangle {
                    required property int index
                    width:body.contentWidth;height:timeline.laneHeight-1
                    y:timeline.yFor(editor.tracks[index].lane)
                    color:index%2?uiTheme.lane:uiTheme.laneAlt
                }
            }
            MouseArea {
                width:body.contentWidth;height:body.contentHeight
                acceptedButtons:Qt.LeftButton|Qt.RightButton
                cursorShape:timeline.appRoot.trackSelect?Qt.PointingHandCursor:Qt.ArrowCursor
                onPressed:e=>{
                    if (e.button===Qt.RightButton) {timeline.trackMenu(timeline.lane(e.y),Math.floor(e.x/timeline.scaleX));return}
                    timeline.forceActiveFocus();timeline.appRoot.captionKey=""
                    if (timeline.appRoot.trackSelect) {
                        const forward=timeline.appRoot.trackSelect==="forward"
                        const onlyLane=(e.modifiers & Qt.ShiftModifier)?timeline.lane(e.y):0
                        editor.selectDirection(Math.max(0,Math.round(e.x/timeline.scaleX)),forward,onlyLane)
                        return
                    }
                    editor.select(-1,false);timeline.appRoot.seek(timeline.appRoot.frame)
                }
            }
            HoverHandler {
                id:cursor
                onPointChanged:{
                    if(!hovered || !timeline.appRoot.skim || timeline.appRoot.playing || timeline.proposed.length || point.pressedButtons) return
                    timeline.skimAt=Math.min(editor.duration,Math.max(0,Math.floor(point.position.x/timeline.scaleX)))
                    timeline.appRoot.scrub(timeline.skimAt,true)
                }
                onHoveredChanged:if(!hovered)timeline.endSkim()
            }
            Repeater {
                model:editor.captions
                Rectangle {
                    id:captionBlock;required property var modelData
                    x:modelData.start*timeline.scaleX;y:2;height:Mac.captionRow-4
                    width:Math.max(2,(modelData.end-modelData.start)*timeline.scaleX-1)
                    color:uiTheme.control;radius:5;opacity:editor.captionTrack.hidden?.4:1
                    border.color:timeline.appRoot.captionKey===modelData.key?uiTheme.text:uiTheme.outline
                    Text {
                        anchors.fill:parent;anchors.margins:5;text:captionBlock.modelData.text;textFormat:Text.PlainText
                        elide:Text.ElideRight;color:uiTheme.text;font.pixelSize:11
                    }
                    MouseArea {anchors.fill:parent;onClicked:timeline.appRoot.selectCaption(captionBlock.modelData)}
                }
            }
            Repeater {
                model:editor.clips.length
                Rectangle {
                    id:clipTile;objectName:"clip"+index
                    required property int index
                    property var dataClip:editor.clips[index]
                    property var geom:timeline.proposed[index]||dataClip
                    property var asset:editor.assets[dataClip.asset]
                    property var track:editor.tracks.find(t=>t.lane===dataClip.track)
                    x:geom.start*timeline.scaleX;y:timeline.yFor(geom.track)+2
                    width:Math.max(2,geom.length*timeline.scaleX-1);height:timeline.laneHeight-5
                    radius:6;clip:true;color:asset.missing?uiTheme.offline:geom.track>0?uiTheme.video:uiTheme.audio
                    opacity:track && track.enabled && !track.locked?1:0.45
                    Image {
                        visible:clipTile.geom.track<0;source:visible?clipTile.asset.waveform:""
                        readonly property real span:Math.max(1,clipTile.geom.sourceEnd-clipTile.geom.inPoint)
                        x:-clipTile.geom.inPoint*clipTile.width/span;width:clipTile.asset.frames*clipTile.width/span
                        mirror:!!clipTile.dataClip.reversed
                        height:parent.height-10;y:10;fillMode:Image.Stretch
                    }
                    readonly property bool sepActive:clipTile.geom.track<0 && (editor.analysis.activeAudioIds||[]).includes(clipTile.dataClip.id)
                    readonly property bool sepQueued:clipTile.geom.track<0 && (editor.analysis.queuedAudioIds||[]).includes(clipTile.dataClip.id)
                    readonly property bool sepFailed:clipTile.geom.track<0 && (editor.analysis.failedAudioIds||[]).includes(clipTile.dataClip.id)
                    readonly property string sepTag:{
                        if (clipTile.geom.track>=0 || !clipTile.dataClip.separation) return ""
                        const zh=!!editor.analysis.zh
                        const mode=clipTile.dataClip.separation==="voice"?(zh?"人声":"Voice"):(zh?"背景音":"Background")
                        if (clipTile.sepActive) return "   "+mode+" "+Math.round(editor.analysis.progress||0)+"%"
                        if (clipTile.sepQueued) return "   "+mode+(zh?" 等待中":" · Queued")
                        if (clipTile.sepFailed) return zh?"   分离失败":"   Separation Failed"
                        return "   "+mode
                    }
                    Rectangle {
                        objectName:"clipSepSweep"
                        visible:clipTile.sepActive;x:0;y:0;height:parent.height
                        width:parent.width*Math.max(0,Math.min(1,(editor.analysis.progress||0)/100))
                        color:"#24ffffff"
                    }
                    Rectangle {
                        objectName:"clipSepBar"
                        visible:clipTile.sepActive || clipTile.sepQueued || clipTile.sepFailed
                        anchors.left:parent.left;anchors.right:parent.right;anchors.bottom:parent.bottom;height:3
                        color:"#66000000"
                        Rectangle {
                            height:parent.height
                            width:clipTile.sepFailed?parent.width:clipTile.sepQueued?Math.max(6,parent.width*0.2):Math.max(2,parent.width*Math.max(0,Math.min(1,(editor.analysis.progress||0)/100)))
                            color:clipTile.sepFailed?"#e5735c":uiTheme.accent
                        }
                    }
                    Item {
                        id:strip;anchors.fill:parent;visible:clipTile.geom.track>0 && !clipTile.dataClip.isTitle && !clipTile.dataClip.solid && timeline.appRoot.strip
                        property int tile:Math.max(1,Math.ceil(height*16/9))
                        property int first:Math.max(0,Math.floor((body.contentX-clipTile.x)/tile))
                        Repeater {
                            model:strip.visible?Math.max(0,Math.min(Math.ceil(strip.width/strip.tile)-strip.first,Math.ceil(body.width/strip.tile)+2)):0
                            Item {
                                required property int index
                                width:strip.tile;height:strip.height;x:(strip.first+index)*width;clip:true
                                readonly property int sample:{
                                    let c=clipTile.dataClip
                                    let f=clipTile.geom.inPoint+x/Math.max(1,strip.width)*(clipTile.geom.sourceEnd-clipTile.geom.inPoint)
                                    if(c.reversed)f=clipTile.asset.frames-1-f
                                    return Math.max(0,Math.min(15,Math.floor(f*16/Math.max(1,clipTile.asset.frames))))
                                }
                                Image {
                                    readonly property bool tiled:!!clipTile.asset.strip.toString()
                                    source:tiled?clipTile.asset.strip:clipTile.asset.thumbnail
                                    x:tiled?-parent.sample*parent.width:0;width:parent.width*(tiled?16:1);height:parent.height
                                }
                            }
                        }
                    }
                    Rectangle {visible:!!clipTile.dataClip.transition;width:Math.min(parent.width,clipTile.dataClip.transitionSeconds*editor.fps*timeline.scaleX);height:parent.height;color:"#44ffffff";border.color:uiTheme.textDim}
                    Rectangle {width:parent.width;height:17;color:"#70000000"}
                    Text {
                        x:8;y:2;width:parent.width-12;color:"white";elide:Text.ElideRight
                        font.pixelSize:11;font.weight:Font.DemiBold
                        textFormat:Text.PlainText;text:clipTile.dataClip.isTitle?clipTile.dataClip.title.string.replace(/\n/g," "):clipTile.asset.name+(clipTile.dataClip.freeze?"   Freeze":(clipTile.dataClip.reversed?"   ◀":"")+(clipTile.dataClip.ramp.length?"   Ramp":clipTile.dataClip.speed!==1?"   "+Math.round(clipTile.dataClip.speed*100)+"%":""))+(clipTile.dataClip.effects.grade?.look?"   "+clipTile.dataClip.effects.grade.look:"")+(clipTile.dataClip.gain?"   "+clipTile.dataClip.gain.toFixed(1)+" dB":"")+clipTile.sepTag
                    }
                    Rectangle {
                        anchors.fill:parent;color:"transparent";radius:6
                        border.color:clipTile.dataClip.selected?"white":uiTheme.clipStroke;border.width:clipTile.dataClip.selected?1.6:1
                    }
                    MouseArea {
                        id:handle;anchors.fill:parent;preventStealing:true;hoverEnabled:true
                        enabled:!clipTile.track?.locked;acceptedButtons:Qt.LeftButton|Qt.RightButton
                        property int edge:0
                        property point origin
                        property bool moving:false
                        property bool dragged:false
                        function side(x) {const margin=Math.min(7,width/4);return x<margin?-1:x>width-margin?1:0}
                        cursorShape:timeline.appRoot.blade?Qt.CrossCursor:timeline.appRoot.trackSelect?Qt.PointingHandCursor:side(mouseX)===0?Qt.ArrowCursor:Qt.SizeHorCursor
                        onPressed:e=>{
                            timeline.forceActiveFocus()
                            timeline.endSkim()
                            if (e.button===Qt.LeftButton && timeline.appRoot.blade) {
                                editor.cut(clipTile.dataClip.id,Math.round((clipTile.x+e.x)/timeline.scaleX))
                                return
                            }
                            if (e.button===Qt.LeftButton && timeline.appRoot.trackSelect) {
                                const forward=timeline.appRoot.trackSelect==="forward"
                                const pivot=forward?clipTile.dataClip.start:(clipTile.dataClip.start+clipTile.dataClip.length)
                                const onlyLane=(e.modifiers & Qt.ShiftModifier)?clipTile.dataClip.track:0
                                editor.selectDirection(pivot,forward,onlyLane)
                                timeline.appRoot.seek(timeline.appRoot.frame)
                                origin=mapToItem(body.contentItem,e.x,e.y)
                                edge=0;dragged=false;moving=true
                                return
                            }
                            const multi=!!(e.modifiers & (Qt.ControlModifier|Qt.ShiftModifier))
                            if (!clipTile.dataClip.selected || multi) editor.select(clipTile.dataClip.id,multi)
                            if (e.button===Qt.RightButton) {timeline.contextClip=clipTile.dataClip;menu.popup();return}
                            if (!clipTile.dataClip.selected || multi) return
                            timeline.appRoot.seek(timeline.appRoot.frame)
                            origin=mapToItem(body.contentItem,e.x,e.y)
                            edge=side(e.x);dragged=false;moving=true
                        }
                        function update(e,release) {
                            if (!moving) return
                            const point=mapToItem(body.contentItem,e.x,e.y)
                            if (!dragged && Math.abs(point.x-origin.x)<2 && Math.abs(point.y-origin.y)<2) return
                            dragged=true
                            const lane=timeline.lane(point.y)
                            const delta=lane*clipTile.dataClip.track>0?Math.abs(lane)-Math.abs(clipTile.dataClip.track):0
                            timeline.proposed=editor.drag(clipTile.dataClip.id,edge,Math.round((point.x-origin.x)/timeline.scaleX),
                                delta,timeline.tolerance,release,timeline.gate,timeline.appRoot.sticky,timeline.appRoot.frame)
                            if (edge!==0 && !clipTile.dataClip.isTitle && !clipTile.dataClip.solid && clipTile.asset.video) {
                                if(!release && timeline.proposed.length) {
                                    const at=edge>0?clipTile.geom.lastFrame:clipTile.geom.inPoint
                                    const f=clipTile.dataClip.reversed?clipTile.asset.frames-1-Math.floor(at):Math.floor(at)
                                    timeline.appRoot.hoverTime=Math.max(0,Math.min(clipTile.asset.frames-1,f))
                                    timeline.appRoot.hoverIndex=clipTile.dataClip.asset
                                } else timeline.appRoot.hoverIndex=-1
                            }
                        }
                        onPositionChanged:e=>update(e,false)
                        onReleased:e=>{update(e,true);moving=false}
                        onCanceled:{moving=false;timeline.proposed=[];timeline.appRoot.hoverIndex=-1}
                    }
                }
            }
            Repeater {
                model:timeline.proposed.slice(editor.clips.length)
                Rectangle {
                    required property var modelData
                    x:modelData.start*timeline.scaleX;y:timeline.yFor(modelData.track)+2
                    width:modelData.length*timeline.scaleX;height:timeline.laneHeight-5;radius:6
                    border.color:"white";color:"#56ffffff"
                }
            }
            Repeater {
                model:editor.markers
                Rectangle {
                    required property var modelData
                    x:modelData.frame*timeline.scaleX;height:body.contentHeight;width:1
                    color:timeline.colors[modelData.color];opacity:0.45
                }
            }
            Repeater {
                model:workspace.agents.cursors
                delegate:Item {
                    required property var modelData
                    required property int index
                    objectName:"agentCursor"+index
                    x:modelData.frame*timeline.scaleX
                    y:timeline.yFor(modelData.track)+timeline.laneHeight/2
                    z:20
                    Behavior on x {NumberAnimation {duration:140}}
                    Behavior on y {NumberAnimation {duration:140}}
                    Canvas {
                        width:17;height:22
                        property color ink:modelData.color
                        onInkChanged:requestPaint()
                        onPaint:{
                            const ctx=getContext("2d")
                            ctx.reset()
                            ctx.fillStyle=ink
                            ctx.strokeStyle="white"
                            ctx.lineWidth=1.2
                            ctx.beginPath()
                            ctx.moveTo(1,2);ctx.lineTo(15,14);ctx.lineTo(9,14)
                            ctx.lineTo(12,20);ctx.lineTo(9,21);ctx.lineTo(6,15)
                            ctx.lineTo(1,19);ctx.closePath();ctx.fill();ctx.stroke()
                        }
                    }
                    Rectangle {
                        x:parent.x-body.contentX+width+20>body.width?-width-2:14
                        y:parent.y-body.contentY+34+index*19>body.height?-18-index*19:14+index*19
                        radius:4;height:17;width:agentName.implicitWidth+12
                        color:modelData.color
                        Text {
                            id:agentName;anchors.centerIn:parent;text:modelData.name
                            font.pixelSize:11;font.bold:true;color:"#101010"
                        }
                    }
                }
            }
            Rectangle {visible:timeline.skimAt>=0;x:timeline.skimAt*timeline.scaleX;width:1;height:body.contentHeight;color:uiTheme.textDim}
            Rectangle {x:timeline.appRoot.frame*timeline.scaleX;width:1;height:body.contentHeight;color:uiTheme.accent}
            DropArea {
                width:body.contentWidth;height:body.contentHeight;keys:["asset"]
                function apply(drop,release) {
                    const idx=drop.source.mediaIndex
                    const lane=timeline.lane(drop.y)
                    const frame=Math.max(0,Math.round(drop.x/timeline.scaleX))
                    if (editor.assets[idx].video!==(lane>0)) {timeline.proposed=[];return}
                    if (release) {
                        timeline.proposed=[]
                        timeline.appRoot.place(idx,frame,Math.abs(lane),timeline.tolerance,timeline.gate)
                        drop.acceptProposedAction()
                    } else timeline.proposed=editor.dropPreview(idx,frame,Math.abs(lane),timeline.tolerance,timeline.gate)
                }
                onPositionChanged:drag=>apply(drag,false)
                onExited:timeline.proposed=[]
                onDropped:drop=>apply(drop,true)
            }
        }
        ZoomBar {
            objectName:"timeZoom"
            anchors.left:parent.left;anchors.leftMargin:Mac.headerWidth;anchors.right:body.right;anchors.bottom:parent.bottom;height:14
            anchorFraction:(timeline.appRoot.frame*timeline.scaleX-body.contentX)/Math.max(1,body.width)
            fraction:body.width/Math.max(1,body.contentWidth)
            position:body.contentX/Math.max(1,body.contentWidth-body.width)
            onScroll:value=>body.contentX=value*(body.contentWidth-body.width)
            onResize:(value,leading)=>timeline.zoomBy(fraction/value,leading)
        }
        ZoomBar {
            objectName:"rowZoom";vertical:true
            anchors.top:body.top;anchors.right:parent.right;anchors.bottom:body.bottom;width:14
            fraction:body.height/Math.max(1,timeline.rowsWorld)
            position:(body.contentY+body.topMargin)/Math.max(1,timeline.rowsWorld-body.height)
            onScroll:value=>body.contentY=value*(timeline.rowsWorld-body.height)-body.topMargin
            onResize:(value,leading)=>timeline.zoomRows(value)
        }
    }
    Dialog {
        id:rename;objectName:"renameTrack";title:"Name Track";width:300;modal:true;anchors.centerIn:Overlay.overlay
        contentItem:TextField {id:nameField;selectByMouse:true;onAccepted:rename.accept()}
        standardButtons:Dialog.Ok|Dialog.Cancel
        onAccepted:editor.renameTrack(timeline.contextLane,nameField.text)
    }
    Menu {
        id:laneMenu
        MenuItem {
            text:timeline.contextTrack?.name?"Rename Track…":"Name Track…"
            visible:timeline.contextFrame<0;height:visible?implicitHeight:0
            onTriggered:timeline.editName(timeline.contextLane)
        }
        MenuItem {
            text:"Clear Name";visible:timeline.contextFrame<0 && !!timeline.contextTrack?.name;height:visible?implicitHeight:0
            onTriggered:editor.renameTrack(timeline.contextLane,"")
        }
        MenuItem {
            text:"Delete Gap";visible:timeline.contextFrame>=0;height:visible?implicitHeight:0
            enabled:visible && editor.hasGap(timeline.contextLane,timeline.contextFrame)
            onTriggered:editor.closeGaps(timeline.contextLane,timeline.contextFrame,false)
        }
        MenuItem {
            text:"Close All Gaps on Track";visible:timeline.contextFrame>=0;height:visible?implicitHeight:0
            enabled:!timeline.contextTrack?.locked
            onTriggered:editor.closeGaps(timeline.contextLane,timeline.contextFrame,true)
        }
        MenuSeparator {}
        MenuItem {text:"Add Video Track";onTriggered:editor.trackAction(1,"Add")}
        MenuItem {text:"Add Audio Track";onTriggered:editor.trackAction(-1,"Add")}
        MenuItem {
            text:"Delete Track";enabled:!timeline.contextTrack?.locked && (timeline.contextLane>0?timeline.videos:timeline.audios)>1
            onTriggered:editor.trackAction(timeline.contextLane,"Delete")
        }
    }
    Menu {
        id:menu;objectName:"clipContextMenu"
        property bool sepShown:false
        onAboutToShow:{
            const showSep=!!timeline.contextClip && timeline.contextClip.track<0 && editor.analysis.sound
            const entry=menu.itemAt(4)
            if (entry) {
                entry.visible=showSep
                entry.height=showSep?entry.implicitHeight:0
            }
            sepShown=showSep
        }
        MenuItem {text:"Split at Playhead";enabled:!!timeline.contextClip && timeline.appRoot.frame>timeline.contextClip.start && timeline.appRoot.frame<timeline.contextClip.start+timeline.contextClip.length;onTriggered:timeline.appRoot.command("Split")}
        MenuItem {text:"Group Clips";enabled:editor.canGroup;onTriggered:timeline.appRoot.command("Group")}
        MenuItem {text:"Ungroup Clips";enabled:editor.clips.some(c=>c.selected && c.grouped);onTriggered:timeline.appRoot.command("Ungroup")}
        MenuItem {text:"Edit Clip Within Group";visible:!!timeline.contextClip?.grouped;height:visible?implicitHeight:0;onTriggered:editor.pickWithin(timeline.contextClip.id)}
        Menu {
            id:sepMenu;objectName:"separateMenu"
            title:editor.analysis.title
            enabled:editor.analysis.sound && !editor.analysis.locked
            readonly property bool isWorking:!!timeline.contextClip && ((editor.analysis.activeAudioIds||[]).includes(timeline.contextClip.id) || (editor.analysis.queuedAudioIds||[]).includes(timeline.contextClip.id))
            readonly property bool hasFailed:!!timeline.contextClip && (editor.analysis.failedAudioIds||[]).includes(timeline.contextClip.id)
            MenuItem {objectName:"separate_original";text:editor.analysis.original;checkable:true;checked:editor.analysis.mode==="";onTriggered:editor.separate("")}
            MenuItem {objectName:"separate_voice";text:editor.analysis.voice;checkable:true;checked:editor.analysis.mode==="voice";onTriggered:editor.separate("voice")}
            MenuItem {objectName:"separate_background";text:editor.analysis.background;checkable:true;checked:editor.analysis.mode==="background";onTriggered:editor.separate("background")}
            MenuSeparator {visible:sepMenu.isWorking || sepMenu.hasFailed;height:visible?implicitHeight:0}
            MenuItem {
                visible:sepMenu.isWorking;height:visible?implicitHeight:0
                text:editor.analysis.zh?"取消分离":"Cancel Separation"
                onTriggered:editor.cancelAnalysis()
            }
            MenuItem {
                visible:sepMenu.hasFailed;height:visible?implicitHeight:0
                text:editor.analysis.zh?"重试":"Retry"
                onTriggered:editor.retryAnalysis()
            }
        }
        MenuItem {text:"Detach Audio";enabled:editor.clips.some(c=>c.selected && c.linked);onTriggered:timeline.appRoot.command("Detach audio")}
        MenuItem {
            text:"Freeze Frame at Playhead"
            enabled:!!timeline.contextVideo?.timed && timeline.appRoot.frame>=timeline.contextVideo.start && timeline.appRoot.frame<timeline.contextVideo.start+timeline.contextVideo.length
            onTriggered:editor.freezeFrame(timeline.appRoot.frame)
        }
        MenuItem {text:"Reverse";enabled:!!timeline.contextClip?.timed;checkable:true;checked:!!timeline.contextClip?.reversed;onTriggered:editor.timing(1,true,false,[])}
        Menu {
            title:"Speed";enabled:!!timeline.contextClip?.timed
            Repeater {
                model:[25,50,75,100,125,150,200,400,800]
                MenuItem {required property int modelData;text:modelData+"%";onTriggered:editor.timing(modelData/100,false,timeline.appRoot.sticky,[])}
            }
        }
        Menu {
            title:"Transition Out";enabled:!!timeline.nextVideo
            Repeater {
                model:["None","Cross Dissolve","Dip to Black","Wipe"]
                MenuItem {
                    required property int index;required property string modelData;text:modelData
                    onTriggered:editor.transition(timeline.contextVideo.id,true,["","dissolve","dipToBlack","wipe"][index],.5)
                }
            }
        }
        MenuItem {text:timeline.appRoot.captionLabel;enabled:editor.transcribing||editor.canCaption;onTriggered:timeline.appRoot.captionAction()}
        MenuItem {text:"Reveal in Media";enabled:!timeline.contextClip?.isTitle && !timeline.contextClip?.solid;onTriggered:timeline.appRoot.reveal(timeline.contextClip.asset)}
        MenuSeparator {}
        MenuItem {
            text:"Remove Fades";visible:editor.clips.some(c=>c.selected && (c.fadeIn || c.fadeOut));height:visible?implicitHeight:0
            onTriggered:editor.properties("removeFades")
        }
        MenuItem {text:"Copy Grade";enabled:editor.effectOptions.copyGrade;onTriggered:editor.properties("copyGrade")}
        MenuItem {text:"Paste Grade";enabled:editor.effectOptions.pasteGrade;onTriggered:editor.properties("pasteGrade")}
        MenuItem {text:"Copy Properties";enabled:timeline.selectedCount===1;onTriggered:editor.properties("copy")}
        MenuItem {
            text:timeline.selectedCount>1?"Paste Properties to "+timeline.selectedCount+" Clips":"Paste Properties"
            enabled:editor.copiedProperties;onTriggered:editor.properties("paste")
        }
        MenuSeparator {}
        MenuItem {
            property var sourceClip:editor.assets[timeline.contextClip?.asset]
            text:"Match Sequence to Clip"
            visible:!!sourceClip?.video && !sourceClip.image && sourceClip.width>0;height:visible?implicitHeight:0
            enabled:visible && (sourceClip.width!==editor.frameWidth || sourceClip.height!==editor.frameHeight || sourceClip.rate!==editor.fps)
            onTriggered:editor.match(timeline.contextClip.asset)
        }
        MenuItem {text:"Delete";onTriggered:timeline.appRoot.command("Delete")}
        MenuItem {text:"Ripple Delete";onTriggered:timeline.appRoot.command("Ripple delete")}
    }
    Menu {
        id:markerItemMenu;objectName:"markerItemMenu"
        MenuItem {
            text:"Edit Marker…"
            onTriggered:if(timeline.contextMarker) markerBox.edit(timeline.contextMarker)
        }
        Menu {
            title:"Color"
            Repeater {
                model:timeline.markerColorNames
                MenuItem {
                    required property int index;required property string modelData
                    text:modelData;checkable:true;checked:!!timeline.contextMarker && timeline.contextMarker.color===index
                    onTriggered:if(timeline.contextMarker) editor.updateMarker(timeline.contextMarker.frame,timeline.contextMarker.frame,timeline.contextMarker.name,index)
                }
            }
        }
        MenuItem {
            text:"Delete Marker"
            onTriggered:if(timeline.contextMarker) editor.updateMarker(timeline.contextMarker.frame,-1,"",0)
        }
        MenuSeparator {}
        MenuItem {
            text:"Clear All Markers"
            onTriggered:editor.clearMarkers()
        }
    }
    Menu {
        id:markerLaneMenu;objectName:"markerLaneMenu"
        MenuItem {
            text:"Add Marker Here"
            onTriggered:timeline.addMarker(true,timeline.contextMarkerFrame)
        }
        MenuItem {
            text:"Add Marker at Playhead"
            visible:timeline.contextMarkerFrame!==timeline.appRoot.frame;height:visible?implicitHeight:0
            onTriggered:timeline.addMarker(true)
        }
        MenuSeparator {visible:editor.markers.length>0;height:visible?implicitHeight:0}
        MenuItem {
            text:"Clear All Markers";visible:editor.markers.length>0;height:visible?implicitHeight:0
            onTriggered:editor.clearMarkers()
        }
    }
    Dialog {
        id:markerBox;objectName:"markerBox";title:"Marker";modal:true;anchors.centerIn:Overlay.overlay;width:310
        property int at
        property int shade
        function edit(mark){at=mark.frame;shade=mark.color;label.text=mark.name;open();label.forceActiveFocus();label.selectAll()}
        Column {
            spacing:10
            TextField {id:label;width:270;color:"white";onAccepted:markerBox.accept()}
            Row {
                spacing:8
                Repeater {
                    model:timeline.colors
                    Rectangle {
                        required property int index;required property string modelData
                        width:19;height:19;radius:10;color:modelData;border.width:index===markerBox.shade?2:0;border.color:"white"
                        MouseArea {anchors.fill:parent;onClicked:markerBox.shade=parent.index}
                    }
                }
            }
            Tool {text:"Delete Marker";onClicked:{editor.updateMarker(markerBox.at,-1,"",0);markerBox.close()}}
        }
        standardButtons:Dialog.Ok|Dialog.Cancel
        onAccepted:editor.updateMarker(at,at,label.text,shade)
    }
}
