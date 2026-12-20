import QtQuick
import QtQuick.Effects
import QtMultimedia
import GhostCut 1.0

Item {
    id:tools
    required property var appRoot
    required property Item picture
    readonly property var visuals:editor.clips.filter(c=>c.track>0 && c.selected)
    readonly property bool interim:editor.preparing && !appRoot.directPlayingSource && !appRoot.playing &&
                                   !appRoot.sourceMode && !!editor.previewInfo.layer_preview
    readonly property var layers:{
        // Subscribing to the clip list also catches changes to track visibility.
        if (appRoot.sourceMode || (!visuals.length && !interim) || editor.restricted) return []
        return editor.layersAt(appRoot.frame,appRoot.motionDraft||{})
    }
    readonly property var target:visuals.length===1?layers.find(c=>c.selected):null
    readonly property bool live:(appRoot.motionLive || (interim && layers.length<=4)) && !appRoot.directPlayingSource && !appRoot.playing && !appRoot.sourceMode && layers.length>0
    function fitted(asset) {
        if (!asset?.width || !asset.height) return Qt.size(picture.width,picture.height)
        const k=Math.min(picture.width/asset.width,picture.height/asset.height)
        return Qt.size(k*asset.width,k*asset.height)
    }
    // For direct manipulation keep the active source frames still and move
    // each layer independently. Playback returns to the composited proxy.
    Rectangle {
        x:picture.x;y:picture.y;width:picture.width;height:picture.height
        visible:tools.live;clip:true;color:"black"
        Repeater {
            model:tools.live?tools.layers.length:0
            Item {
                id:layer
                required property int index
                readonly property var dataClip:tools.layers[index]
                readonly property var asset:editor.assets[dataClip?.asset]
                readonly property size fit:dataClip?.title?Qt.size(dataClip.w*tools.picture.width,dataClip.h*tools.picture.height):tools.fitted(asset)
                z:dataClip?.track||0
                width:fit.width;height:fit.height
                scale:dataClip?.scale||1
                x:parent.width*(0.5+(dataClip?.x||0))-width/2
                y:parent.height*(0.5+(dataClip?.y||0))-height/2
                clip:true
                Item {
                    id:layerContent;anchors.fill:parent
                    Rectangle {anchors.fill:parent;visible:!!layer.dataClip?.solid;color:{let c=layer.dataClip?.color;return c?.r!==undefined?Qt.rgba(c.r,c.g,c.b,1):"transparent"}}
                    Image {anchors.fill:parent;source:layer.dataClip?.title?layer.dataClip.image:layer.asset?.image?layer.asset.path:"";autoTransform:true}
                    Loader {
                        active:!!layer.asset && !layer.asset.image && !layer.dataClip?.title && !layer.dataClip?.solid;anchors.fill:parent
                        sourceComponent:Component {
                            Item {
                                id:layerSurface
                                transform:Projection {surface:layerSurface;coefficients:layer.dataClip?.projection||[]}
                                MediaPlayer {
                                    id:sample;source:layer.asset?.path||"";videoOutput:sampleOutput
                                    property int at:layer.dataClip?.time||0
                                    onAtChanged:if(seekable)position=at
                                    onMediaStatusChanged:if(mediaStatus===MediaPlayer.LoadedMedia) {pause();position=at}
                                }
                                VideoOutput {id:sampleOutput;anchors.fill:parent;visible:GraphicsInfo.api!==GraphicsInfo.Software}
                                FrameView {anchors.fill:parent;sink:sampleOutput.videoSink;visible:!sampleOutput.visible}
                            }
                        }
                    }
                    Rectangle {anchors.fill:parent;color:"black";opacity:1-(layer.dataClip?.fade??1)}
                }
                // GPU-only live grade approximation during interim scrubbing; bypassed on software RHI.
                Loader {
                    anchors.fill:parent
                    active:GraphicsInfo.api!==GraphicsInfo.Software && !!layer.dataClip?.liveGrade && Object.keys(layer.dataClip.liveGrade).length>0
                    sourceComponent:Component {
                        MultiEffect {
                            source:layerContent
                            brightness:layer.dataClip.liveGrade.brightness||0
                            contrast:layer.dataClip.liveGrade.contrast||0
                            saturation:layer.dataClip.liveGrade.saturation||0
                        }
                    }
                }
            }
        }
        Rectangle {anchors.fill:parent;color:"transparent";border.color:"#818181";z:100000}
    }
    // Keep outlines outside the canvas clip, but inside the viewer viewport.
    Repeater {
        model:tools.appRoot.sourceMode?(tools.appRoot.shownIndex===tools.appRoot.assetIndex?1:0):tools.layers.length
        Rectangle {
            id:box
            required property int index
            readonly property var info:tools.appRoot.sourceMode?null:tools.layers[index]
            readonly property size fit:info?.title?Qt.size(info.w*tools.picture.width,info.h*tools.picture.height):tools.fitted(info?editor.assets[info.asset]:tools.appRoot.asset)
            objectName:"selectionBox"+index
            visible:tools.appRoot.sourceMode || !!info?.selected
            x:tools.picture.x+tools.picture.width*(.5+(info?.x||0))-width/2
            y:tools.picture.y+tools.picture.height*(.5+(info?.y||0))-height/2
            width:fit.width*(info?.scale||1);height:fit.height*(info?.scale||1)
            color:"transparent"
            Rectangle {
                anchors.fill:parent;anchors.margins:1;color:"transparent"
                border.width:3;border.color:"#d9000000"
                Rectangle {anchors.fill:parent;anchors.margins:1;color:"transparent";border.width:1.5;border.color:"#62ddf5"}
            }
        }
    }
    MouseArea {
        id:handle;objectName:"canvasMove"
        x:tools.picture.x;y:tools.picture.y;width:tools.picture.width;height:tools.picture.height
        property point origin
        property var initial:null
        property bool dragging:false
        cursorShape:tools.target && !tools.appRoot.playing?(dragging?Qt.ClosedHandCursor:Qt.OpenHandCursor):Qt.ArrowCursor
        onPressed:e=>{
            tools.forceActiveFocus()
            if (tools.appRoot.sourceMode || tools.appRoot.playing) {tools.appRoot.seek(tools.appRoot.frame);initial=null;return}
            initial=tools.target
            origin=Qt.point(e.x,e.y)
        }
        function move(e,commit) {
            if (!initial || initial.id!==tools.target?.id) return
            const dx=e.x-origin.x,dy=e.y-origin.y
            if (!dragging && Math.abs(dx)<2 && Math.abs(dy)<2) return
            dragging=true
            function snap(value,span,px) {return Math.abs(value)*span<5?0:Math.round(value*px)/px}
            if (initial.title) {
                tools.appRoot.adjust({titleX:Math.max(0,Math.min(1,initial.originX+dx/width)),
                    titleY:Math.max(0,Math.min(1,initial.originY+dy/height))},commit)
                return
            }
            const patch={}
            patch[initial.startX?"fromX":"x"]=snap(initial.originX+dx/width,width,editor.frameWidth)
            patch[initial.startY?"fromY":"y"]=snap(initial.originY+dy/height,height,editor.frameHeight)
            tools.appRoot.adjust(patch,commit)
        }
        onPositionChanged:e=>{if(pressed)move(e,false)}
        onReleased:e=>{move(e,true);initial=null;dragging=false}
        onCanceled:{initial=null;dragging=false;tools.appRoot.clearDraft()}
    }
    // Live dim scrim around the mask rectangle while interactively dragging mask handles.
    Item {
        x:tools.picture.x;y:tools.picture.y;width:tools.picture.width;height:tools.picture.height;clip:true
        visible:!!maskOverlay.draft && maskOverlay.visible && !maskOverlay.draft.invert
        readonly property real leftEdge:Math.max(0,maskOverlay.x-tools.picture.x)
        readonly property real topEdge:Math.max(0,maskOverlay.y-tools.picture.y)
        readonly property real rightEdge:Math.min(width,leftEdge+maskOverlay.width)
        readonly property real bottomEdge:Math.min(height,topEdge+maskOverlay.height)
        Rectangle {x:0;y:0;width:parent.width;height:parent.topEdge;color:"#99000000"}
        Rectangle {x:0;y:parent.bottomEdge;width:parent.width;height:Math.max(0,parent.height-parent.bottomEdge);color:"#99000000"}
        Rectangle {x:0;y:parent.topEdge;width:parent.leftEdge;height:Math.max(0,parent.bottomEdge-parent.topEdge);color:"#99000000"}
        Rectangle {x:parent.rightEdge;y:parent.topEdge;width:Math.max(0,parent.width-parent.rightEdge);height:Math.max(0,parent.bottomEdge-parent.topEdge);color:"#99000000"}
    }
    // Coordinates are relative to the picture before its animated transform.
    Item {
        id:maskOverlay
        readonly property var saved:tools.visuals.length===1?tools.visuals[0].effects?.mask:null
        property var draft:null
        readonly property var mask:draft||saved
        readonly property real sx:tools.picture.width*(tools.target?.scale||1)
        readonly property real sy:tools.picture.height*(tools.target?.scale||1)
        visible:!!saved?.on && !!tools.target && !tools.appRoot.playing && !tools.appRoot.sourceMode
        width:sx*(mask?.width||.6);height:sy*(mask?.height||.6)
        x:tools.picture.x+tools.picture.width*(.5+(tools.target?.x||0))+sx*((mask?.x??.5)-.5)-width/2
        y:tools.picture.y+tools.picture.height*(.5+(tools.target?.y||0))+sy*((mask?.y??.5)-.5)-height/2
        rotation:mask?.rotation||0
        Rectangle {
            anchors.fill:parent;color:"transparent"
            radius:Math.min(width,height)*(maskOverlay.mask?.corners||0)/200
            border.width:1.4;border.color:Math.abs(width-height)<.5?"#ffd867":"white"
        }
        Repeater {
            model:[[0,0],[1,0],[-1,0],[0,1],[0,-1]]
            Rectangle {
                id:knob
                required property var modelData
                required property int index
                objectName:"maskHandle"+index
                x:parent.width*(1+modelData[0])/2-width/2;y:parent.height*(1+modelData[1])/2-height/2
                width:index?10:14;height:width;radius:width/2
                color:index?"white":"#99444444";border.color:index?"#55000000":"white";border.width:index?1:2
                MouseArea {
                    anchors.fill:parent;anchors.margins:-4;preventStealing:true
                    cursorShape:knob.index?Qt.CrossCursor:Qt.OpenHandCursor
                    property point origin
                    onPressed:e=>{tools.forceActiveFocus();origin=mapToItem(tools,e.x,e.y)}
                    onPositionChanged:e=>{
                        if(!pressed || !maskOverlay.saved)return
                        let target=mapToItem(tools,e.x,e.y),dx=target.x-origin.x,dy=target.y-origin.y
                        let m=Object.assign({},maskOverlay.saved),w=maskOverlay.sx,h=maskOverlay.sy
                        let angle=m.rotation*Math.PI/180,u=knob.modelData[0],v=knob.modelData[1]
                        if(!knob.index) {
                            m.x=Math.min(1,Math.max(0,m.x+dx/w))
                            m.y=Math.min(1,Math.max(0,m.y+dy/h))
                        } else if(u) {
                            m.width=Math.min(2,Math.max(.02,m.width+2*u*(dx*Math.cos(angle)+dy*Math.sin(angle))/w))
                            if(Math.abs(m.width*w-m.height*h)<6)m.width=m.height*h/w
                        } else {
                            m.height=Math.min(2,Math.max(.02,m.height+2*v*(dy*Math.cos(angle)-dx*Math.sin(angle))/h))
                            if(Math.abs(m.width*w-m.height*h)<6)m.height=m.width*w/h
                        }
                        maskOverlay.draft=m
                    }
                    onReleased:{
                        let m=maskOverlay.draft
                        if(m)editor.effect(false,"mask",{x:m.x,y:m.y,width:m.width,height:m.height})
                        maskOverlay.draft=null
                    }
                    onCanceled:maskOverlay.draft=null
                }
            }
        }
    }
}
