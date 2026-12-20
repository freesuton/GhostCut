import QtQuick

// A centered drag scrolls the viewport. Each end grip changes its span.
Rectangle {
    id:bar
    property bool vertical:false
    required property real fraction
    required property real position
    signal scroll(real value)
    property real anchorFraction:0.5
    signal resize(real value,bool leading)
    readonly property real length:vertical?height:width
    readonly property real span:Math.min(length,Math.max(32,length*fraction))
    readonly property real start:Math.max(0,Math.min(1,position))*(length-span)
    color:uiTheme.panel
    Rectangle {
        x:bar.vertical?2:bar.start;y:bar.vertical?bar.start:2
        width:bar.vertical?10:bar.span;height:bar.vertical?bar.span:10
        radius:5;color:mouse.containsMouse?uiTheme.textFaint:"#434343"
        Repeater {
            model:2
            Rectangle {
                required property int index
                width:10;height:10;radius:5;color:uiTheme.bg
                border.width:2;border.color:uiTheme.textDim
                x:index*(parent.width-width);y:index*(parent.height-height)
            }
        }
    }
    MouseArea {
        id:mouse;anchors.fill:parent;hoverEnabled:true;preventStealing:true
        property int grip:0
        property real previous
        property real offset
        property real initial
        property real multiplier
        function point(e){return bar.vertical?e.y:e.x}
        function edge(at){return Math.abs(at-bar.start)<12?-1:Math.abs(at-bar.start-bar.span)<12?1:0}
        cursorShape:(pressed?grip:edge(bar.vertical?mouseY:mouseX))?(bar.vertical?Qt.SizeVerCursor:Qt.SizeHorCursor):Qt.OpenHandCursor
        onPressed:e=>{
            previous=point(e)
            grip=edge(previous)
            initial=bar.fraction
            const t=bar.anchorFraction
            multiplier=t<0 || t>1?1:1/Math.max(0.5,grip<0?t:1-t)
            offset=previous-bar.start
            if (!grip && (offset<0 || offset>bar.span)) {
                offset=bar.span/2
                move(previous)
            }
        }
        function move(at) {
            if (grip) bar.resize(Math.max(0.000001,Math.min(1,initial+(at-previous)*grip*multiplier/bar.length)),grip<0)
            else if (bar.length>bar.span) bar.scroll(Math.min(1,Math.max(0,(at-offset)/(bar.length-bar.span))))
        }
        onPositionChanged:e=>{if(pressed) move(point(e))}
    }
}
