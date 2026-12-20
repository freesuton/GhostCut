import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

RowLayout {
    id:row
    required property string label
    required property var options
    required property int current
    signal pick(int index)
    Layout.fillWidth:true
    Text {text:row.label;Layout.fillWidth:true;color:uiTheme.text;font.pixelSize:12}
    Tool {
        id:face;objectName:"choice"+row.label
        Layout.preferredWidth:row.label?180:240;Layout.fillWidth:!row.label
        text:row.options[Math.max(0,row.current)]||""
        contentItem:Text {leftPadding:10;rightPadding:22;verticalAlignment:Text.AlignVCenter;elide:Text.ElideRight;color:uiTheme.text;text:face.text;font.pixelSize:12}
        Text {anchors.right:parent.right;anchors.rightMargin:10;anchors.verticalCenter:parent.verticalCenter;text:"⌄";color:uiTheme.textDim}
        onClicked:list.popup()
        Menu {
            id:list;width:Math.max(face.width,195)
            Repeater {
                model:row.options
                MenuItem {
                    required property int index;required property string modelData
                    text:modelData;checkable:true;checked:index===row.current
                    onTriggered:row.pick(index)
                }
            }
        }
    }
}
