import GhostCut 1.0
import "Mac.js" as Mac
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import QtQuick.Window

ApplicationWindow {
    id: root
    title: (tab.name||"Untitled")+" — GhostCut"
    readonly property var uiTheme:Mac.palettes[workspace.theme==="auto"?(Qt.styleHints.colorScheme===Qt.Light?"light":"dark"):workspace.theme]||Mac.palettes.dark
    visible: false
    width: 1380; height: 860
    minimumWidth: 1024; minimumHeight: 680
    color: uiTheme.bg
    palette.window: uiTheme.sheet
    palette.windowText: uiTheme.text
    palette.text: uiTheme.text
    palette.buttonText: uiTheme.text
    palette.highlight: "#aa4229"
    palette.button: uiTheme.button
    palette.base: uiTheme.field
    font.pixelSize: 13

    Component.onCompleted: {
        workspace.agents.attachView(root)
        workspace.windowLayout.attach(root)
    }
    function agentView(name, fields) {
        if (name==="set_shortcut") {
            if (fields.action==="all" && fields.shortcut==="default") {
                workspace.bind("","")
                settings.recording="";settings.message=""
            } else {
                if (!Object.keys(Mac.keys).includes(fields.action)) return {error:"Unknown shortcut action"}
                settings.apply(fields.action,fields.shortcut)
                if (settings.message) return {error:settings.message}
            }
        }
        if (name==="set_editor_view") {
            if (fields.source_time!==undefined && (fields.assetIndex??(fields.show_sequence?-1:root.assetIndex))<0)
                return {error:"Choose a library asset first"}
            if (fields.navigate==="previous_edit") root.jump(false)
            if (fields.navigate==="next_edit") root.jump(true)
            if (fields.navigate==="previous_frame") root.seek(root.frame-1)
            if (fields.navigate==="next_frame") root.seek(root.frame+1)
            if (fields.navigate==="start") root.seek(0)
            if (fields.navigate==="end") root.seek(editor.duration)
            if (fields.navigate==="reveal_selected") root.revealSelected()
            if (fields.panel==="settings") settings.open()
            if (fields.panel==="magic") magicPanel.open()
            if (fields.panel==="export" && editor.duration && !editor.restricted) root.chooseOutput()
            if (fields.show_sequence) {root.assetIndex=-1;root.hoverIndex=-1}
            if (fields.assetIndex!==undefined) {root.hoverIndex=-1;root.openAsset(fields.assetIndex)}
            if (fields.source_time!==undefined) {
                if (root.assetIndex<0) return {error:"Choose a library asset first"}
                root.sourceTime=Math.max(0,Math.min((editor.assets[root.assetIndex]?.frames||1)-1,Math.round(fields.source_time*editor.fps)))
            }
            for (const key of ["zoom","loop","snap","strip","sticky","skim","blade"])
                if (fields[key]!==undefined) root[key]=fields[key]
            if (fields.audio!==undefined) root.audioScrub=fields.audio
            if (fields.fullscreen!==undefined && root.full!==fields.fullscreen) root.toggleFull()
            if (fields.folder!==undefined) root.browse(fields.folder)
            if (fields.query!==undefined) query.text=fields.query
            if (fields.fit_timeline) timeline.fit()
            if (["scale","left","top","rows"].some(key=>fields[key]!==undefined))
                timeline.restoreView(Object.assign({},timeline.rememberView(),fields))
        }
        let bindings={}
        for (const key of Object.keys(Mac.keys)) bindings[key]=root.keys(key)
        return Object.assign(timeline.rememberView(),{zoom:root.zoom,loop:root.loop,snap:root.snap,strip:root.strip,
            sticky:root.sticky,skim:root.skim,audio:root.audioScrub,blade:root.blade,fullscreen:root.full,
            preview:Object.assign({},editor.previewInfo,{direct:player.direct,gpu_scene:screen.GraphicsInfo.api!==GraphicsInfo.Software}),
            playing:root.playing,source_index:root.assetIndex,source_time:root.sourceTime/editor.fps,
            folder:root.folder,query:query.text,shortcuts:bindings})
    }

    property var motionDraft:null
    property bool motionLive:false
    function clearDraft() {motionDraft=null;motionLive=false}
    function adjust(patch,commit) {
        if (editor.restricted) return
        if (playing) player.pause()
        assetIndex=-1;hoverIndex=-1
        motionLive=true
        if (commit) {
            editor.applyTransform(patch)
            motionDraft=null
            if (!editor.preparing || player.direct) motionLive=false
        } else motionDraft=patch
    }
    property string captionKey:""
    readonly property var caption:captionKey?editor.captions.find(c=>c.key===captionKey):null
    function selectCaption(c) {
        contentItem.forceActiveFocus()
        editor.select(-1,false)
        captionKey=c.key
        seek(c.start)
    }
    function addText() {
        contentItem.forceActiveFocus()
        const at=editor.addTitle(frame)
        if(at>=0) seek(at)
    }
    function captionAction() {
        contentItem.forceActiveFocus()
        if(editor.transcribing)editor.cancelSpeech()
        else editor.toggleCaptions()
    }
    readonly property string captionLabel:editor.transcribing?"Cancel Caption Analysis":editor.allCaptioned?"Remove Captions":"Add Captions"
    property int assetIndex:-1
    property int hoverIndex:-1
    property int hoverTime:0
    property int sourceTime:0
    property int frame:0
    onFrameChanged: workspace.agents.setFrame(frame)
    MagicPanel {id:magicPanel;onPreviewStarted:{player.pause();sourcePlayer.pause()}}
    Dialog {
        id:downloadPrompt;modal:true;anchors.centerIn:Overlay.overlay
        width:500;title:"Download audio?"
        standardButtons:Dialog.Yes | Dialog.No
        onAccepted:workspace.agents.answerDownload(true)
        onRejected:workspace.agents.answerDownload(false)
        contentItem:Text {
            id:downloadDetails;color:uiTheme.text;textFormat:Text.PlainText
            wrapMode:Text.WrapAnywhere;font.pixelSize:13
            maximumLineCount:18;elide:Text.ElideRight
        }
        Connections {
            target:workspace.agents
            function onDownloadRequested(client,url,source,licence) {
                downloadDetails.text=client+" wants to download audio into Downloaded Music.\n\n"+url+"\n\nSource  "+source+"\n\nLicence  "+licence
                downloadPrompt.open()
            }
            function onDownloadClosed(){downloadPrompt.close()}
        }
    }
    Connections {
        target:workspace.agents
        function onPlayback(action,at) {
            if (action==="seek") root.seek(at)
            else if (action==="pause") player.pause()
            else if (!root.playing) {
                root.seek(root.frame>=editor.duration-1?0:root.frame)
                player.play()
            }
        }
    }
    property int zoom:100
    property bool loop:false
    property bool full:false
    property int previousVisibility:Window.Windowed
    property bool snap:true
    property bool strip:true
    property bool sticky:false
    property bool skim:false
    property bool audioScrub:false
    property bool blade:false
    property string trackSelect:""
    onBladeChanged:if(blade) trackSelect=""
    onTrackSelectChanged:if(trackSelect) blade=false
    readonly property bool directPlayingSource:player.direct
    readonly property bool playing:player.playbackState===MediaPlayer.PlayingState
    readonly property int shownIndex:playing?-1:hoverIndex>=0?hoverIndex:assetIndex
    readonly property var asset:editor.assets[shownIndex]||null
    readonly property bool sourceMode:!!asset && !asset.removed && !asset.missing && asset.video
    readonly property bool typing:!!activeFocusItem && (activeFocusItem instanceof TextInput || activeFocusItem instanceof TextEdit)
    readonly property real aspect:editor.frameWidth/editor.frameHeight
    function toggleFull() {
        if (!full) { previousVisibility=visibility; full=true; showFullScreen() }
        else {full=false; visibility=previousVisibility}
    }
    function jump(forward) {
        let at=forward?editor.duration:0
        for (const c of editor.clips) for (const t of [c.start,c.start+c.length]) {
            if (forward && t>frame) at=Math.min(at,t)
            if (!forward && t<frame) at=Math.max(at,t)
        }
        seek(at)
    }
    // Integer milliseconds must land inside the requested frame in both viewers.
    readonly property int directOffsetMs:player.direct?(editor.previewInfo.direct_in_ms||0):0
    readonly property int directInFrames:player.direct?(editor.previewInfo.direct_in_frames||0):0
    function framePosition(f) {
        return directOffsetMs+Math.ceil(Math.max(0,Math.min(f,editor.duration-1))*1000/editor.fps)
    }
    function scrub(f,hear) {
        const ms=framePosition(f)
        if (player.seekable) player.position=ms
        if (audioScrub && hear && editor.duration) {
            snippet.position=ms; snippet.play(); stopAudio.restart()
        }
    }
    property bool allowExit: false
    function tc(f) {
        const pad = n => String(Math.floor(n)).padStart(2,"0")
        const s=f/editor.fps
        if (workspace.simpleTime) {
            const h=Math.round(100*s)
            return Math.floor(h/6000)+":"+pad(h/100%60)+"."+pad(h%100)
        }
        const rate=Math.round(editor.fps)
        return pad(f/rate/3600)+":"+pad(f/rate/60%60)+":"+pad(f/rate%60)+":"+pad(f%rate)
    }
    function seek(f,hear=false) {
        player.resumeAfterEdit=false
        if (playing) player.pause()
        assetIndex=-1;hoverIndex=-1
        frame=Math.max(0,Math.min(editor.duration,Math.round(f)))
        scrub(frame,hear)
    }
    function reveal(index) {
        browse(editor.folderFor(index));assetIndex=index
        Qt.callLater(()=>bin.positionViewAtIndex(bin.matches.findIndex(m=>m.index===index),GridView.Contain))
    }
    function findEntry(entry) {
        if(entry.index>=0) locate(entry.index)
        else {locatingFolder=entry.path;findFolder.open()}
    }
    function promptNewFolder(parentFolder, moveAssets) {
        if (editor.restricted) return
        folderDialog.mode="create"
        folderDialog.targetFolder=parentFolder||""
        folderDialog.moveAssets=moveAssets||[]
        folderDialog.title=(folderDialog.moveAssets.length>0)?"New Folder with Selection":"New Folder"
        folderNameField.text=editor.nextFolderName(folderDialog.targetFolder)
        folderDialog.open()
        folderNameField.forceActiveFocus()
        folderNameField.selectAll()
    }
    function promptRenameFolder(folderPath, currentName) {
        if (editor.restricted || !folderPath) return
        folderDialog.mode="rename"
        folderDialog.targetFolder=folderPath
        folderDialog.moveAssets=[]
        folderDialog.title="Rename Folder"
        folderNameField.text=currentName||editor.folderName(folderPath)
        folderDialog.open()
        folderNameField.forceActiveFocus()
        folderNameField.selectAll()
    }
    Dialog {
        id:folderDialog;objectName:"folderNameDialog";anchors.centerIn:Overlay.overlay;modal:true;width:320
        property string mode:"create"
        property string targetFolder:""
        property var moveAssets:[]
        title:"New Folder"
        contentItem:TextField {
            id:folderNameField;objectName:"folderNameField"
            selectByMouse:true;placeholderText:"Folder Name"
            color:uiTheme.text;placeholderTextColor:uiTheme.textFaint
            background:Rectangle {radius:6;color:uiTheme.field;border.color:uiTheme.accent}
            onAccepted:folderDialog.accept()
        }
        onAccepted:{
            const n=folderNameField.text.trim()
            if (!n) return
            if (mode==="create") editor.createFolder(n,targetFolder,moveAssets)
            else if (mode==="rename") editor.renameFolder(targetFolder,n)
        }
        footer:DialogButtonBox {
            Tool {text:"Cancel";onClicked:folderDialog.reject()}
            Tool {objectName:"folderConfirmButton";text:folderDialog.mode==="rename"?"Rename":"Create";primary:true;onClicked:folderDialog.accept()}
        }
    }
    Menu {
        id:libraryMenu;objectName:"libraryMenu"
        MenuItem {
            text:"New Folder…"
            enabled:!editor.restricted && (root.folder==="" || root.folder.startsWith("bin:"))
            onTriggered:root.promptNewFolder(root.folder,[])
        }
        MenuSeparator {}
        MenuItem {text:"Import Media…";enabled:!editor.restricted;onTriggered:picker.open()}
        MenuItem {text:"Import Folder…";enabled:!editor.restricted;onTriggered:{root.locatingFolder="";findFolder.open()}}
    }
    Menu {
        id:assetMenu
        property var entry:({})
        property var moveTargets:[]
        readonly property bool isVirtualDir:assetMenu.entry.index===-1 && !!assetMenu.entry.virtual
        readonly property bool isDiskDir:assetMenu.entry.index===-1 && !assetMenu.entry.virtual
        function openFor(item) {
            entry=item
            const all=editor.virtualFolders()
            if (item.index===-1 && item.virtual) {
                const byPath={}
                for (const b of all) byPath[b.path]=b
                const isDesc=p=>{
                    const seen={}
                    let cur=p
                    while (cur && !seen[cur]) {
                        if (cur===item.path) return true
                        seen[cur]=true
                        cur=byPath[cur]?.parent||""
                    }
                    return false
                }
                moveTargets=all.filter(b=>!isDesc(b.path))
            } else {
                moveTargets=all
            }
            popup()
        }
        MenuItem {text:"Locate…";visible:!!assetMenu.entry.missing;height:visible?implicitHeight:0;onTriggered:root.findEntry(assetMenu.entry)}
        MenuItem {text:"Open";visible:assetMenu.entry.index===-1 && !assetMenu.entry.missing;height:visible?implicitHeight:0;onTriggered:root.browse(assetMenu.entry.path)}
        MenuItem {
            text:"New Subfolder…";visible:assetMenu.isVirtualDir && !editor.restricted;height:visible?implicitHeight:0
            onTriggered:root.promptNewFolder(assetMenu.entry.path,[])
        }
        MenuItem {
            text:"Rename…";visible:assetMenu.isVirtualDir && !editor.restricted;height:visible?implicitHeight:0
            onTriggered:root.promptRenameFolder(assetMenu.entry.path,assetMenu.entry.name)
        }
        Menu {
            id:moveFolderMenu;title:"Move to Folder"
            enabled:!editor.restricted && (assetMenu.entry.index>=0 || assetMenu.isVirtualDir)
            MenuItem {
                text:"Media (Top Level)"
                visible:assetMenu.entry.index>=0 ? editor.folderFor(assetMenu.entry.index).startsWith("bin:")
                        : (assetMenu.isVirtualDir && editor.parentFolder(assetMenu.entry.path)!=="")
                height:visible?implicitHeight:0
                onTriggered:{
                    if (assetMenu.entry.index>=0) editor.moveMediaToFolder(assetMenu.entry.index,"")
                    else editor.moveFolderToFolder(assetMenu.entry.path,"")
                }
            }
            Instantiator {
                model:assetMenu.moveTargets
                delegate:MenuItem {
                    required property var modelData
                    text:modelData.label
                    enabled:assetMenu.entry.index>=0
                        ? editor.folderFor(assetMenu.entry.index)!==modelData.path
                        : editor.parentFolder(assetMenu.entry.path)!==modelData.path
                    onTriggered:{
                        if (assetMenu.entry.index>=0) editor.moveMediaToFolder(assetMenu.entry.index,modelData.path)
                        else editor.moveFolderToFolder(assetMenu.entry.path,modelData.path)
                    }
                }
                onObjectAdded:(index,obj)=>moveFolderMenu.insertItem(index+1,obj)
                onObjectRemoved:(index,obj)=>moveFolderMenu.removeItem(obj)
            }
            MenuSeparator {visible:assetMenu.entry.index>=0;height:visible?implicitHeight:0}
            MenuItem {
                text:"New Folder with Selection…"
                visible:assetMenu.entry.index>=0;height:visible?implicitHeight:0
                onTriggered:root.promptNewFolder(root.folder.startsWith("bin:")?root.folder:"", [assetMenu.entry.index])
            }
        }
        MenuItem {
            text:"Reload Folder from Disk";visible:assetMenu.isDiskDir && !editor.restricted;height:visible?implicitHeight:0
            onTriggered:editor.reloadFolder(assetMenu.entry.path)
        }
        MenuItem {
            text:assetMenu.entry.index===-1?"Delete Folder":"Delete"
            enabled:!editor.restricted && !editor.importing
            onTriggered:{
                const v=assetMenu.entry
                removeDialog.entry=v
                removeDialog.used=editor.usage(v.index,v.path||"")
                if(removeDialog.used)removeDialog.open()
                else removeDialog.remove()
            }
        }
    }
    Dialog {
        id:removeDialog;anchors.centerIn:Overlay.overlay;modal:true;width:440
        property var entry:({})
        property int used:0
        title:"Delete “"+(entry.name||"")+"”?"
        function remove(){
            root.assetIndex=-1;root.hoverIndex=-1
            editor.removeMedia(entry.index,entry.path||"")
            root.seek(root.frame)
        }
        contentItem:Label {text:removeDialog.used+" timeline clip(s) will also be removed. The files stay on disk. Undo brings everything back.";wrapMode:Text.Wrap;padding:14}
        footer:DialogButtonBox {
            Tool {text:"Cancel";onClicked:removeDialog.close()}
            Tool {text:"Delete";primary:true;onClicked:{removeDialog.close();removeDialog.remove()}}
        }
    }
    function openAsset(i) {
        if (playing) player.pause()
        editor.select(-1,false)
        assetIndex=i
        sourceTime=0
    }
    function place(i,f,lane,tolerance,gate=-1) {
        if (editor.add(i,f,lane,tolerance,gate)) seek(frame)
    }
    function command(name) {
        if (editor.restricted) return
        if (name==="Delete" && caption) {editor.setCaptionText(captionKey,"");captionKey="";return}
        if (name!=="Marker" && playing) player.pause()
        assetIndex=-1; hoverIndex=-1
        editor.action(name,frame)
        frame=Math.min(frame,editor.duration)
    }
    readonly property int loopStart:editor.rangeIn>=0 && editor.rangeIn<editor.duration?editor.rangeIn:0
    readonly property int loopEnd:editor.rangeOut>loopStart?Math.min(editor.rangeOut,editor.duration):editor.duration
    function ripple(head) {
        const wasPlaying=playing
        player.pause()
        const at=editor.ripple(frame,head)
        if (at>=0) {seek(at);player.resumeAfterEdit=wasPlaying && editor.duration>0}
        else if (wasPlaying) player.play()
    }
    function paste() {
        const at=workspace.pasteClips(frame)
        if (at>=0) seek(at)
    }
    function revealSelected() {
        const c=editor.clips.find(c=>c.selected)
        if (c && !c.isTitle) reveal(c.asset)
    }
    function play() {
        if (!player.source.toString().length) return
        if (playing) player.pause()
        else {
            if (loop && (frame<loopStart || frame>=loopEnd-1)) seek(loopStart)
            else seek(workspace.playFromSkimmer && skim && timeline.skimAt>=0?timeline.skimAt:frame>=editor.duration-1?0:frame)
            player.play()
        }
    }
    property string folder:""
    property int locating:-1
    property string locatingFolder:""
    readonly property var tab:workspace.tabs[workspace.active]||{}
    function upFolder() {
        folder=workspace.editor.parentFolder(folder)
        query.clear()
    }
    function browse(path) {folder=path;query.clear();bin.positionViewAtBeginning();library.forceActiveFocus()}
    function locate(index) {locating=index;findFile.open()}
    function cycle(step) {workspace.select((workspace.active+step+workspace.tabs.length)%workspace.tabs.length)}
    onClosing:event=>{if (!allowExit) {event.accepted=false;workspace.quit()}}
    Connections {
        target:workspace
        function onProblem(reason) {warning.message=reason;warning.open()}
        function onNeedPath() {saveProject.open()}
        function onReadyToQuit() {root.allowExit=true;Qt.callLater(()=>root.close())}
        function onMissingMedia(){Qt.callLater(root.offerLocate)}
        function onAskSave() {quitDialog.open()}
        function onAskAgentClose(title) {agentClose.title="Close “"+title+"”?";agentClose.open()}
        function onSwitching() {
            root.captionKey="";root.clearDraft();player.resumeAfterEdit=false;player.pause();snippet.stop();matchBox.close()
            const v=timeline.rememberView()
            Object.assign(v,{frame:root.frame,folder:root.folder,query:query.text,zoom:root.zoom,asset:root.assetIndex,
                source:root.sourceTime,blade:root.blade,loop:root.loop,snap:root.snap,strip:root.strip,
                skim:root.skim,sticky:root.sticky,audio:root.audioScrub})
            workspace.rememberView(v)
            root.assetIndex=-1;root.hoverIndex=-1;ghost.Drag.cancel();timeline.proposed=[]
            root.folder="";query.clear();root.contentItem.forceActiveFocus()
        }
        function onSwitched() {
            const v=workspace.view()
            root.frame=v.frame||0;root.folder=v.folder||"";query.text=v.query||"";root.zoom=v.zoom||100
            root.assetIndex=v.asset??-1;root.sourceTime=v.source||0;root.blade=!!v.blade;root.trackSelect="";root.loop=!!v.loop
            root.snap=v.snap??true;root.strip=v.strip??true;root.skim=!!v.skim;root.sticky=!!v.sticky;root.audioScrub=!!v.audio
            Qt.callLater(root.restoreTimeline)
            Qt.callLater(root.checkMatch)
        }
    }
    Dialog {
        id:agentClose;anchors.centerIn:Overlay.overlay;modal:true;width:390
        contentItem:Label {text:"Agents bound to this project will lose access.";wrapMode:Text.Wrap;padding:14}
        onRejected:workspace.answerAgentClose(false)
        onAccepted:workspace.answerAgentClose(true)
        footer:DialogButtonBox {
            Tool {text:"Cancel";onClicked:agentClose.reject()}
            Tool {objectName:"confirmAgentClose";text:"Close Project";onClicked:agentClose.accept()}
        }
    }
    function offerLocate() {
        const missing=editor.assets.filter(a=>a.missing && !a.removed)
        if(!missing.length)return
        const folder=editor.contents("","").find(f=>f.path && f.missing && f.count>0)
        offline.entry=folder||{index:editor.assets.findIndex(a=>a.missing && !a.removed)}
        offline.title=folder?"The folder “"+folder.name+"” is missing":missing.length+" media file"+(missing.length===1?" is":"s are")+" missing"
        offline.message=folder?"Locate the folder to reconnect all "+folder.count+" items.":missing.slice(0,6).map(a=>a.name).join("\n")+"\n\nLocate one and any others in the same folder are found too."
        offline.open()
    }
    Dialog {
        id:offline;anchors.centerIn:Overlay.overlay;modal:true;width:440
        property var entry:({})
        property string message
        contentItem:Label {text:offline.message;wrapMode:Text.Wrap;padding:14}
        footer:DialogButtonBox {
            Tool {text:"Not Now";onClicked:offline.close()}
            Tool {text:"Locate…";primary:true;onClicked:{offline.close();root.findEntry(offline.entry)}}
        }
    }
    function restoreTimeline(){timeline.restoreView(workspace.view())}
    Dialog {
        id:warning;anchors.centerIn:Overlay.overlay;modal:true;width:420;title:"GhostCut"
        property string message
        contentItem:Label {text:warning.message;wrapMode:Text.Wrap;padding:14}
        standardButtons:Dialog.Ok
    }
    Dialog {
        id:quitDialog;anchors.centerIn:Overlay.overlay;modal:true;width:430
        title:"Save changes to “"+root.tab.name+"”?"
        contentItem:Label {text:"Your changes will be lost if you don’t save them.";padding:14}
        onRejected:workspace.answer("cancel")
        footer:DialogButtonBox {
            Tool {text:"Don’t Save";onClicked:{quitDialog.close();workspace.answer("discard")}}
            Tool {text:"Cancel";onClicked:quitDialog.reject()}
            Tool {text:"Save";primary:true;onClicked:{quitDialog.close();workspace.answer("save")}}
        }
    }
    FileDialog {
        id:openProject;title:"Open Project";nameFilters:["GhostCut (*.ghostcut *.room *.cutplay)"]
        onAccepted:workspace.open(selectedFile)
    }
    FileDialog {
        id:saveProject;title:"Save Project As";fileMode:FileDialog.SaveFile
        defaultSuffix:"ghostcut";nameFilters:["GhostCut (*.ghostcut)"]
        onAccepted:workspace.save(selectedFile)
        onRejected:workspace.answer("cancel")
    }
    FileDialog {id:findFile;title:"Locate Missing Media";onAccepted:editor.locate(root.locating,selectedFile)}
    FolderDialog {
        id:findFolder;title:root.locatingFolder?"Locate Folder":"Import Folder"
        onAccepted:{
            if(root.locatingFolder) {editor.locateFolder(root.locatingFolder,selectedFolder);root.browse("")}
            else editor.importFolder(selectedFolder)
        }
    }
    SettingsPanel {id:settings}
    function openMagicSetup() {workspace.settingsPage="magic";settings.open()}
    Dialog {
        id:aboutDialog;objectName:"aboutDialog";anchors.centerIn:Overlay.overlay;modal:true;width:440;title:"About GhostCut"
        contentItem:ColumnLayout {
            spacing:10
            Label {
                text:"GhostCut";font.pixelSize:17;font.bold:true;color:uiTheme.text
                Layout.alignment:Qt.AlignHCenter
            }
            Label {
                objectName:"aboutVersionLabel"
                text:"Version "+workspace.updates.currentVersion+" (Windows x64)"
                font.pixelSize:12;color:uiTheme.textDim;Layout.alignment:Qt.AlignHCenter
            }
            Label {
                Layout.fillWidth:true;wrapMode:Text.Wrap;horizontalAlignment:Text.AlignHCenter
                font.pixelSize:11;color:uiTheme.textDim
                text:"Open-source video editor with local MCP automation.\nUses FFmpeg, Qt 6.8.3 (LGPL v3), OpenCV, whisper.cpp, ONNX Runtime, BandIt v2, CLIP and YuNet.\nSee NOTICE.txt and Licenses/ in the application folder for full third-party notices."
            }
            RowLayout {
                Layout.alignment:Qt.AlignHCenter;spacing:8
                Tool {text:"GitHub Releases";flatStyle:true;onClicked:workspace.updates.openReleases()}
                Tool {text:"Check for Updates…";flatStyle:true;onClicked:{aboutDialog.close();workspace.settingsPage="updates";settings.open();workspace.updates.check(true)}}
            }
        }
        standardButtons:Dialog.Ok
    }
    Dialog {
        id:updateDialog;objectName:"updateDialog";anchors.centerIn:Overlay.overlay;modal:true;width:460;title:"Update Available"
        contentItem:ColumnLayout {
            spacing:12
            Label {
                objectName:"updateDialogHeading"
                text:"A new version of GhostCut is available!"
                font.pixelSize:15;font.bold:true;color:uiTheme.text
                Layout.fillWidth:true;wrapMode:Text.Wrap
            }
            Label {
                objectName:"updateDialogSummary"
                text:workspace.updates.hasPatch && workspace.updates.patchSizeText
                    ?"GhostCut "+workspace.updates.availableVersion+" is now available — you have "+workspace.updates.currentVersion+". Incremental patch: "+workspace.updates.patchSizeText+"."
                    :"GhostCut "+workspace.updates.availableVersion+" is now available — you have "+workspace.updates.currentVersion+"."
                font.pixelSize:12;color:uiTheme.textDim
                Layout.fillWidth:true;wrapMode:Text.Wrap
            }
            Rectangle {
                visible:!!workspace.updates.releaseNotes
                Layout.fillWidth:true;implicitHeight:Math.min(140,updateNotesText.implicitHeight+20)
                radius:8;color:uiTheme.field;border.color:uiTheme.outline
                Label {
                    id:updateNotesText;anchors.fill:parent;anchors.margins:10
                    text:workspace.updates.releaseNotes;font.pixelSize:12;color:uiTheme.text
                    wrapMode:Text.Wrap;elide:Text.ElideRight;maximumLineCount:6
                }
            }
            ColumnLayout {
                visible:workspace.updates.installing || workspace.updates.readyToRestart || workspace.updates.status==="error"
                Layout.fillWidth:true;spacing:6
                ProgressBar {
                    visible:workspace.updates.installing
                    Layout.fillWidth:true;from:0;to:1;value:workspace.updates.progress
                }
                Label {
                    Layout.fillWidth:true;wrapMode:Text.Wrap;font.pixelSize:11
                    color:workspace.updates.status==="error"?"#e5735c":uiTheme.textDim
                    text:workspace.updates.message
                }
            }
            RowLayout {
                Layout.fillWidth:true;spacing:8
                Tool {
                    objectName:"skipUpdateButton";text:"Skip This Version";flatStyle:true
                    visible:!workspace.updates.installing
                    onClicked:{workspace.updates.skipAvailable();updateDialog.close()}
                }
                Tool {
                    objectName:"fullDownloadLink";text:"Full ZIP";flatStyle:true
                    visible:workspace.updates.hasPatch && !workspace.updates.installing
                    onClicked:{workspace.updates.openDownload();updateDialog.close()}
                }
                Item {Layout.fillWidth:true}
                Tool {
                    objectName:"laterUpdateButton"
                    text:workspace.updates.installing?"Cancel":"Remind Me Later"
                    onClicked:{
                        if (workspace.updates.installing) workspace.updates.cancelInstall()
                        else updateDialog.close()
                    }
                }
                Tool {
                    objectName:"installUpdateButton";primary:true
                    enabled:!workspace.updates.installing
                    text:workspace.updates.readyToRestart?"Restart & Install"
                        :workspace.updates.hasPatch?(workspace.updates.patchSizeText?"Install Update ("+workspace.updates.patchSizeText+")":"Install Update")
                        :"Download Update"
                    onClicked:{
                        if (workspace.updates.hasPatch || workspace.updates.readyToRestart) {
                            workspace.updates.installUpdate()
                        } else {
                            workspace.updates.openDownload()
                            updateDialog.close()
                        }
                    }
                }
            }
        }
    }
    Connections {
        target:workspace.updates
        function onPromptUpdate() {
            if (!updateDialog.opened) updateDialog.open()
        }
    }
    Menu {
        id:fileMenu
        MenuItem {text:"New Tab      "+root.hint("new");onTriggered:workspace.newTab()}
        MenuItem {text:"Open…      "+root.hint("open");onTriggered:openProject.open()}
        Menu {
            id:recentMenu;title:"Open Recent";enabled:workspace.recent.length>0
            Instantiator {
                model:workspace.recent
                delegate:MenuItem {
                    required property int index
                    required property string modelData
                    text:modelData.split("/").pop()
                    onTriggered:workspace.openRecent(index)
                }
                onObjectAdded:(index,obj)=>recentMenu.insertItem(index,obj)
                onObjectRemoved:(index,obj)=>recentMenu.removeItem(obj)
            }
            MenuSeparator {}
            MenuItem {text:"Clear Menu";onTriggered:workspace.clearRecent()}
        }
        MenuItem {text:"Close Tab      "+root.hint("closeTab");enabled:workspace.tabs.length>1||!root.tab.blank;onTriggered:workspace.closeTab(workspace.active)}
        MenuSeparator {}
        MenuItem {text:"Save      "+root.hint("save");onTriggered:workspace.save()}
        MenuItem {text:"Save As…      "+root.hint("saveAs");onTriggered:saveProject.open()}
        MenuSeparator {}
        MenuItem {text:"Import Media…      "+root.hint("importMedia");enabled:!editor.restricted;onTriggered:picker.open()}
        MenuItem {text:"Import Folder…";enabled:!editor.restricted;onTriggered:{root.locatingFolder="";findFolder.open()}}
        MenuItem {text:"Export…      "+root.hint("export");enabled:!editor.restricted && !editor.transcribing && editor.duration>0 && !editor.exporting;onTriggered:root.chooseOutput()}
        MenuSeparator {}
        MenuItem {text:"Settings…                 Ctrl+,";onTriggered:settings.open()}
        MenuItem {text:"Check for Updates…";onTriggered:{workspace.settingsPage="updates";settings.open();workspace.updates.check(true)}}
        MenuItem {text:"About GhostCut";onTriggered:aboutDialog.open()}
    }
    Key {action:"new";onActivated:workspace.newTab()}
    Key {action:"open";onActivated:openProject.open()}
    Key {action:"save";onActivated:workspace.save()}
    Key {action:"saveAs";onActivated:saveProject.open()}
    Key {action:"closeTab";onActivated:workspace.closeTab(workspace.active)}
    Key {action:"previousTab";onActivated:root.cycle(-1)}
    Key {action:"nextTab";onActivated:root.cycle(1)}
    Shortcut {enabled:root.keysEnabled;sequence:"Ctrl+,";onActivated:settings.open()}
    FileDialog {
        id:picker; fileMode:FileDialog.OpenFiles
        nameFilters:["Media (*.mp4 *.mov *.m4v *.mkv *.webm *.avi *.mp3 *.wav *.m4a *.aac *.flac *.ogg *.png *.jpg *.jpeg *.webp *.bmp)", "All files (*)"]
        onAccepted:workspace.handle(selectedFiles,root.folder)
    }
    function chooseOutput() {
        player.pause()
        exportPanel.present((editor.rangeIn>=0 || editor.rangeOut>=0) && loopEnd>loopStart && editor.rangeIn<editor.duration && editor.rangeOut!==0)
    }
    ExportPanel {id:exportPanel;appRoot:root}
    Connections {
        target:editor
        function onAssetsChanged() {
            if (root.folder && !editor.folderExists(root.folder)) root.folder=""
        }
        function onChanged() {
            if (root.frame>editor.duration) root.frame=editor.duration
            if (editor.selected || !editor.captionTrack.style) root.captionKey=""
        }
        function onRangeChangedForStabilization(count,outside) {
            reanalyze.outside=outside
            reanalyze.count=count
            reanalyze.open()
        }
        function onMatchOffered(){Qt.callLater(root.checkMatch)}
        function onRateChanged(before,after) {
            player.pause()
            root.frame=Math.round(root.frame*after/before)
            root.sourceTime=Math.round(root.sourceTime*after/before)
            root.hoverTime=Math.round(root.hoverTime*after/before)
            timeline.scaleX*=before/after
        }
        function onStatusChanged() {
            if (!editor.preparing && !root.motionDraft && !editor.preview.toString().length) root.motionLive=false
            if (!editor.preparing && !editor.exporting && editor.status && !editor.status.startsWith("Preview ready"))
                noticeTimer.restart()
            else noticeTimer.stop()
        }
    }
    Menu {
        id:editMenu
        MenuItem {text:"Undo      "+root.hint("undo");enabled:editor.canUndo;onTriggered:root.command("Undo")}
        MenuItem {text:"Redo      "+root.hint("redo");enabled:editor.canRedo;onTriggered:root.command("Redo")}
        MenuSeparator {}
        MenuItem {text:"Cut      Ctrl+X";enabled:editor.selected>0;onTriggered:workspace.copyClips(true)}
        MenuItem {text:"Copy      Ctrl+C";enabled:editor.selected>0;onTriggered:workspace.copyClips(false)}
        MenuItem {text:"Paste      Ctrl+V";onTriggered:root.paste()}
        MenuItem {text:"Duplicate      "+root.hint("duplicate");enabled:editor.selected>0;onTriggered:editor.duplicate()}
    }
    Menu {
        id:clipMenu;objectName:"clipMenu"
        readonly property var chosen:editor.clips.filter(c=>c.selected)
        readonly property var visual:chosen.find(c=>c.track>0)
        readonly property var timed:chosen.find(c=>c.timed)
        MenuItem {text:"Split at Playhead      "+root.hint("split");onTriggered:root.command("Split")}
        MenuItem {text:"Group Clips      "+root.hint("groupClips");enabled:editor.canGroup;onTriggered:root.command("Group")}
        MenuItem {text:"Ungroup Clips      "+root.hint("ungroupClips");enabled:clipMenu.chosen.some(c=>c.grouped);onTriggered:root.command("Ungroup")}
        MenuItem {text:"Add Dissolve      "+root.hint("addDissolve");enabled:editor.canAddDissolve;onTriggered:editor.addDissolve(root.frame)}
        MenuItem {text:"Even Out Audio Levels";enabled:editor.clips.some(c=>c.track<0);onTriggered:editor.evenOutLevels()}
        MenuItem {text:"Detach Audio      "+root.hint("detachAudio");enabled:clipMenu.chosen.some(c=>c.linked);onTriggered:root.command("Detach audio")}
        MenuItem {text:"Duplicate      "+root.hint("duplicate");enabled:editor.selected>0;onTriggered:editor.duplicate()}
        MenuItem {
            text:"Freeze Frame      "+root.hint("freezeFrame")
            enabled:!!clipMenu.visual?.timed && root.frame>=clipMenu.visual.start && root.frame<clipMenu.visual.start+clipMenu.visual.length
            onTriggered:editor.freezeFrame(root.frame)
        }
        MenuItem {text:"Reverse      "+root.hint("reverse");enabled:!!clipMenu.timed;onTriggered:editor.timing(1,true,false,[])}
        MenuSeparator {}
        MenuItem {text:"Copy Properties      "+root.hint("copyProperties");enabled:new Set(clipMenu.chosen.map(c=>c.linkId||c.id)).size===1;onTriggered:editor.properties("copy")}
        MenuItem {text:"Paste Properties      "+root.hint("pasteProperties");enabled:editor.selected>0 && editor.copiedProperties;onTriggered:editor.properties("paste")}
        MenuItem {text:"Copy Grade      "+root.hint("copyGrade");enabled:editor.effectOptions.copyGrade;onTriggered:editor.properties("copyGrade")}
        MenuItem {text:"Paste Grade      "+root.hint("pasteGrade");enabled:editor.effectOptions.pasteGrade;onTriggered:editor.properties("pasteGrade")}
        MenuSeparator {}
        MenuItem {text:"Reveal in Media      "+root.hint("revealInMedia");enabled:clipMenu.chosen.some(c=>!c.isTitle && !c.solid);onTriggered:root.revealSelected()}
        MenuSeparator {}
        MenuItem {text:"Delete      "+root.hint("delete");enabled:editor.selected>0 || !!root.caption;onTriggered:root.command("Delete")}
        MenuItem {text:"Ripple Delete      "+root.hint("rippleDelete");enabled:editor.selected>0;onTriggered:root.command("Ripple delete")}
        MenuItem {text:"Ripple Trim Start to Playhead      "+root.hint("rippleTrimStart");onTriggered:root.ripple(true)}
        MenuItem {text:"Ripple Trim End to Playhead      "+root.hint("rippleTrimEnd");onTriggered:root.ripple(false)}
        MenuItem {text:"Close All Gaps";enabled:editor.clips.length>0;onTriggered:editor.closeGaps(0,-1,true)}
        MenuSeparator {}
        MenuItem {text:"Add Text      "+root.hint("addText");onTriggered:root.addText()}
        MenuItem {text:"Add Solid";onTriggered:editor.addSolid(root.frame)}
        MenuItem {text:root.captionLabel;enabled:editor.transcribing||editor.canCaption;onTriggered:root.captionAction()}
        MenuSeparator {}
        MenuItem {text:"Add Video Track";onTriggered:editor.trackAction(1,"Add")}
        MenuItem {text:"Add Audio Track";onTriggered:editor.trackAction(-1,"Add")}
    }
    Menu {
        id:markMenu;objectName:"markMenu"
        MenuItem {text:"Add Marker      "+root.hint("addMarker");onTriggered:timeline.addMarker()}
        MenuItem {text:"Clear All Markers";enabled:editor.markers.length>0;onTriggered:editor.clearMarkers()}
        MenuSeparator {}
        MenuItem {text:"Set In      "+root.hint("setIn");onTriggered:editor.range(root.frame,true)}
        MenuItem {text:"Set Out      "+root.hint("setOut");onTriggered:editor.range(root.frame,false)}
        MenuItem {text:"Clear In and Out      "+root.hint("clearInOut");enabled:editor.rangeIn>=0 || editor.rangeOut>=0;onTriggered:editor.range(-1,false)}
    }
    Menu {
        id:viewMenu;objectName:"viewMenu"
        MenuItem {text:"Zoom In      "+root.hint("zoomIn");onTriggered:timeline.zoomBy(1.5)}
        MenuItem {text:"Zoom Out      "+root.hint("zoomOut");onTriggered:timeline.zoomBy(1/1.5)}
        MenuItem {text:"Zoom to Fit      "+root.hint("zoomToFit");onTriggered:timeline.fit()}
        MenuSeparator {}
        MenuItem {text:"Filmstrips";checkable:true;checked:root.strip;onTriggered:root.strip=!root.strip}
        MenuItem {text:"Snapping      "+root.hint("snapping");checkable:true;checked:root.snap;onTriggered:root.snap=!root.snap}
        MenuItem {text:"Sticky Edges      "+root.hint("sticky");checkable:true;checked:root.sticky;onTriggered:root.sticky=!root.sticky}
        MenuItem {text:"Skimming      "+root.hint("skimming");checkable:true;checked:root.skim;onTriggered:root.skim=!root.skim}
        MenuItem {text:"Audio Scrubbing      "+root.hint("audioScrubbing");checkable:true;checked:root.audioScrub;onTriggered:root.audioScrub=!root.audioScrub}
        MenuSeparator {}
        MenuItem {text:"Full Screen Viewer      "+root.hint("fullScreenViewer");onTriggered:root.toggleFull()}
    }
    function checkMatch() {if(editor.pendingMatch>=0 && !matchBox.visible) matchBox.open()}
    Dialog {
        id:matchBox;objectName:"matchSequence";modal:true;focus:true;anchors.centerIn:Overlay.overlay;width:440
        readonly property var video:editor.assets[editor.pendingMatch]
        title:"Match the sequence to “"+(video?.name||"")+"”?"
        contentItem:Label {
            text:matchBox.video?matchBox.video.width+" × "+matchBox.video.height+" · "+matchBox.video.rate+" fps\nThe sequence is currently "+editor.frameWidth+" × "+editor.frameHeight+" · "+editor.fps+" fps.":""
            padding:14;wrapMode:Text.Wrap
        }
        onRejected:editor.acceptMatchPrompt()
        onAccepted:{editor.match(editor.pendingMatch);editor.acceptMatchPrompt()}
        footer:DialogButtonBox {
            Tool {text:"Keep Current";onClicked:matchBox.reject()}
            Tool {text:"Match";primary:true;onClicked:matchBox.accept()}
        }
    }
    Dialog {
        id:reanalyze;objectName:"reanalyzeRange";modal:true;focus:true;anchors.centerIn:Overlay.overlay;width:420
        property bool outside:false
        property int count:1
        title:"Analyze the new range?"
        contentItem:Label {
            text:(reanalyze.count===1?"The stabilized clip changed length. ":reanalyze.count+" stabilized clips changed length. ")+
                (reanalyze.outside?"Stabilization is paused for clips outside the analyzed range.":"Not Now keeps the existing stabilization.")
            padding:14;wrapMode:Text.Wrap
        }
        onAccepted:editor.stabilize("range",{})
        footer:DialogButtonBox {
            Tool {text:"Not Now";onClicked:reanalyze.reject()}
            Tool {text:"Reanalyze";primary:true;onClicked:reanalyze.accept()}
        }
    }
    Timer {id:noticeTimer;interval:3500}
    MediaPlayer {
        id:player;objectName:"previewPlayer"
        readonly property string nativeFile:editor.liveSource.toString()
        property string failedFile:""
        readonly property bool direct:!!nativeFile && nativeFile!==failedFile
        source:direct?editor.liveSource:editor.preview
        audioOutput:AudioOutput {
            volume:player.direct?(editor.previewInfo.direct_audio_gain??1):1
            muted:player.direct?!!editor.previewInfo.direct_audio_muted:false
        }
        onErrorOccurred: {
            if (direct && source.toString()===nativeFile) {
                failedFile=nativeFile
                root.clearDraft()
            }
        }
        videoOutput:screen
        loops:root.loop?MediaPlayer.Infinite:1
        property bool resumeAfterEdit:false
        onPositionChanged: ms=>{
            if (!root.playing) return
            const at=Math.round((ms-root.directOffsetMs)*editor.fps/1000)
            if (root.loop && root.loopEnd>root.loopStart && (at>=root.loopEnd || at<root.loopStart)) {
                root.frame=root.loopStart
                position=root.framePosition(root.loopStart)
            } else if (player.direct && at>=editor.duration) {
                if (root.loop) {
                    root.frame=root.loopStart
                    position=root.framePosition(root.loopStart)
                } else {
                    player.pause()
                    root.frame=editor.duration
                }
            } else root.frame=Math.max(0,Math.min(editor.duration,at))
        }
        property bool needsFrame:true
        onSourceChanged:needsFrame=true
        onMediaStatusChanged:{
            if (mediaStatus===MediaPlayer.LoadedMedia && needsFrame && !root.playing) {
                needsFrame=false;player.pause();root.scrub(root.frame,false)
                if (!root.motionDraft) root.motionLive=false
                if (resumeAfterEdit) {resumeAfterEdit=false;player.play()}
            }
            if (mediaStatus===MediaPlayer.EndOfMedia && !root.loop) root.frame=editor.duration
        }
    }
    MediaPlayer {
        id:sourcePlayer; objectName:"sourcePlayer"
        source:root.sourceMode && !root.asset.image?root.asset.path:""
        videoOutput:sourceScreen
        property int target:root.hoverIndex>=0?root.hoverTime:root.sourceTime
        property bool pending:true
        onSourceChanged:pending=true
        onTargetChanged:if (seekable && !pending) position=Math.ceil(target*1000/editor.fps)
        onMediaStatusChanged:if (mediaStatus===MediaPlayer.LoadedMedia && pending) {
            pending=false;sourcePlayer.pause();position=Math.ceil(target*1000/editor.fps)
        }
    }
    MediaPlayer {id:snippet; source:root.audioScrub?player.source:"";audioOutput:AudioOutput {}}
    Timer {id:stopAudio;interval:80;onTriggered:snippet.pause()}
    function keys(action) {return workspace.shortcuts[action]??Mac.keys[action]?.defaults??[]}
    function hint(action) {return keys(action)[0]||""}
    readonly property bool keysEnabled:!magicPanel.visible && !exportPanel.visible && !matchBox.visible && !reanalyze.visible && !timeline.dialogOpen && !root.typing && !quitDialog.visible && !settings.visible && !aboutDialog.visible && !warning.visible && !offline.visible && !removeDialog.visible && !folderDialog.visible
    component Key:Shortcut {required property string action;sequences:root.keys(action);enabled:root.keysEnabled}
    Shortcut {sequence:"Ctrl+C";enabled:root.keysEnabled;onActivated:workspace.copyClips(false)}
    Shortcut {sequence:"Ctrl+X";enabled:root.keysEnabled;onActivated:workspace.copyClips(true)}
    Shortcut {sequence:"Ctrl+V";enabled:root.keysEnabled;onActivated:root.paste()}
    Key {action:"duplicate";onActivated:editor.duplicate()}
    Key {action:"addDissolve";onActivated:editor.addDissolve(root.frame)}
    Key {action:"freezeFrame";onActivated:editor.freezeFrame(root.frame)}
    Key {action:"reverse";onActivated:editor.timing(1,true,false,[])}
    Key {action:"copyProperties";onActivated:editor.properties("copy")}
    Key {action:"pasteProperties";onActivated:editor.properties("paste")}
    Key {action:"copyGrade";onActivated:editor.properties("copyGrade")}
    Key {action:"pasteGrade";onActivated:editor.properties("pasteGrade")}
    Key {action:"setIn";onActivated:editor.range(root.frame,true)}
    Key {action:"setOut";onActivated:editor.range(root.frame,false)}
    Key {action:"clearInOut";onActivated:editor.range(-1,false)}
    Key {action:"rippleTrimStart";onActivated:root.ripple(true)}
    Key {action:"rippleTrimEnd";onActivated:root.ripple(false)}
    Key {action:"revealInMedia";onActivated:root.revealSelected()}
    Key {action:"importMedia";onActivated:picker.open()}
    Key {action:"export";onActivated:if (!editor.restricted && !editor.transcribing && editor.duration && !editor.exporting) root.chooseOutput()}
    Key {action:"playPause";onActivated:root.play()}
    Key {action:"stepBack";onActivated:root.seek(root.frame-1)}
    Key {action:"stepForward";onActivated:root.seek(root.frame+1)}
    Key {action:"previousEdit";onActivated:root.jump(false)}
    Key {action:"nextEdit";onActivated:root.jump(true)}
    Key {action:"goToStart";onActivated:root.seek(0)}
    Key {action:"goToEnd";onActivated:root.seek(editor.duration)}
    Key {action:"undo";onActivated:root.command("Undo")}
    Key {action:"redo";onActivated:root.command("Redo")}
    Key {action:"split";onActivated:root.command("Split")}
    Key {action:"groupClips";onActivated:root.command("Group")}
    Key {action:"ungroupClips";onActivated:root.command("Ungroup")}
    Key {action:"detachAudio";onActivated:root.command("Detach audio")}
    Key {action:"delete";onActivated:root.command("Delete")}
    Key {action:"rippleDelete";onActivated:root.command("Ripple delete")}
    Key {action:"addText";onActivated:root.addText()}
    Key {action:"addMarker";onActivated:timeline.addMarker()}
    Key {action:"snapping";onActivated:root.snap=!root.snap}
    Key {action:"skimming";onActivated:root.skim=!root.skim}
    Key {action:"sticky";onActivated:root.sticky=!root.sticky}
    Key {action:"audioScrubbing";onActivated:root.audioScrub=!root.audioScrub}
    Key {action:"loop";onActivated:root.loop=!root.loop}
    Key {action:"cutTool";onActivated:root.blade=true}
    Key {action:"selectTool";onActivated:{root.blade=false;root.trackSelect=""}}
    Key {action:"selectBackwardTool";onActivated:root.trackSelect="backward"}
    Key {action:"selectForwardTool";onActivated:root.trackSelect="forward"}
    Key {action:"fullScreenViewer";onActivated:root.toggleFull()}
    Shortcut {enabled:root.keysEnabled;sequence:"Escape";onActivated:{if(root.full) root.toggleFull(); else {root.blade=false;root.trackSelect=""}}}
    Key {action:"zoomToFit";onActivated:timeline.fit()}
    Key {action:"zoomIn";onActivated:timeline.zoomBy(1.5)}
    Key {action:"zoomOut";onActivated:timeline.zoomBy(1/1.5)}
    DropArea {
        anchors.fill:parent;keys:["text/uri-list"]
        onDropped:drop=>{if(drop.hasUrls)workspace.handle(drop.urls,root.folder)}
    }
    component Grip:Rectangle {
        implicitWidth:2;implicitHeight:3
        color:SplitHandle.hovered || SplitHandle.pressed?uiTheme.accent:"#222222"
    }
    component LabelText:Text {color:uiTheme.textDim;font.pixelSize:11;elide:Text.ElideRight}
    ColumnLayout {
        anchors.fill:parent;spacing:0
        Rectangle {
            Layout.fillWidth:true;implicitHeight:45;color:uiTheme.panel;visible:!root.full
            Rectangle {anchors.bottom:parent.bottom;height:1;width:parent.width;color:"#252525"}
            RowLayout {
                anchors.fill:parent;anchors.leftMargin:14;anchors.rightMargin:14;spacing:10
                Tool {text:"File";objectName:"fileMenu";flatStyle:true;onClicked:fileMenu.popup()}
                Tool {text:"Edit";objectName:"editMenuButton";flatStyle:true;enabled:!editor.restricted;onClicked:editMenu.popup()}
                Tool {text:"Clip";objectName:"clipMenuButton";flatStyle:true;enabled:!editor.restricted;onClicked:clipMenu.popup()}
                Tool {text:"Mark";objectName:"markMenuButton";flatStyle:true;enabled:!editor.restricted;onClicked:markMenu.popup()}
                Tool {text:"View";objectName:"viewMenuButton";flatStyle:true;onClicked:viewMenu.popup()}
                TabStrip {Layout.fillWidth:true; Layout.minimumWidth:180}
                ProjectAgents {}
                Tool {
                    visible:editor.missing>0;text:editor.missing+" missing · Locate…"
                    onClicked:root.offerLocate()
                }
                Tool {visible:editor.transcribing;text:"Listening…   ×";hint:"Cancel Caption Analysis";onClicked:editor.cancelSpeech()}
                LabelText {visible:editor.restricted;text:"Mac effects · preview only";color:uiTheme.accent}
                LabelText {
                    Layout.maximumWidth:180
                    text:editor.exporting || editor.preparing || noticeTimer.running ? editor.status:""
                }
                Tool {
                    objectName:"magicButton"
                    text:workspace.magic.stage==="review"?"✧  Review Draft":
                         ["running","rendering","external"].includes(workspace.magic.stage)?"✧  Editing…":
                         workspace.magic.stage==="error"?"✧  Check Magic":"✧  Magic"
                    checked:magicPanel.visible
                    hint:workspace.magic.status||"Make an edit with Magic"
                    onClicked:magicPanel.visible?magicPanel.close():magicPanel.open()
                }
                Tool {
                    primary:true;text:editor.exporting?"Cancel export":"Export"
                    enabled:!editor.restricted && !editor.transcribing && (editor.duration>0 || editor.exporting);hint:"Export "+root.hint("export")
                    onClicked:editor.exporting?editor.cancelExport():root.chooseOutput()
                }
            }
        }
        SplitView {
            Layout.fillWidth:true;Layout.fillHeight:true;orientation:Qt.Vertical;handle:Grip {}
            onResizingChanged:if (!resizing && !root.full) workspace.windowLayout.write("timeline",timeline.height)
            SplitView {
                SplitView.fillHeight:true;SplitView.minimumHeight:240;handle:Grip {}
                property real beforeLibrary
                property real beforeInspector
                onResizingChanged:{
                    if (resizing) {
                        beforeLibrary=library.width
                        beforeInspector=inspector.width
                    } else if (!root.full) {
                        if (beforeLibrary!==library.width) workspace.windowLayout.write("library",library.width)
                        if (beforeInspector!==inspector.width) workspace.windowLayout.write("inspector",inspector.width)
                    }
                }
                Rectangle {
                    id:library;objectName:"library";visible:!root.full
                    SplitView.preferredWidth:workspace.windowLayout.read("library",Mac.libraryWidth)
                    SplitView.minimumWidth:190;SplitView.maximumWidth:Math.min(440,root.width-Mac.inspectorWidth-424)
                    color:uiTheme.panel
                    ColumnLayout {
                        anchors.fill:parent;anchors.leftMargin:12;anchors.rightMargin:12;spacing:0
                        Item {
                            id:libraryHeader;Layout.fillWidth:true;Layout.preferredHeight:44
                            Rectangle {
                                anchors.fill:parent;anchors.topMargin:5;anchors.bottomMargin:5;radius:6
                                color:headerDrop.containsDrag?Qt.rgba(0.67,0.26,0.16,0.22):"transparent"
                                border.color:headerDrop.containsDrag?uiTheme.accent:"transparent"
                            }
                            DropArea {
                                id:headerDrop;anchors.fill:parent;keys:["mediaItem"]
                                enabled:root.folder.startsWith("bin:") && !editor.restricted
                                onDropped:drop=>{
                                    const up=editor.parentFolder(root.folder)
                                    const fp=ghost.folderPath
                                    const idx=ghost.mediaIndex
                                    drop.accept()
                                    if (fp) Qt.callLater(()=>editor.moveFolderToFolder(fp,up))
                                    else if (idx>=0) Qt.callLater(()=>editor.moveMediaToFolder(idx,up))
                                }
                            }
                            RowLayout {
                                anchors.fill:parent;spacing:4
                                Tool {objectName:"mediaBackButton";visible:!!root.folder;text:"‹";hint:"Back";flatStyle:true;onClicked:root.upFolder()}
                                LabelText {Layout.maximumWidth:library.width-124;text:(editor.assets.length>=0 && root.folder)?editor.folderName(root.folder).toUpperCase():"MEDIA";leftPadding:4;font.pixelSize:10;font.letterSpacing:1.6;font.bold:true}
                                Item {Layout.fillWidth:true}
                                BusyIndicator {visible:editor.importing || editor.indexing;running:visible;Layout.preferredWidth:16;Layout.preferredHeight:16}
                                Tool {
                                    objectName:"newFolderButton";iconName:"folderAdd";flatStyle:true
                                    enabled:!editor.restricted && (root.folder==="" || root.folder.startsWith("bin:"))
                                    hint:enabled?"New Folder":"Disk-linked folders mirror your drive"
                                    onClicked:root.promptNewFolder(root.folder,[])
                                }
                                Tool {iconName:"import";flatStyle:true;hint:"Import Media "+root.hint("importMedia");onClicked:picker.open()}
                            }
                        }
                        TextField {
                            id:query;objectName:"search";Layout.fillWidth:true;implicitHeight:27;leftPadding:25
                            placeholderText:root.folder?"Search folder":"Search";placeholderTextColor:uiTheme.textFaint
                            color:uiTheme.text;font.pixelSize:12;selectByMouse:true
                            background:Rectangle {radius:6;color:uiTheme.field}
                            Glyph {x:7;anchors.verticalCenter:parent.verticalCenter;width:12;height:12;symbol:"search";ink:uiTheme.textFaint}
                            Keys.onEscapePressed:{clear();library.forceActiveFocus()}
                            onAccepted:library.forceActiveFocus()
                        }
                        GridView {
                            id:bin;Layout.topMargin:10;Layout.fillWidth:true;Layout.fillHeight:true;clip:true
                            cellWidth:workspace.listView?width:Math.floor(width/Math.max(1,Math.floor(width/96)))
                            cellHeight:workspace.listView?44:Math.round((cellWidth-10)*9/16)+32
                            property var matches:{const a=editor.assets;return editor.contents(root.folder,query.text)}
                            model:matches.length
                            ScrollBar.vertical:ScrollBar {}
                            MouseArea {
                                anchors.fill:parent;z:-1;acceptedButtons:Qt.RightButton|Qt.LeftButton
                                onClicked:e=>{
                                    library.forceActiveFocus()
                                    if (e.button===Qt.RightButton) libraryMenu.popup()
                                }
                            }
                            delegate:Rectangle {
                                id:card;required property int index
                                property var entry:bin.matches[index]||{}
                                property int key:entry.index??-1
                                property bool directory:key===-1
                                property bool virtualDir:directory && !!entry.virtual
                                objectName:directory?"folder"+index:"card"+key
                                property var info:directory?entry:editor.assets[key]||{}
                                width:bin.cellWidth-2;height:bin.cellHeight-4;radius:7
                                readonly property bool dropActive:folderDrop.containsDrag || folderUrlDrop.containsDrag
                                color:dropActive?Qt.rgba(0.67,0.26,0.16,0.22):!directory && root.assetIndex===key?uiTheme.well:mouse.containsMouse?uiTheme.raised:"transparent"
                                border.color:dropActive?uiTheme.accent:"transparent"
                                border.width:dropActive?1.5:0
                                DropArea {
                                    id:folderDrop;anchors.fill:parent
                                    enabled:card.virtualDir && !editor.restricted
                                    keys:["mediaItem"]
                                    onDropped:drop=>{
                                        const target=card.entry.path
                                        if (ghost.folderPath && ghost.folderPath!==target) {
                                            const fp=ghost.folderPath
                                            drop.accept()
                                            Qt.callLater(()=>editor.moveFolderToFolder(fp,target))
                                        } else if (ghost.mediaIndex>=0) {
                                            const idx=ghost.mediaIndex
                                            drop.accept()
                                            Qt.callLater(()=>editor.moveMediaToFolder(idx,target))
                                        }
                                    }
                                }
                                DropArea {
                                    id:folderUrlDrop;anchors.fill:parent
                                    enabled:card.virtualDir && !editor.restricted
                                    keys:["text/uri-list"]
                                    onDropped:drop=>{
                                        const target=card.entry.path
                                        if (drop.hasUrls) {
                                            const urls=drop.urls
                                            drop.accept()
                                            Qt.callLater(()=>workspace.handle(urls,target))
                                        }
                                    }
                                }
                                Rectangle {
                                    id:thumb;x:4;y:4;width:workspace.listView?56:parent.width-8;height:workspace.listView?32:parent.height-25
                                    color:card.info.missing?uiTheme.offline:card.directory?"transparent":uiTheme.bg;radius:5
                                    Image {anchors.fill:parent;source:card.directory?"":card.info.video?card.info.thumbnail||"":card.info.waveform||"";fillMode:Image.PreserveAspectFit}
                                    Item {
                                        visible:card.directory && !card.info.missing;anchors.centerIn:parent;width:parent.height*1.15;height:parent.height*0.8
                                        Rectangle {width:parent.width*0.46;height:parent.height*0.45;radius:3;color:card.dropActive?uiTheme.accent:uiTheme.textDim}
                                        Rectangle {y:parent.height*0.16;width:parent.width;height:parent.height*0.84;radius:4;color:card.dropActive?uiTheme.accent:uiTheme.chip}
                                        Text {anchors.centerIn:parent;text:card.entry.count!==undefined?String(card.entry.count):"";font.pixelSize:10;color:uiTheme.panel}
                                    }
                                    Text {visible:!!card.info.missing;anchors.centerIn:parent;text:"Missing";color:"white";font.pixelSize:10}
                                    Rectangle {
                                        visible:!card.directory&&!card.info.image&&!card.info.missing&&!workspace.listView
                                        anchors.right:parent.right;anchors.bottom:parent.bottom;anchors.margins:4
                                        width:stamp.implicitWidth+6;height:14;radius:3;color:"#a0000000"
                                        Text {
                                            id:stamp;anchors.centerIn:parent;font.pixelSize:10;font.bold:true;color:"white"
                                            text:card.info.frames?Math.floor(card.info.frames/editor.fps/60)+":"+String(Math.floor(card.info.frames/editor.fps)%60).padStart(2,"0"):""
                                        }
                                    }
                                    Rectangle {visible:mouse.containsMouse && !!card.info.video && !card.info.image && mouse.mouseX<=thumb.width;x:mouse.mouseX-4;width:1;height:parent.height;color:"white"}
                                }
                                LabelText {
                                    x:workspace.listView?68:4;y:workspace.listView?12:parent.height-18;width:parent.width-x-4;text:card.info.name||""
                                    elide:Text.ElideMiddle;font.weight:Font.DemiBold;color:root.assetIndex===card.key?uiTheme.text:uiTheme.textDim
                                }
                                MouseArea {
                                    id:mouse;anchors.fill:parent;hoverEnabled:true
                                    acceptedButtons:Qt.LeftButton|Qt.RightButton
                                    onClicked:e=>{
                                        if(e.button===Qt.RightButton) {assetMenu.openFor(Object.assign({},card.entry,{name:card.info.name,missing:card.info.missing}));return}
                                        if(!card.directory && !card.info.missing) root.openAsset(card.key)
                                    }
                                    onDoubleClicked:e=>{
                                        if(e.button!==Qt.LeftButton)return
                                        if(card.info.missing) root.findEntry(card.entry)
                                        else if(card.directory) root.browse(card.entry.path)
                                        else if(!editor.restricted)root.place(card.key,root.frame,0,0)
                                    }
                                    onPressed:event=>{
                                        library.forceActiveFocus()
                                        if(event.button!==Qt.LeftButton || card.info.missing || editor.restricted)return
                                        if (card.virtualDir) {
                                            ghost.mediaIndex=-1
                                            ghost.folderPath=card.entry.path
                                            ghost.folderLabel=card.info.name||""
                                        } else if (!card.directory) {
                                            ghost.folderPath=""
                                            ghost.folderLabel=""
                                            ghost.mediaIndex=card.key
                                        } else return
                                        const point=mapToItem(root.contentItem,event.x,event.y)
                                        ghost.x=point.x-12;ghost.y=point.y-12
                                    }
                                    drag.target:(card.directory && !card.virtualDir)||card.info.missing||editor.restricted?null:ghost;drag.threshold:3;drag.smoothed:false
                                    onReleased:{if(ghost.Drag.active)ghost.Drag.drop();ghost.folderPath="";ghost.folderLabel=""}
                                    onCanceled:{ghost.Drag.cancel();ghost.folderPath="";ghost.folderLabel=""}
                                    onPositionChanged:{
                                        if (drag.active) {
                                            root.hoverIndex=-1
                                            if(!ghost.Drag.active)ghost.Drag.active=true
                                        } else if (!pressed && !root.playing && card.info.video && !card.info.missing) {
                                            root.hoverTime=Math.max(0,Math.min(card.info.frames-1,Math.floor((mouseX-4)/thumb.width*card.info.frames)))
                                            root.hoverIndex=card.key
                                        }
                                    }
                                    onExited:if(root.hoverIndex===card.key) root.hoverIndex=-1
                                }
                            }
                            LabelText {
                                visible:bin.count===0;anchors.horizontalCenter:parent.horizontalCenter;y:18
                                text:query.text.length?"No matches":root.folder.length?"Empty folder\nDrop media here or click Import":"Imported media\nappears here"
                                color:uiTheme.textFaint;horizontalAlignment:Text.AlignHCenter
                            }
                        }
                    }
                }
                Rectangle {
                    id:viewer;objectName:"viewer";SplitView.fillWidth:true;SplitView.minimumWidth:420;color:"#0A0A0A"
                    ColumnLayout {
                        anchors.fill:parent;spacing:0
                        Item {
                            id:viewport;Layout.fillWidth:true;Layout.fillHeight:true;Layout.topMargin:16;clip:true
                            Rectangle {
                                id:canvas;objectName:"canvas";anchors.centerIn:parent
                                width:Math.min(parent.width-32,parent.height*root.aspect)*root.zoom/100
                                height:width/root.aspect;color:"black"
                                Item {
                                    anchors.fill:parent;clip:true
                                    Item {
                                        id:framed
                                        objectName:"sequenceSurface"
                                        readonly property var pose:{
                                            if (!player.direct || !editor.duration) return null
                                            const sample=paused.timestamp>=0?Math.max(0,Math.round(paused.timestamp*editor.fps/1000000)-root.directInFrames):root.frame
                                            return editor.layersAt(Math.min(sample,editor.duration-1),root.motionDraft||{})[0]||null
                                        }
                                        readonly property real ratio:pose?.aspect||root.aspect
                                        width:Math.min(parent.width,parent.height*ratio)
                                        height:width/ratio
                                        scale:pose?.scale??1
                                        x:parent.width*(.5+(pose?.x||0))-width/2
                                        y:parent.height*(.5+(pose?.y||0))-height/2
                                        clip:true
                                        Item {
                                            id:sequencePixels;anchors.fill:parent
                                            transform:Projection {surface:sequencePixels;coefficients:framed.pose?.projection||[]}
                                            VideoOutput {
                                                id:screen;anchors.fill:parent
                                                visible:!root.sourceMode && !paused.visible && player.hasVideo
                                            }
                                            FrameView {
                                                id:paused;anchors.fill:parent;sink:screen.videoSink
                                                visible:!root.sourceMode && player.hasVideo && (!root.playing || GraphicsInfo.api===GraphicsInfo.Software)
                                            }
                                        }
                                    }
                                }
                                VideoOutput {id:sourceScreen;visible:false}
                                FrameView {anchors.fill:parent;sink:sourceScreen.videoSink;visible:root.sourceMode && !root.asset.image}
                                Image {
                                    visible:root.sourceMode && root.asset.image;source:visible?root.asset.path:""
                                    anchors.fill:parent;fillMode:Image.PreserveAspectFit
                                }
                                Rectangle {anchors.fill:parent;color:"transparent";border.color:"#818181";visible:!!editor.duration || root.sourceMode}
                                Column {
                                    anchors.centerIn:parent;spacing:10;visible:!editor.duration && !root.sourceMode
                                    Glyph {anchors.horizontalCenter:parent.horizontalCenter;width:38;height:38;symbol:"import";ink:uiTheme.textFaint}
                                    LabelText {anchors.horizontalCenter:parent.horizontalCenter;font.pixelSize:13;font.bold:true;text:editor.assets.length?"Drag media from the library to the timeline":"Drop video, audio or images anywhere"}
                                    LabelText {anchors.horizontalCenter:parent.horizontalCenter;color:uiTheme.textFaint;text:editor.assets.length?"or double-click it to add it at the playhead":"or press Ctrl+I to import  ·  MP4, MOV, MKV, WebM, WAV, MP3, JPG, PNG"}
                                }
                            }
                            PinchHandler {
                                target:null;property real base:100
                                onActiveChanged:if (active) base=root.zoom
                                onActiveScaleChanged:if (active) root.zoom=Math.max(1,Math.min(400,Math.round(base*activeScale)))
                            }
                            CanvasTools {anchors.fill:parent;appRoot:root;picture:canvas}
                        }
                        RowLayout {
                            visible:root.assetIndex>=0 && editor.assets[root.assetIndex]?.video && !editor.assets[root.assetIndex].image && !root.playing
                            Layout.fillWidth:true;Layout.leftMargin:16;Layout.rightMargin:16;Layout.preferredHeight:34
                            LabelText {text:"Source"}
                            Slider {Layout.fillWidth:true;from:0;to:Math.max(1,(editor.assets[root.assetIndex]?.frames||1)-1);value:root.sourceTime;stepSize:1;onMoved:root.sourceTime=value;focusPolicy:Qt.NoFocus}
                            LabelText {text:root.tc(root.sourceTime)+" / "+root.tc(editor.assets[root.assetIndex]?.frames||0);font.pixelSize:10}
                        }
                        Item {
                            id:transport;objectName:"transport";Layout.fillWidth:true;Layout.preferredHeight:Mac.transportHeight
                            Row {
                                x:16;anchors.verticalCenter:parent.verticalCenter;spacing:9
                                Text {id:clock;text:root.tc(root.frame);font.family:"Consolas";font.pixelSize:transport.width<600?12:17;font.weight:Font.DemiBold;color:uiTheme.text}
                                LabelText {anchors.baseline:clock.baseline;visible:transport.width>690;text:"/  "+root.tc(editor.duration);color:uiTheme.textFaint;font.family:"Consolas"}
                            }
                            Row {
                                anchors.centerIn:parent;spacing:transport.width<560?0:5
                                Tool {anchors.verticalCenter:parent.verticalCenter;iconName:"prev";flatStyle:true;hint:Mac.keys.previousEdit.title+" "+root.hint("previousEdit");onClicked:root.jump(false)}
                                Tool {anchors.verticalCenter:parent.verticalCenter;iconName:"back";flatStyle:true;hint:Mac.keys.stepBack.title+" "+root.hint("stepBack");onClicked:root.seek(root.frame-1)}
                                Rectangle {
                                    width:54;height:54;radius:27;color:uiTheme.transport;border.color:"#252525"
                                    Tool {anchors.centerIn:parent;width:46;height:46;iconName:root.playing?"pause":"play";iconSize:19;primary:true;hint:Mac.keys.playPause.title+" "+root.hint("playPause");onClicked:root.play()}
                                }
                                Tool {anchors.verticalCenter:parent.verticalCenter;iconName:"step";flatStyle:true;hint:Mac.keys.stepForward.title+" "+root.hint("stepForward");onClicked:root.seek(root.frame+1)}
                                Tool {anchors.verticalCenter:parent.verticalCenter;iconName:"next";flatStyle:true;hint:Mac.keys.nextEdit.title+" "+root.hint("nextEdit");onClicked:root.jump(true)}
                            }
                            Row {
                                anchors.right:parent.right;anchors.rightMargin:10;anchors.verticalCenter:parent.verticalCenter;spacing:5
                                Tool {visible:transport.width>490;iconName:"loop";flatStyle:true;checked:root.loop;hint:Mac.keys.loop.title+" "+root.hint("loop");onClicked:root.loop=!root.loop}
                                Tool {
                                    text:root.zoom+"% ⌄";hint:"Viewer zoom";onClicked:zoomPopup.open()
                                    Popup {
                                        id:zoomPopup;width:272;height:94;x:parent.width-width;y:-height-5;padding:12
                                        background:Rectangle {radius:10;color:"#222";border.color:"#555"}
                                        ColumnLayout {
                                            anchors.fill:parent
                                            RowLayout {
                                                Slider {Layout.fillWidth:true;from:1;to:400;stepSize:1;value:root.zoom;onMoved:root.zoom=value}
                                                TextField {
                                                    Layout.preferredWidth:52;text:root.zoom;color:"white";validator:IntValidator {bottom:1;top:400}
                                                    onTextEdited:if(acceptableInput)root.zoom=Number(text)
                                                    onAccepted:zoomPopup.close()
                                                }
                                                LabelText {text:"%"}
                                            }
                                            RowLayout {
                                                Repeater {model:[100,25,50,200]; Tool {required property int modelData; text:modelData===100?"Fit":modelData+"%"; onClicked:root.zoom=modelData}}
                                            }
                                        }
                                    }
                                }
                                Tool {iconName:"full";flatStyle:true;hint:Mac.keys.fullScreenViewer.title+" "+root.hint("fullScreenViewer");onClicked:root.toggleFull()}
                            }
                        }
                    }
                }
                Inspector {
                    id:inspector;appRoot:root;visible:!root.full
                    SplitView.preferredWidth:workspace.windowLayout.read("inspector",Mac.inspectorWidth)
                    SplitView.minimumWidth:Mac.inspectorWidth;SplitView.maximumWidth:Math.min(500,root.width-library.width-424)
                }
            }
            Tracks {id:timeline;appRoot:root;visible:!root.full;SplitView.preferredHeight:workspace.windowLayout.read("timeline",Mac.timelineHeight);SplitView.minimumHeight:170}
        }
    }
    Rectangle {
        id:ghost;property int mediaIndex:-1;property string folderPath:"";property string folderLabel:""
        visible:Drag.active;z:300;width:124;height:26;color:"#99000000";radius:6
        Drag.hotSpot.x:12;Drag.hotSpot.y:12;Drag.keys:folderPath?["mediaItem","bin"]:["mediaItem","asset"]
        LabelText {anchors.centerIn:parent;width:110;text:ghost.folderPath?ghost.folderLabel:(editor.assets[ghost.mediaIndex]?.name||"");color:"white"}
    }
}
