import QtQuick
import QtQuick.Controls
import "Mac.js" as Mac

Button {
    id: button
    property bool primary: false
    property bool flatStyle: false
    property string hint: ""
    property string iconName: ""
    property int iconSize: 16
    property color tint: primary ? uiTheme.onText : (checked || hovered) ? uiTheme.text : uiTheme.textDim
    implicitWidth: iconName && text ? Math.max(26, iconSize + 5 + label.implicitWidth + 16)
                 : iconName ? 28
                 : Math.max(26, label.implicitWidth + (primary ? 30 : 16))
    implicitHeight: 28
    padding:0
    focusPolicy: Qt.NoFocus
    opacity: enabled ? 1 : 0.36
    Accessible.name: hint || text
    contentItem: Item {
        Row {
            anchors.centerIn: parent
            spacing: button.iconName && button.text ? 5 : 0
            Glyph {
                anchors.verticalCenter: parent.verticalCenter
                width: button.iconName ? button.iconSize : 0
                height: width
                visible: !!button.iconName; symbol: button.iconName; ink: button.tint
            }
            Text {
                id: label
                anchors.verticalCenter: parent.verticalCenter
                visible: button.text.length > 0
                text: button.text; color: button.tint
                font.pixelSize: 12; font.weight: Font.DemiBold
            }
        }
    }
    background: Rectangle {
        radius:button.primary ? height/2 : 6
        color:button.primary ? (button.hovered ? "#ddd" : uiTheme.text)
              : button.down ? uiTheme.control : button.hovered ? uiTheme.buttonHover
              : button.flatStyle ? "transparent" : uiTheme.field
        border.width:button.checked && !button.flatStyle ? 1:0; border.color:"#32ffffff"
    }
    ToolTip.visible: hovered && hint.length > 0
    ToolTip.delay: 500
    ToolTip.text: hint
}
