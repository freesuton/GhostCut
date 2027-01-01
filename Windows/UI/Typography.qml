import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

ColumnLayout {
    id:panel
    required property var appRoot
    required property var titleClip
    required property bool captions
    readonly property var style:captions?(editor.captionTrack.style||{}):(titleClip?.title||{})
    readonly property var block:appRoot.caption
    readonly property string content:captions?(block?.text||""):(style.string||"")
    readonly property string identity:captions?(block?.key||"track"):"title"+(titleClip?.id??-1)
    readonly property bool editable:captions?!!block:!!titleClip?.isTitle
    readonly property real defaultX:style.align==="left"?.07:style.align==="right"?.93:.5
    spacing:10
    function set(key,value) {
        const patch={}
        patch[key]=value
        if(captions)editor.setCaptionStyle(patch)
        else if(titleClip?.isTitle) {
            appRoot.motionLive=true
            editor.setTitle(titleClip.id,patch)
            if(!editor.preparing)appRoot.motionLive=false
        }
    }
    function colorOf(o,fallback) {return o?Qt.rgba(o.r,o.g,o.b,o.a??1):fallback}
    component LabelItem:Text {
        font.pixelSize:12;color:uiTheme.text;Layout.fillWidth:true
    }
    component Header:Text {
        property bool defaultExpanded:true
        readonly property string foldKey:"type/"+title
        property bool expanded:workspace.windowLayout.read(foldKey,defaultExpanded)
        property string title
        text:(expanded?"⌄  ":"›  ")+title.toUpperCase()
        color:uiTheme.textFaint;font.pixelSize:10;font.letterSpacing:1.4;font.bold:true
        Layout.fillWidth:true;Layout.topMargin:6
        MouseArea {anchors.fill:parent;onClicked:{parent.expanded=!parent.expanded;workspace.windowLayout.write(parent.foldKey,parent.expanded)}}
    }
    component Segments:RowLayout {
        id:segments
        required property string label
        required property var options
        required property int current
        signal pick(int choice)
        Layout.fillWidth:true
        LabelItem {text:segments.label}
        Row {
            spacing:2
            Repeater {
                model:segments.options
                Tool {
                    required property int index;required property string modelData
                    width:Math.floor(150/segments.options.length)-2;height:25;text:modelData
                    checked:index===segments.current;tint:checked?uiTheme.text:uiTheme.textDim
                    onClicked:segments.pick(index)
                }
            }
        }
    }
    component ValueRow:RowLayout {
        id:row
        required property string label
        required property real amount
        required property real low
        required property real high
        property real step:1
        property string suffix:""
        signal change(real amount)
        Layout.fillWidth:true;spacing:6
        LabelItem {text:row.label;Layout.preferredWidth:68;Layout.fillWidth:false}
        Slider {
            id:slider;Layout.fillWidth:true;implicitWidth:75;implicitHeight:24;focusPolicy:Qt.NoFocus
            from:row.low;to:row.high;stepSize:row.step;value:row.amount
            onPressedChanged:if(!pressed)row.change(value)
            background:Rectangle {
                x:slider.leftPadding;y:slider.height/2-1;width:slider.availableWidth;height:2;color:uiTheme.control
                Rectangle {width:parent.width*slider.visualPosition;height:2;color:uiTheme.text}
            }
            handle:Rectangle {
                x:slider.leftPadding+slider.visualPosition*(slider.availableWidth-width);y:slider.height/2-6
                width:12;height:12;radius:6;color:uiTheme.text
            }
        }
        TextField {
            Layout.preferredWidth:62;implicitHeight:26;selectByMouse:true
            font.pixelSize:12;color:uiTheme.text;horizontalAlignment:Text.AlignHCenter
            function shown(){return Number((slider.pressed?slider.value:row.amount).toFixed(1))+row.suffix}
            text:shown()
            background:Rectangle {radius:6;color:uiTheme.field}
            onAccepted:panel.forceActiveFocus()
            onEditingFinished:{
                let v=parseFloat(text)
                if(isFinite(v))row.change(Math.max(row.low,Math.min(row.high,v)))
                text=Qt.binding(()=>shown())
            }
        }
    }
    ColorDialog {
        id:picker;property string field
        onAccepted:panel.set(field,selectedColor)
    }
    component Swatch:RowLayout {
        id:swatch
        required property string label
        required property string field
        required property color ink
        property string option:""
        property bool on:true
        Layout.fillWidth:true
        LabelItem {text:swatch.label}
        Tool {
            visible:!!swatch.option;height:23;text:swatch.on?"On":"Off";checked:swatch.on
            onClicked:panel.set(swatch.option,!swatch.on)
        }
        Rectangle {
            width:48;height:22;color:swatch.ink;radius:5;border.width:1;border.color:uiTheme.outline
            MouseArea {
                anchors.fill:parent
                onClicked:{picker.field=swatch.field;picker.selectedColor=swatch.ink;picker.open()}
            }
        }
    }
    Header {id:textHeader;title:panel.captions?"Caption":"Text";visible:panel.editable}
    ScrollView {
        visible:panel.editable && textHeader.expanded
        Layout.fillWidth:true;Layout.preferredHeight:72
        ScrollBar.horizontal.policy:ScrollBar.AlwaysOff
        TextArea {
            id:entry;objectName:"titleText"
            font.pixelSize:13;color:uiTheme.text;wrapMode:TextEdit.Wrap
            textFormat:TextEdit.PlainText;selectByMouse:true;padding:10
            background:Rectangle {radius:8;color:uiTheme.field}
            // The input method owns preedit and cursor selection. Do not bind
            // the whole document back into the active text editor on each keystroke.
            property bool loading:false
            property string editingKey:""
            function sync() {
                if (inputMethodComposing || (activeFocus && editingKey===panel.identity))return
                loading=true;editingKey=panel.identity
                if(text!==panel.content)text=panel.content
                loading=false
            }
            function commit() {
                if(loading || inputMethodComposing || editingKey!==panel.identity || !panel.editable || text===panel.content)return
                if(!panel.captions)panel.set("string",text)
                else if(!activeFocus)editor.setCaptionText(editingKey,text)
            }
            Component.onCompleted:sync()
            Connections {
                target:panel
                function onIdentityChanged(){entry.sync()}
                function onContentChanged(){entry.sync()}
            }
            onTextChanged:if(activeFocus)commit()
            onInputMethodComposingChanged:if(!inputMethodComposing)Qt.callLater(commit)
            onActiveFocusChanged:if(!activeFocus){commit();sync()}
            Keys.onEscapePressed:panel.forceActiveFocus()
            Keys.onPressed:e=>{if(!inputMethodComposing && e.key===Qt.Key_Return && (e.modifiers&Qt.ControlModifier)){e.accepted=true;panel.forceActiveFocus()}}
        }
    }
    LabelItem {
        visible:panel.captions && panel.editable;font.pixelSize:11;color:uiTheme.textDim;wrapMode:Text.Wrap
        text:"Ctrl+Enter applies corrections wherever this clip is used."
    }
    Header {id:styleHeader;visible:panel.captions;title:"Style"}
    ColumnLayout {
        visible:panel.captions?styleHeader.expanded:textHeader.expanded
        Layout.fillWidth:true;spacing:8
        RowLayout {
            Layout.fillWidth:true
            LabelItem {text:"Font"}
            Tool {
                Layout.preferredWidth:185;objectName:"fontPicker";text:panel.style.fontName||"System"
                contentItem:Text {
                    text:parent.text;color:uiTheme.text;verticalAlignment:Text.AlignVCenter;elide:Text.ElideRight;leftPadding:9;rightPadding:24;font.pixelSize:12
                }
                Text {anchors.right:parent.right;anchors.rightMargin:9;anchors.verticalCenter:parent.verticalCenter;color:uiTheme.textDim;text:"⌄"}
                onClicked:{families.open();search.clear();search.forceActiveFocus()}
                Popup {
                    id:families;width:245;height:268;x:parent.width-width;y:28;padding:8
                    background:Rectangle {radius:9;color:uiTheme.sheet;border.color:uiTheme.outline}
                    ColumnLayout {
                        anchors.fill:parent
                        TextField {id:search;placeholderText:"Search fonts";Layout.fillWidth:true;selectByMouse:true}
                        ListView {
                            id:list;clip:true;Layout.fillWidth:true;Layout.fillHeight:true
                            property var all:families.visible?["System"].concat(Qt.fontFamilies()):[]
                            model:all.filter(f=>f.toLowerCase().includes(search.text.toLowerCase()))
                            ScrollBar.vertical:ScrollBar {}
                            delegate:ItemDelegate {
                                required property string modelData
                                width:list.width;height:28;text:modelData;font.family:modelData==="System"?panel.appRoot.font.family:modelData
                                onClicked:{panel.set("fontName",modelData==="System"?"":modelData);families.close()}
                            }
                        }
                    }
                }
            }
        }
        Segments {label:"Weight";options:["Regular","Bold"];current:panel.style.bold===false?0:1;onPick:i=>panel.set("bold",i===1)}
        ValueRow {label:"Size";amount:panel.style.size||110;low:panel.captions?28:12;high:panel.captions?400:600;onChange:v=>panel.set("size",Math.round(v))}
        ValueRow {label:"Tracking";amount:panel.style.tracking||0;low:-50;high:100;step:.5;suffix:"%";onChange:v=>panel.set("tracking",v)}
        Segments {
            visible:panel.captions;label:"Align";options:["Left","Center","Right"]
            current:panel.style.align==="left"?0:panel.style.align==="right"?2:1
            onPick:i=>editor.setCaptionStyle({align:["left","center","right"][i],x:[.07,.5,.93][i]})
        }
        Segments {visible:panel.captions;label:"Words";options:["Together","As said"];current:panel.style.reveal?1:0;onPick:i=>panel.set("reveal",i===1)}
        Swatch {
            label:panel.captions?"Text":"Color";field:panel.captions?"textColor":"color"
            ink:panel.colorOf(panel.captions?panel.style.textColor:panel.style.color,"white")
        }
        Swatch {
            visible:panel.captions;label:"Word highlight";field:"highlightColor";option:"highlight"
            ink:panel.colorOf(panel.style.highlightColor,"#ffd640");on:!!panel.style.highlight
        }
        Swatch {
            visible:panel.captions;label:"Outline";field:"outlineColor";option:"outline"
            ink:panel.colorOf(panel.style.outlineColor,"black");on:!!panel.style.outline
        }
    }
    Header {id:edge;visible:!panel.captions;title:"Outline";defaultExpanded:false}
    ColumnLayout {
        Layout.fillWidth:true;visible:edge.visible && edge.expanded
        Swatch {label:"Color";field:"outline.color";ink:panel.colorOf(panel.style.outline?.color,"black");option:"outline.on";on:!!panel.style.outline?.on}
        ValueRow {label:"Width";amount:panel.style.outline?.width??6;low:0;high:40;onChange:v=>panel.set("outline.width",v)}
    }
    Header {id:shade;title:"Shadow";defaultExpanded:false}
    ColumnLayout {
        Layout.fillWidth:true;visible:shade.expanded
        Swatch {label:"Color";field:"shadow.color";ink:panel.colorOf(panel.style.shadow?.color,"black");option:"shadow.on";on:!!panel.style.shadow?.on}
        ValueRow {label:"Opacity";amount:(panel.style.shadow?.opacity??.6)*100;low:0;high:100;suffix:"%";onChange:v=>panel.set("shadow.opacity",v/100)}
        ValueRow {label:"Blur";amount:panel.style.shadow?.blur??14;low:0;high:100;onChange:v=>panel.set("shadow.blur",v)}
        ValueRow {label:"Distance";amount:panel.style.shadow?.distance??5;low:0;high:100;onChange:v=>panel.set("shadow.distance",v)}
        ValueRow {label:"Angle";amount:panel.style.shadow?.angle??180;low:0;high:360;onChange:v=>panel.set("shadow.angle",v)}
    }
    Header {id:position;title:"Transform";defaultExpanded:false}
    ColumnLayout {
        Layout.fillWidth:true;visible:position.expanded
        ValueRow {label:"X";amount:(panel.style.x??panel.defaultX)*100;low:0;high:100;suffix:"%";onChange:v=>panel.set("x",v/100)}
        ValueRow {label:"Y";amount:(panel.style.y??.5)*100;low:panel.captions?10:0;high:panel.captions?95:100;suffix:"%";onChange:v=>panel.set("y",v/100)}
    }
}
