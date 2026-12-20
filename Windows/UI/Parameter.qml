import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

RowLayout {
    id:row
    required property string label
    required property real amount
    property real low:0
    property real high:100
    property real sliderLimit:high
    property real step:1
    property string suffix:""
    signal change(real v)
    Layout.fillWidth:true
    spacing:8
    Text {text:row.label;Layout.preferredWidth:row.label==="Cropping Ratio"?100:80;color:uiTheme.text;font.pixelSize:12;elide:Text.ElideRight}
    Slider {
        id:slide;Layout.fillWidth:true;implicitHeight:26;focusPolicy:Qt.NoFocus
        from:row.low;to:row.sliderLimit;stepSize:row.step;value:row.amount
        onPressedChanged:if(!pressed)row.change(value)
        background:Rectangle {
            x:slide.leftPadding;y:slide.height/2-1;width:slide.availableWidth;height:2;color:uiTheme.control
            Rectangle {width:parent.width*slide.visualPosition;height:2;color:uiTheme.text}
        }
        handle:Rectangle {x:slide.leftPadding+slide.visualPosition*(slide.availableWidth-width);y:slide.height/2-6;width:12;height:12;radius:6;color:uiTheme.text}
    }
    TextField {
        id:entry;objectName:"parameter"+row.label
        Layout.preferredWidth:68;implicitHeight:26;padding:3;selectByMouse:true
        color:uiTheme.text;horizontalAlignment:Text.AlignHCenter;font.pixelSize:12;font.weight:Font.DemiBold
        background:Rectangle {color:uiTheme.field;radius:6;border.color:entry.activeFocus?uiTheme.textDim:"transparent"}
        function display(){return Number((slide.pressed?slide.value:row.amount).toFixed(2))+row.suffix}
        text:display()
        onActiveFocusChanged:if(activeFocus){text=String(Number(row.amount.toFixed(2)));selectAll()}
        onEditingFinished:{
            let n=Number(text)
            if(text.trim() && isFinite(n) && n!==Number(row.amount.toFixed(2)))row.change(Math.max(row.low,Math.min(row.high,n)))
            text=Qt.binding(display)
        }
        Keys.onEscapePressed:{text=display();row.forceActiveFocus()}
        onAccepted:row.forceActiveFocus()
    }
}
