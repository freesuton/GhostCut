#pragma once
#include "Transform.h"

#include <memory>
#include <set>
#include <map>
#include <string>
#include <vector>

namespace gc {
constexpr int fps = 30;
struct Track {
    bool locked=false, muted=false, solo=false;
    double gain=0;
    std::string name;
    int identity=0;
    int duckUnder=0; // Stable identity of the controlling track
    double duckDB=-12;
    bool operator==(const Track&) const = default;
};
struct Marker {
    std::string name;
    int color=1;
    int origin=0;
    bool operator==(const Marker&) const = default;
};
struct Bin {
    std::string id;
    std::string name;
    std::string parent;
    bool operator==(const Bin&) const = default;
};
struct Playback {
    double speed=1;
    bool reverse=false,freeze=false,ramped=false;
    double a=0,b=0,c=0,d=0,first=1,last=1;
    bool operator==(const Playback&) const = default;
    double velocity(double source) const;
    double span(double start,double stop) const;
    double source(double start,double delta) const;
    void mirror(double seconds);
};
struct CameraPath;
struct Clip {
    int id, asset, track, start, length;
    // Cuts land on timeline frames, but a retimed source can start between frames.
    double in;
    int sourceLength;
    int link = 0, group = 0;
    int end() const { return start + length; }
    double gain=0;
    int fadeIn=0, fadeOut=0;
    int origin=0;
    Transform transform;
    // UTF-8 Swift TextStyle document. Empty for ordinary footage.
    std::string title;
    bool captioned=false;
    Playback clock;
    std::string effects,transition;
    double transitionSeconds=.5;
    bool solid=false;
    // Source-relative analysis survives cuts and retiming. Share large immutable
    // camera paths between undo states, including split segments.
    std::shared_ptr<const CameraPath> stabilization;
    std::string separation;
    bool separationOn=true;
    double voiceAmount=-1; // Legacy amount-only isolation uses a dry/voice blend.
    int reversedFromAsset=-1; // Legacy Mac pre-reversed copy pointing back to its original asset.
    double reversedFromIn=0;
    bool isReversed() const {return clock.reverse || reversedFromAsset>=0;}
    bool usesStem() const {return separationOn && !separation.empty() && voiceAmount!=0;}
    void clearSeparation() {separation.clear();separationOn=true;voiceAmount=-1;}
    double sourceAt(int delta,double rate) const;
    int available(double rate,bool head) const;
    bool fixed() const {return clock.freeze || solid || !title.empty();}
    bool operator==(const Clip&) const = default;
};
struct State {
    int width=1920,height=1080;
    double rate=fps;
    int inPoint=-1,outPoint=-1;
    bool settingsLocked=false,hdr=false;
    std::vector<Clip> clips;
    std::set<int> selected;
    // Library indexes remain stable while removal and its undo change visibility.
    std::set<int> removedAssets;
    std::set<std::string> removedFolders;
    // User-created virtual folders (bins) in the Media list and asset -> bin UUID assignments.
    std::vector<Bin> bins;
    std::map<int,std::string> assetBins;
    std::string captionTrack;
    std::map<int,std::string> captionFixes;
    std::map<int,Marker> markers;
    std::map<int,Track> tracks{{1,{}},{2,{}},{-1,{}},{-2,{}}};
    bool locked(int lane) const {return tracks.contains(lane) && tracks.at(lane).locked;}
    bool enabled(int lane) const;
    bool operator==(const State&) const = default;
};
enum class Edit { Move, Left, Right };

class Timeline {
public:
    Timeline() { for (auto& [lane,t]:current.tracks) t.identity=lane; }
    const State& state() const { return current; }
    int duration() const;
    // A Magic branch may have allocated track identities even for tracks later removed.
    bool commitDraft(const Timeline& branch) {
        if (!commit(branch.state())) return false;
        if (trackSerial<branch.trackSerial) trackSerial=branch.trackSerial;
        if (serial<branch.serial) serial=branch.serial;
        return true;
    }
    unsigned long long commitCount() const {return commits;}
    bool canUndo() const { return !past.empty(); }
    bool canRedo() const { return !future.empty(); }
    bool undo();
    bool redo();
    void select(int id, bool toggle = false,bool within = false);
    void selectDirection(int pivotFrame, bool forward, int onlyLane = 0);
    bool addTitle(int asset,int frame,std::string style,bool solid=false);
    bool add(int asset, bool video, bool audio, int length, int start, int lane, int gate=-1);
    State placement(int asset,bool video,bool audio,int length,int start,int lane,int gate) const;
    bool canGroup() const;
    bool cut(int id, int frame);
    bool split(int frame);
    bool timing(double speed,bool reverse,bool sticky,const std::vector<double>& ramp);
    bool freezeFrame(int frame,double seconds=2);
    bool transition(int id,bool out,std::string kind,double seconds);
    bool insertCopies(std::vector<Clip> copies,int at,bool otherProject,int firstNewAsset,
        const std::string& captionTrack={},const std::map<int,std::string>& fixes={});
    int rippleTrim(int frame,bool head);
    bool hasGap(int lane,int frame) const;
    bool closeGaps(int lane,int frame,bool all);
    bool removeTrack(int lane);
    bool range(int frame,bool head);
    bool sequence(int width,int height,double rate,std::optional<bool> hdr=std::nullopt);
    static bool retime(std::vector<Clip>& clips,double from,double to);
    bool remove(bool ripple);
    bool group(bool enable);
    bool link(bool enable);
    bool marker(int frame);
    // Every drag is computed from the same pre-gesture state. Only release records undo.
    State proposal(int id, Edit edit, int delta, int laneDelta, int tolerance, int gate=-1, bool sticky=false, int playhead=-1) const;
    bool commit(State next);
    bool load(State next);
    void assignAssetBin(int asset,std::string binId) {
        if (binId.empty()) current.assetBins.erase(asset);
        else current.assetBins[asset]=std::move(binId);
    }
    static bool valid(const State&);
private:
    unsigned long long commits=0;
    State current;
    int serial = 0,trackSerial=0;
    std::vector<State> past, future;
};
}
