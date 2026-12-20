import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id:speed
    required property var clip
    required property var appRoot
    readonly property real mid:clip?.speed||1
    readonly property bool ramped:!!clip?.ramp?.length
    property var draft:null
    readonly property var curve:{
        if(draft)return draft
        if(!ramped)return [0,.3,.7,1,mid===1?.5:1,mid===1?.5:1]
        let start=clip.inPoint/editor.fps,span=Math.max(1,clip.sourceEnd-clip.inPoint)/editor.fps
        return clip.ramp.map((p,i)=>i<4?Math.min(1,Math.max(0,(p-start)/span)):p)
    }
    function apply(values,rate){editor.timing(rate,false,appRoot.sticky,values)}
    function endSpeed(i,v){let pts=curve.slice();pts[i]=v;apply(pts,mid)}
    Layout.fillWidth:true;spacing:7
    Parameter {
        label:"Speed";low:5;high:10000;sliderLimit:400;amount:speed.mid*100;suffix:"%"
        onChange:v=>speed.apply(speed.ramped?speed.curve:[],v/100)
    }
    RowLayout {
        Layout.fillWidth:true
        Tool {text:"Reverse";checked:!!speed.clip?.reversed;onClicked:editor.timing(1,true,false,[])}
        Tool {text:"Ramp";objectName:"speedRamp";checked:speed.ramped;onClicked:speed.apply(speed.ramped?[]:speed.curve,speed.mid)}
        Item {Layout.fillWidth:true}
        Tool {text:"↺";hint:"Reset speed";onClicked:speed.apply([],1)}
    }
    Rectangle {
        id:chart;visible:speed.ramped;Layout.fillWidth:true;Layout.preferredHeight:96;color:uiTheme.field;radius:7
        function chartY(v){return 8+(height-16)*(.5-Math.log(v)/Math.log(100)/2)}
        Canvas {
            id:plot;anchors.fill:parent
            property var points:speed.curve
            property real middle:speed.mid
            onPointsChanged:requestPaint()
            onMiddleChanged:requestPaint()
            onPaint:{
                let ctx=getContext("2d");ctx.reset()
                ctx.strokeStyle=uiTheme.outline;ctx.moveTo(7,height/2);ctx.lineTo(width-7,height/2);ctx.stroke()
                ctx.beginPath();ctx.strokeStyle=uiTheme.text;ctx.lineWidth=1.6
                for(let j=0;j<=100;j++){
                    let p=j/100,a=points
                    let f=p<a[1]?Math.max(0,(p-a[0])/Math.max(.0001,a[1]-a[0])):p>a[2]?Math.max(0,(a[3]-p)/Math.max(.0001,a[3]-a[2])):1
                    let end=p<a[1]?a[4]:a[5],v=end*Math.pow(middle/end,f*f*(3-2*f))
                    ctx.lineTo(7+p*(width-14),chart.chartY(v))
                }
                ctx.stroke()
            }
        }
        Repeater {
            model:4
            Rectangle {
                id:dot;required property int index
                x:2+speed.curve[index]*(chart.width-14);y:chart.chartY(index===0?speed.curve[4]:index===3?speed.curve[5]:speed.mid)-5
                width:10;height:10;radius:5;color:uiTheme.text
                MouseArea {
                    anchors.fill:parent;anchors.margins:-3;preventStealing:true
                    onPositionChanged:e=>{
                        if(!pressed)return
                        let pos=mapToItem(chart,e.x,e.y),i=dot.index,pts=speed.curve.slice()
                        pts[i]=Math.max(i?pts[i-1]:0,Math.min(i===3?1:pts[i+1],(pos.x-7)/(chart.width-14)))
                        if(i===0 || i===3)pts[i===0?4:5]=Math.max(.05,Math.min(100,Math.pow(100,1-2*(pos.y-8)/(chart.height-16))))
                        speed.draft=pts
                    }
                    onReleased:{if(speed.draft)speed.apply(speed.draft,speed.mid);speed.draft=null}
                    onCanceled:speed.draft=null
                }
            }
        }
    }
    Parameter {visible:speed.ramped;label:"Start";low:5;high:10000;sliderLimit:400;amount:speed.curve[4]*100;suffix:"%";onChange:v=>speed.endSpeed(4,v/100)}
    Parameter {visible:speed.ramped;label:"End";low:5;high:10000;sliderLimit:400;amount:speed.curve[5]*100;suffix:"%";onChange:v=>speed.endSpeed(5,v/100)}
}
