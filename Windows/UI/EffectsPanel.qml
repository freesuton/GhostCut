import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

ColumnLayout {
    id:panel
    required property var visual
    required property var sound
    readonly property var track:editor.tracks.find(t=>t.lane===sound?.track)
    readonly property var others:editor.tracks.filter(t=>t.lane<0 && t.lane!==sound?.track)
    readonly property var looks:["None","Warm film","Golden hour","Film print","Teal and orange","Pastel","Bleach bypass","Mono","Cool night"]
    readonly property var ranges:["Master","Reds","Yellows","Greens","Cyans","Blues","Magentas"]
    readonly property var names:({grade:"Color",hueSaturation:"Hue/Saturation",levels:"Levels",mask:"Mask",greenScreen:"Green Screen",dropShadow:"Drop Shadow",eq:"Equalizer"})
    readonly property var rows:({
        grade:[["lookIntensity","Intensity",0,100,1,100],["exposure","Exposure",-2,2,0,1,.01],["contrast","Contrast",-50,50,0],["saturation","Saturation",-100,100,0],["temperature","Temperature",-50,50,0],["tint","Tint",-50,50,0]],
        mask:[["x","X",0,100,.5,100],["y","Y",0,100,.5,100],["width","Width",2,200,.6,100],["height","Height",2,200,.6,100],["rotation","Rotation",-180,180,0],["corners","Corners",0,100,0],["feather","Feather",0,200,0],["shadow","Shadow",0,100,0]],
        greenScreen:[["threshold","Threshold",1,100,40],["feather","Feather",0,100,10]],
        levels:[["black","Black",0,254,0],["midtones","Midtones",.1,10,1,1,.01],["white","White",1,255,255]],
        hueSaturation:[["hue","Hue",-180,180,0],["saturation","Saturation",-100,100,0],["lightness","Lightness",-100,100,0]],
        dropShadow:[["opacity","Opacity",0,100,.6,100],["blur","Blur",0,100,14],["distance","Distance",0,100,5],["angle","Angle",0,360,180]],
        eq:[["bass","Bass",-12,12,0,1,.5],["mid","Mid",-12,12,0,1,.5],["treble","Treble",-12,12,0,1,.5]]
    })
    function effectFor(k){return (k==="eq"?sound:visual)?.effects?.[k]}
    function allowed(k){return k==="eq"?!!sound:!!visual && !visual.isTitle && (!visual.solid || ["mask","dropShadow"].includes(k))}
    function send(k,p){editor.effect(k==="eq",k,p)}
    function reveal(key) {
        for(let i=0;i<sections.count;i++) {
            const item=sections.itemAt(i)
            if(item && item.key===key) {
                item.expanded=true
                item.range=0
                return item
            }
        }
        return null
    }
    spacing:14;Layout.fillWidth:true
    Repeater {
        id:sections
        model:Object.keys(panel.names)
        ColumnLayout {
            id:section
            required property string modelData
            readonly property string key:modelData
            readonly property var fx:panel.effectFor(key)||{}
            readonly property bool active:key==="grade"?!fx.off:!!fx.on
            property bool defaultExpanded:true
            readonly property string foldKey:"effects/"+key
            property bool expanded:workspace.windowLayout.read(foldKey,defaultExpanded)
            property int range:0
            readonly property string channel:panel.ranges[range].toLowerCase()
            function set(field,v) {
                let patch={}
                if(key==="hueSaturation" && field!=="on"){
                    let shift=Object.assign({hue:0,saturation:0,lightness:0},fx.shifts?.[channel]||{})
                    shift[field]=v
                    patch.shifts=Object.assign({},fx.shifts||{},{[channel]:shift})
                } else patch[field]=v
                if(key==="grade" && field!=="off")patch.off=false
                panel.send(key,patch)
            }
            visible:panel.allowed(key) && !!panel.effectFor(key)
            Layout.fillWidth:true;spacing:7
            RowLayout {
                Layout.fillWidth:true
                Text {
                    text:(section.expanded?"⌄  ":"›  ")+panel.names[section.key].toUpperCase()
                    color:uiTheme.textFaint;font.pixelSize:10;font.bold:true;font.letterSpacing:1.4;Layout.fillWidth:true
                    MouseArea {anchors.fill:parent;onClicked:{section.expanded=!section.expanded;workspace.windowLayout.write(section.foldKey,section.expanded)}}
                }
                Tool {height:20;flatStyle:true;iconName:"eye";checked:section.active;hint:"Toggle "+panel.names[section.key];onClicked:section.set(section.key==="grade"?"off":"on",section.key==="grade"?section.active:!section.active)}
                Tool {
                    width:24;height:22;flatStyle:true;text:"⋮";hint:panel.names[section.key]+" options"
                    objectName:"options_"+section.key
                    onClicked:options.popup(width-options.width,height)
                    Menu {
                        id:options
                        MenuItem {text:"Copy "+panel.names[section.key];onTriggered:editor.effectAction(section.key,"copy")}
                        MenuItem {
                            text:"Paste "+panel.names[section.key];enabled:editor.effectOptions.sections.includes(section.key)
                            onTriggered:editor.effectAction(section.key,"paste")
                        }
                        MenuSeparator {}
                        MenuItem {text:"Reset";onTriggered:editor.effectAction(section.key,"reset")}
                        MenuItem {text:"Remove Effect";onTriggered:editor.effectAction(section.key,"remove")}
                    }
                }
            }
            ColumnLayout {
                Layout.fillWidth:true;visible:section.expanded;spacing:7
                Choice {
                    visible:section.key==="grade";label:"Look"
                    readonly property string look:section.fx.look||"None"
                    options:panel.looks.concat(["Load .cube…"]).concat(panel.looks.includes(look)?[]:[look.split("/").pop()])
                    current:panel.looks.includes(look)?panel.looks.indexOf(look):options.length-1
                    onPick:i=>{if(i===panel.looks.length)cubeFile.open();else if(i<panel.looks.length)section.set("look",i?panel.looks[i]:null)}
                }
                Choice {
                    visible:section.key==="eq";label:"Preset"
                    options:["Flat","Clearer Voice","Background Music","Fuller","Crisper","Phone Call","Custom"]
                    readonly property var presets:[[0,0,0,false],[-2,1.5,2.5,true],[1,-4,1.5,false],[3,-1,-3,false],[-1,1,4,false],[-12,4,-12,true]]
                    current:{let e=section.fx,i=presets.findIndex(a=>a[0]===e.bass && a[1]===e.mid && a[2]===e.treble && a[3]===e.cutRumble);return i<0?6:i}
                    onPick:i=>{if(i<6){let a=presets[i];panel.send("eq",{on:true,bass:a[0],mid:a[1],treble:a[2],cutRumble:a[3]})}}
                }
                Choice {visible:section.key==="hueSaturation";label:"Range";options:panel.ranges;current:section.range;onPick:i=>section.range=i}
                Choice {visible:section.key==="greenScreen";label:"Key";options:["Green","Blue"];current:section.fx.blue?1:0;onPick:i=>section.set("blue",i===1)}
                Choice {visible:section.key==="mask";label:"Keep";options:["Inside","Outside"];current:section.fx.keepOutside?1:0;onPick:i=>section.set("keepOutside",i===1)}
                Tool {
                    visible:section.key==="dropShadow";text:"Shadow color";Layout.fillWidth:true
                    onClicked:{let c=section.fx.color;shadowColor.selectedColor=Qt.rgba(c.r,c.g,c.b,1);shadowColor.open()}
                }
                Repeater {
                    model:section.visible && section.expanded?panel.rows[section.key]:[]
                    Parameter {
                        required property var modelData
                        readonly property var rowData:section.key==="hueSaturation"?section.fx.shifts?.[section.channel]:section.fx
                        label:modelData[1];low:modelData[2];high:modelData[3];step:modelData[6]||1
                        amount:(rowData?.[modelData[0]]??modelData[4])*(modelData[5]||1)
                        suffix:modelData[5]===100?"%":section.key==="eq"?" dB":""
                        onChange:v=>section.set(modelData[0],v/(modelData[5]||1))
                    }
                }
                RowLayout {
                    visible:section.key==="grade";Layout.fillWidth:true
                    Repeater {
                        model:section.visible && section.key==="grade"?["Shadows","Midtones","Highlights"]:[]
                        ColumnLayout {
                            id:wheel;required property string modelData
                            readonly property string tone:modelData.toLowerCase()
                            readonly property var point:section.fx[tone]||{x:0,y:0}
                            Layout.fillWidth:true
                            Text {text:wheel.modelData;font.pixelSize:11;color:uiTheme.textDim;Layout.alignment:Qt.AlignHCenter}
                            Canvas {
                                id:circle;Layout.alignment:Qt.AlignHCenter;implicitWidth:73;implicitHeight:73
                                onPaint:{
                                    let ctx=getContext("2d");ctx.reset()
                                    for(let i=0;i<180;i++){
                                        ctx.beginPath();ctx.strokeStyle=Qt.hsva(i/180,.75,.86,1);ctx.lineWidth=2
                                        ctx.moveTo(36,36);ctx.lineTo(36+34*Math.cos(i*Math.PI/90),36+34*Math.sin(i*Math.PI/90));ctx.stroke()
                                    }
                                    let grad=ctx.createRadialGradient(36,36,0,36,36,34)
                                    grad.addColorStop(0,"#aaaaaa");grad.addColorStop(1,"#00aaaaaa")
                                    ctx.fillStyle=grad;ctx.fillRect(0,0,73,73)
                                }
                                Rectangle {
                                    x:32+34*(move.draft||wheel.point).x;y:32+34*(move.draft||wheel.point).y
                                    width:8;height:8;radius:4;color:"white";border.color:"black"
                                }
                                MouseArea {
                                    id:move;anchors.fill:parent;property var draft:null;preventStealing:true
                                    function point(e){let x=e.x-36,y=e.y-36,d=Math.max(34,Math.hypot(x,y));draft={x:x/d,y:y/d}}
                                    onPressed:e=>point(e)
                                    onPositionChanged:e=>{if(pressed)point(e)}
                                    onReleased:{section.set(wheel.tone,draft);draft=null}
                                    onDoubleClicked:{section.set(wheel.tone,{x:0,y:0});draft=null}
                                }
                            }
                            Slider {
                                Layout.fillWidth:true;Layout.preferredWidth:75;from:-100;to:100;stepSize:1
                                value:section.fx[wheel.tone+"Level"]||0
                                onPressedChanged:if(!pressed)section.set(wheel.tone+"Level",value)
                            }
                        }
                    }
                }
                Tool {visible:section.key==="eq";text:"Cut Rumble";checked:!!section.fx.cutRumble;onClicked:section.set("cutRumble",!checked)}
            }
        }
    }
    Choice {
        visible:!!panel.sound && panel.others.length>0;label:"Duck under"
        options:["None"].concat(panel.others.map(t=>"A"+Math.abs(t.lane)+(t.name?" · "+t.name:"")))
        current:panel.others.findIndex(t=>t.identity===panel.track?.duckUnder)+1
        onPick:i=>editor.trackAction(panel.sound.track,"Duck",i?panel.others[i-1].lane:0)
    }
    Parameter {
        visible:!!panel.track?.duckUnder;label:"Ducking";amount:panel.track?.duckDB??-12;low:-60;high:0;suffix:" dB"
        onChange:v=>editor.trackAction(panel.sound.track,"DuckDB",v)
    }
    FileDialog {id:cubeFile;title:"Load .cube";nameFilters:["3D lookup table (*.cube)"];onAccepted:editor.loadLook(selectedFile)}
    ColorDialog {id:shadowColor;onAccepted:panel.send("dropShadow",{color:selectedColor})}
}
