import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id:panel
    required property var appRoot
    required property var clips
    property bool defaultExpanded:false
    readonly property string foldKey:"transform"
    property bool expanded:workspace.windowLayout.read(foldKey,defaultExpanded)
    readonly property var clip:clips[0]
    readonly property var tf:clip?.framing||{scale:1,x:0,y:0}
    readonly property bool changed:tf.scale!==1 || !!tf.x || !!tf.y || !!tf.zoom || !!tf.xMove || !!tf.yMove
    spacing:8
    RowLayout {
        Layout.fillWidth:true
        Text {
            objectName:"expandTransform";Layout.fillWidth:true
            text:(panel.expanded?"⌄  ":"›  ")+"TRANSFORM"
            color:uiTheme.textFaint;font.pixelSize:10;font.letterSpacing:1.4;font.bold:true
            MouseArea {anchors.fill:parent;onClicked:{panel.expanded=!panel.expanded;workspace.windowLayout.write(panel.foldKey,panel.expanded)}}
        }
        Rectangle {visible:panel.changed;width:5;height:5;radius:3;color:uiTheme.accent}
        Tool {
            objectName:"resetTransform";visible:panel.changed;text:"↺";flatStyle:true;height:18
            hint:"Reset Transform";onClicked:panel.appRoot.adjust({reset:true},true)
        }
    }
    component NumberBox:TextField {
        id:field
        required property real amount
        property string suffix:""
        signal change(real v)
        Layout.preferredWidth:56;implicitHeight:26;padding:3
        color:uiTheme.text;horizontalAlignment:Text.AlignHCenter;font.pixelSize:12;font.weight:Font.DemiBold
        selectByMouse:true
        background:Rectangle {color:uiTheme.field;radius:6;border.color:field.activeFocus?uiTheme.textDim:"transparent"}
        function display() {return Number(amount.toFixed(1))+suffix}
        text:display()
        onActiveFocusChanged:if (activeFocus) {text=String(Number(amount.toFixed(1)));selectAll()}
        onEditingFinished:{
            const v=Number(text)
            if (text.trim() && isFinite(v) && text!==String(Number(amount.toFixed(1)))) change(v)
            text=Qt.binding(()=>display())
        }
        onAccepted:panel.forceActiveFocus()
        Keys.onEscapePressed:{text=display();panel.forceActiveFocus()}
    }
    Repeater {
        model:panel.expanded && panel.clip?3:0
        ColumnLayout {
            id:row
            required property int index
            readonly property string key:["scale","x","y"][index]
            readonly property string channel:["zoom","xMove","yMove"][index]
            readonly property bool scaleAxis:index===0
            readonly property bool allOn:panel.clips.every(c=>!!c.framing[channel])
            readonly property var sourceClip:panel.clips.find(c=>!!c.framing[channel])
            readonly property var move:sourceClip?.framing[channel]
            readonly property real duration:(sourceClip?.length||1)/editor.fps
            readonly property real sign:panel.tf.scale>1.001?-1:1
            readonly property real unit:scaleAxis?100:sign*(index===1?editor.frameWidth:editor.frameHeight)
            readonly property real reach:(panel.tf.scale>1.001?panel.tf.scale-1:panel.tf.scale+1)*Math.abs(unit)/2
            readonly property real amount:panel.tf[key]*unit
            readonly property real shown:slider.pressed?row.fromSlider(slider.value):(draft?.[key]??panel.tf[key])*unit
            readonly property int mode:move?.mode==="out"?2:move?.mode==="inOut"?1:0
            readonly property real startValue:(draft?.from??move?.from??(scaleAxis?1:0))*unit
            readonly property var draft:panel.appRoot.motionDraft?.axis===index?panel.appRoot.motionDraft:null
            spacing:6;Layout.fillWidth:true
            function fromSlider(x){return Math.round(scaleAxis?Math.exp(x):x)}
            function change(v,commit) {
                const patch={}
                patch[key]=scaleAxis?Math.max(5,Math.min(1000,v))/100:Math.round(Math.max(-reach,Math.min(reach,v)))/unit
                panel.appRoot.adjust(patch,commit)
            }
            function update(patch,commit=true) {patch.axis=index;panel.appRoot.adjust(patch,commit)}
            function toggle() {
                const enable=!allOn
                update({enabled:enable})
                if (!enable || panel.clips.length!==1 || !move) return
                const at=panel.appRoot.frame-panel.clip.start
                const target=Math.round((mode===2?move.p3:move.p2)*editor.fps)
                if (at<0 || at>=panel.clip.length || at<target)
                    panel.appRoot.seek(panel.clip.start+Math.min(panel.clip.length-1,target))
            }
            RowLayout {
                Layout.fillWidth:true;spacing:4
                Text {text:["⤢","↔","↕"][row.index];color:uiTheme.textDim;font.pixelSize:13;Layout.preferredWidth:18}
                Text {text:["Scale","X","Y"][row.index];color:uiTheme.text;font.pixelSize:12;Layout.preferredWidth:42}
                Slider {
                    id:slider;Layout.fillWidth:true;implicitWidth:80;implicitHeight:26;focusPolicy:Qt.NoFocus
                    objectName:"slider"+row.key
                    from:row.scaleAxis?Math.log(5):-row.reach;to:row.scaleAxis?Math.log(1000):row.reach
                    value:row.scaleAxis?Math.log(row.amount):row.amount
                    onMoved:row.change(row.fromSlider(value),!pressed)
                    onPressedChanged:if(!pressed) row.change(row.fromSlider(value),true)
                    background:Rectangle {
                        x:slider.leftPadding;y:slider.height/2-1;width:slider.availableWidth;height:2;color:uiTheme.control
                        Rectangle {width:parent.width*slider.visualPosition;height:2;color:uiTheme.text}
                    }
                    handle:Rectangle {
                        x:slider.leftPadding+slider.visualPosition*(slider.availableWidth-width);y:slider.height/2-6
                        width:12;height:12;radius:6;color:uiTheme.text
                    }
                }
                NumberBox {
                    objectName:"value"+row.key;amount:row.shown;suffix:row.scaleAxis?"%":""
                    onChange:v=>row.change(v,true)
                }
                Tool {
                    objectName:"diamond"+row.key;width:22;height:24;text:row.allOn?"◆":"◇"
                    tint:row.allOn?uiTheme.accent:uiTheme.textDim
                    hint:(row.allOn?"Remove animation · ":"Animate · ")+row.key
                    onClicked:row.toggle()
                }
            }
            Rectangle {
                visible:!!row.move;Layout.fillWidth:true;implicitHeight:114;color:uiTheme.field;radius:8
                Item {
                    id:plot
                    anchors.fill:parent;anchors.margins:10;anchors.bottomMargin:39
                    readonly property var times:{
                        const m=row.move
                        if (!m) return [0,0,1,1]
                        const a=[m.p1,m.p2,m.p3,m.p4].map(v=>v/row.duration)
                        if (row.draft?.point!==undefined) a[row.draft.point]=row.draft.fraction
                        return a
                    }
                    readonly property real maximum:Math.max(row.amount,(row.move?.from??1)*row.unit)
                    readonly property real minimum:Math.min(row.amount,(row.move?.from??1)*row.unit)
                    readonly property real span:Math.max(row.reach,Math.abs(row.unit)*.05)
                    readonly property real low:row.scaleAxis?Math.log(minimum<99?Math.max(5,minimum*.85):100):-span
                    readonly property real high:row.scaleAxis?Math.log(maximum<291?300:maximum<485?500:1000):span
                    readonly property real fromY:level(row.startValue)
                    readonly property real toY:level(row.shown)
                    readonly property bool smooth:!!row.move?.smooth
                    readonly property int mode:row.mode
                    function level(value) {
                        const v=row.scaleAxis?Math.log(Math.max(5,value)):value
                        return height*(1-Math.min(1,Math.max(0,(v-low)/(high-low))))
                    }
                    function valueAt(y) {
                        const v=low+(high-low)*Math.max(0,Math.min(1,1-y/height))
                        if(!row.scaleAxis) return Math.round(v)/row.unit
                        const percent=Math.exp(v)
                        return Math.abs(percent-100)<4?1:Math.round(percent)/100
                    }
                    function yAt(k) {return fromY+(toY-fromY)*k}
                    onTimesChanged:curve.requestPaint()
                    onFromYChanged:curve.requestPaint()
                    onToYChanged:curve.requestPaint()
                    onSmoothChanged:curve.requestPaint()
                    onModeChanged:curve.requestPaint()
                    Canvas {
                        id:curve;anchors.fill:parent
                        property color ink:uiTheme.text
                        onInkChanged:requestPaint()
                        onPaint:{
                            const ctx=getContext("2d")
                            ctx.reset()
                            ctx.strokeStyle=ink;ctx.lineWidth=1.5
                            ctx.beginPath()
                            const p=plot.times
                            for(let i=0;i<=width;++i) {
                                const t=i/width,back=plot.mode===2 || (plot.mode===1 && t>=p[2])
                                const n=back?2:0
                                let k=p[n+1]<=p[n]?(t>=p[n]?1:0):Math.max(0,Math.min(1,(t-p[n])/(p[n+1]-p[n])))
                                if (plot.smooth) k=k*k*(3-2*k)
                                const y=plot.yAt(back?1-k:k)
                                if(i===0) ctx.moveTo(i,y);else ctx.lineTo(i,y)
                            }
                            ctx.stroke()
                        }
                    }
                    Repeater {
                        model:4
                        Rectangle {
                            id:dot;required property int index
                            objectName:"point"+row.key+index
                            visible:plot.mode===1 || (plot.mode===0?index<2:index>=2)
                            x:plot.times[index]*plot.width-5;y:plot.yAt(index===0||index===3?0:1)-5
                            width:10;height:10;radius:5;color:grip.pressed?uiTheme.accent:uiTheme.text
                            MouseArea {
                                id:grip;anchors.fill:parent;anchors.margins:-4;preventStealing:true
                                property point origin
                                property int direction:0
                                cursorShape:direction===1?Qt.SizeHorCursor:direction===2?Qt.SizeVerCursor:Qt.SizeAllCursor
                                onPressed:e=>{origin=mapToItem(plot,e.x,e.y);direction=0}
                                function change(e,commit) {
                                    const loc=mapToItem(plot,e.x,e.y)
                                    const dx=Math.abs(loc.x-origin.x),dy=Math.abs(loc.y-origin.y)
                                    if (!direction && Math.max(dx,dy)<4) return
                                    if (!direction) direction=dx>=dy?1:2
                                    const p=plot.times,i=dot.index
                                    if (direction===2) {
                                        const patch={}
                                        patch[i===0||i===3?"from":row.key]=plot.valueAt(loc.y)
                                        row.update(patch,commit)
                                    } else {
                                        const f=row.sourceClip.length
                                        const gap=1/f
                                        const t=Math.round(loc.x/plot.width*f)/f
                                        const low=i===1?p[0]+gap:i===2?p[1]:i===3?p[2]+gap:0
                                        const high=i===0?p[1]-gap:i===1?p[2]:i===2?p[3]-gap:1
                                        row.update({point:i,fraction:Math.min(1,Math.max(0,low,Math.min(high,t)))},commit)
                                    }
                                }
                                onPositionChanged:e=>{if(pressed)change(e,false)}
                                onReleased:e=>{change(e,true);direction=0}
                                onCanceled:{direction=0;panel.appRoot.clearDraft()}
                            }
                        }
                    }
                }
                RowLayout {
                    anchors.left:parent.left;anchors.right:parent.right;anchors.bottom:parent.bottom;anchors.margins:6;spacing:2
                    Repeater {
                        model:["In","In/Out","Out"]
                        Tool {
                            required property string modelData;required property int index
                            text:modelData;width:index===1?48:32;height:21;checked:row.mode===index
                            onClicked:row.update({mode:index})
                        }
                    }
                    Item {Layout.fillWidth:true}
                    Text {text:"From";font.pixelSize:10;color:uiTheme.textFaint}
                    NumberBox {
                        Layout.preferredWidth:48;amount:row.startValue;suffix:row.scaleAxis?"%":""
                        onChange:v=>row.update({from:row.scaleAxis?v/100:Math.round(Math.max(-row.reach,Math.min(row.reach,v)))/row.unit})
                    }
                    Tool {text:"∿";width:22;height:21;checked:plot.smooth;hint:"Smooth";onClicked:row.update({smooth:true})}
                    Tool {text:"╱";width:22;height:21;checked:!plot.smooth;hint:"Linear";onClicked:row.update({smooth:false})}
                }
            }
        }
    }
}
