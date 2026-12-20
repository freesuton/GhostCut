import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import GhostCut 1.0

Dialog {
    id:sheet
    required property var appRoot
    modal:true;focus:true;anchors.centerIn:Overlay.overlay
    objectName:"exportSheet";title:"Export";width:Math.min(appRoot.width-32,850)
    property int formatIndex:0
    property int shape:0
    property int resolution:0
    property int codec:0
    property int quality:0
    property int loudness:0
    property bool audio:true
    property bool hardware:true
    property bool ranged:false
    property bool hasRange:false
    property real centerX:.5
    property real centerY:.5
    readonly property int firstPosition:appRoot.framePosition(ranged?appRoot.loopStart:0)
    readonly property int lastPosition:appRoot.framePosition((ranged?appRoot.loopEnd:editor.duration)-1)
    readonly property bool video:formatIndex===0
    readonly property bool xml:formatIndex===2
    readonly property real aspect:[editor.frameWidth/editor.frameHeight,9/16,1,.8][shape]
    readonly property int shortEdge:[0,2160,1440,1080,720][resolution]
    readonly property int outHeight:Math.round((shape?(shortEdge||Math.min(editor.frameWidth,editor.frameHeight))/aspect:shortEdge?(aspect<1?shortEdge/aspect:shortEdge):editor.frameHeight)/2)*2
    readonly property int outWidth:Math.round(outHeight*aspect/2)*2
    readonly property string suffix:["mp4","wav","fcpxml"][formatIndex]
    background:Rectangle {color:uiTheme.sheet;radius:13;border.color:uiTheme.outline}
    function present(range) {
        if(xml && !workspace.fcpxmlEnabled)formatIndex=0
        hasRange=range;ranged=range;preview.initialized=false
        open()
    }
    function settings(){
        let o={format:suffix,codec:editor.hdr||codec?"HEVC":"H.264",quality:quality?"Web":"High",
            audio:audio,hardware:hardware,shape:["original","vertical","square","portrait"][shape],
            height:shape?shortEdge:shortEdge?outHeight:0,x:centerX,y:centerY}
        if(loudness && (audio||!video))o.loudness=[0,-14,-16,-23][loudness]
        return o
    }
    onClosed:preview.stop()
    contentItem:RowLayout {
        spacing:26
        ColumnLayout {
            Layout.preferredWidth:390;Layout.fillWidth:true;spacing:12
            Rectangle {
                id:viewer;Layout.fillWidth:true;Layout.preferredHeight:265;color:"black";clip:true;radius:6
                Text {
                    anchors.centerIn:parent;color:uiTheme.textDim;visible:!preview.seekable
                    text:editor.preparing?"Building preview…":"Preview unavailable"
                }
                MediaPlayer {
                    id:preview;objectName:"exportPlayer";source:sheet.visible?editor.preview:"";videoOutput:output;audioOutput:AudioOutput {}
                    property bool initialized:false
                    onMediaStatusChanged:if(!initialized && mediaStatus===MediaPlayer.LoadedMedia){
                        initialized=true
                        Qt.callLater(()=>{
                            if(!sheet.visible)return
                            preview.pause()
                            preview.position=sheet.ranged?sheet.firstPosition:sheet.appRoot.framePosition(sheet.appRoot.frame)
                        })
                    }
                    onPositionChanged:if(playbackState===MediaPlayer.PlayingState && sheet.ranged && position>=sheet.appRoot.loopEnd*1000/editor.fps){pause();position=sheet.firstPosition}
                }
                Item {
                    id:crop
                    readonly property real ar:sheet.video?sheet.aspect:editor.frameWidth/editor.frameHeight
                    width:Math.min(parent.width,parent.height*ar);height:width/ar;clip:true;anchors.centerIn:parent
                    Item {
                        id:scene
                        readonly property real k:Math.max(parent.width/editor.frameWidth,parent.height/editor.frameHeight)
                        width:editor.frameWidth*k;height:editor.frameHeight*k
                        x:Math.min(0,Math.max(parent.width-width,parent.width/2-sheet.centerX*width))
                        y:Math.min(0,Math.max(parent.height-height,parent.height/2-sheet.centerY*height))
                        VideoOutput {id:output;anchors.fill:parent}
                        FrameView {anchors.fill:parent;sink:output.videoSink;visible:preview.playbackState!==MediaPlayer.PlayingState}
                    }
                    MouseArea {
                        enabled:sheet.video && sheet.shape>0;anchors.fill:parent;cursorShape:pressed?Qt.ClosedHandCursor:Qt.OpenHandCursor
                        property point start
                        onPressed:e=>start=Qt.point(scene.x-e.x,scene.y-e.y)
                        onPositionChanged:e=>{if(pressed){
                            sheet.centerX=Math.max(0,Math.min(1,(width/2-start.x-e.x)/scene.width))
                            sheet.centerY=Math.max(0,Math.min(1,(height/2-start.y-e.y)/scene.height))
                        }}
                        onDoubleClicked:{sheet.centerX=.5;sheet.centerY=.5}
                    }
                }
            }
            RowLayout {
                Tool {text:preview.playbackState===MediaPlayer.PlayingState?"Pause":"Play";enabled:preview.seekable
                    onClicked:preview.playbackState===MediaPlayer.PlayingState?preview.pause():preview.play()}
                Slider {
                    Layout.fillWidth:true;from:sheet.firstPosition
                    to:sheet.lastPosition
                    value:preview.position;onMoved:preview.position=value
                }
            }
            Text {color:uiTheme.textDim;font.pixelSize:12;Layout.fillWidth:true;wrapMode:Text.Wrap
                text:sheet.video?sheet.outWidth+" × "+sheet.outHeight+"   ·   "+editor.fps+" fps"+(sheet.shape?"   ·   Drag to reframe":""):
                    sheet.xml?"FCPXML 1.10 references original media. Rendered effects and captions do not transfer.":"WAV   ·   Stereo   ·   48 kHz   ·   24 bit"}
        }
        ColumnLayout {
            Layout.preferredWidth:300;spacing:10
            Choice {visible:sheet.hasRange;label:"Range";options:["Whole timeline","In to out"];current:sheet.ranged?1:0;onPick:i=>{sheet.ranged=!!i;preview.position=sheet.firstPosition}}
            Choice {label:"Format";options:workspace.fcpxmlEnabled?["MP4 Video","WAV Audio","FCPXML Timeline"]:["MP4 Video","WAV Audio"];current:sheet.formatIndex;onPick:i=>sheet.formatIndex=i}
            Choice {visible:sheet.video;label:"Resolution";options:["Sequence","4K","1440p","1080p","720p"];current:sheet.resolution;onPick:i=>sheet.resolution=i}
            Choice {visible:sheet.video;label:"Shape";options:["Sequence shape","Vertical 9:16","Square 1:1","Portrait 4:5"];current:sheet.shape;onPick:i=>{sheet.shape=i;sheet.centerX=.5;sheet.centerY=.5}}
            Choice {visible:sheet.video;label:"Codec";options:editor.hdr?["HEVC · HDR (HLG)"]:["H.264","HEVC"];current:editor.hdr?0:sheet.codec;onPick:i=>sheet.codec=i}
            Choice {visible:sheet.video;label:"Quality";options:["High","Web"];current:sheet.quality;onPick:i=>sheet.quality=i}
            Choice {visible:sheet.video;label:"Encoding";options:["Auto · GPU / CPU","CPU"];current:sheet.hardware?0:1;onPick:i=>sheet.hardware=i===0}
            Choice {visible:sheet.video;label:"Audio";options:["Include audio","No audio"];current:sheet.audio?0:1;onPick:i=>sheet.audio=i===0}
            Choice {visible:!sheet.xml && (!sheet.video || sheet.audio);label:"Loudness";options:["As mixed","−14 LUFS · Web","−16 LUFS · Podcasts","−23 LUFS · Broadcast"];current:sheet.loudness;onPick:i=>sheet.loudness=i}
            Item {Layout.fillHeight:true}
            RowLayout {
                Item {Layout.fillWidth:true}
                Tool {text:"Cancel";onClicked:sheet.close()}
                Tool {text:"Export";primary:true;onClicked:{preview.pause();destination.open()}}
            }
        }
    }
    FileDialog {
        id:destination;title:"Export to a new file";fileMode:FileDialog.SaveFile
        defaultSuffix:sheet.suffix;nameFilters:[sheet.suffix.toUpperCase()+" (*."+sheet.suffix+")"]
        options:FileDialog.DontConfirmOverwrite
        onAccepted:{editor.exportTo(selectedFile,sheet.ranged,sheet.settings());sheet.close()}
    }
}
