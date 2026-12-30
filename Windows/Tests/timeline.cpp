#include "Timeline.h"
#include <iostream>
#include <cstdlib>
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << " failed " << #x << "\n"; std::exit(1); } } while (false)
using namespace gc;
int main() {
    Timeline t;
    CHECK(t.add(0,true,true,90,0,1));
    CHECK(!t.add(0,true,true,45,44,1));
    CHECK(t.split(30));
    CHECK(t.state().clips.size()==4 && t.state().clips[3].in==30);
    CHECK(t.state().clips[3].link!=t.state().clips[0].link);
    t.select(t.state().clips[2].id);
    CHECK(t.remove(true) && t.duration()==30);
    CHECK(t.undo() && t.redo() && t.undo());
    int left=t.state().clips[0].id;
    int right=t.state().clips[2].id;
    t.select(left);
    CHECK(t.remove(true) && t.state().clips[0].start==0 && t.duration()==60);
    CHECK(t.undo());
    t.select(right);
    CHECK(t.commit(t.proposal(right,Edit::Left,10,0,0)));
    CHECK(t.state().clips[3].in==40 && t.state().clips[2].length==50);
    CHECK(t.commit(t.proposal(right,Edit::Move,-8,0,3)));
    CHECK(t.state().clips[3].start==30);
    CHECK(!t.commit(t.proposal(right,Edit::Move,-10,0,0)));
    CHECK(t.commit(t.proposal(right,Edit::Move,5,1,0)));
    CHECK(t.state().clips[3].track==-2 && t.state().clips[2].track==2);
    CHECK(t.link(false));
    t.select(right);
    CHECK(t.state().selected.size()==1);
    t.select(t.state().clips[3].id,true);
    CHECK(t.link(true));
    t.select(left,true);
    CHECK(t.group(true));
    t.select(right);
    CHECK(t.state().selected.size()==4);
    CHECK(t.commit(t.proposal(left,Edit::Move,10,0,0)));
    CHECK(t.state().clips[0].start==10 && t.state().clips[3].start==45);
    auto grouped=t.state();
    grouped.tracks[-2].locked=true;
    CHECK(t.commit(grouped));
    t.select(left);
    CHECK(t.state().selected.size()==3 && !t.state().selected.contains(t.state().clips[3].id));
    CHECK(t.undo());
    CHECK(t.group(false));
    CHECK(t.marker(45) && !t.marker(45) && t.state().markers.contains(45));
    CHECK(t.state().markers.at(45).color==1);
    CHECK(t.undo() && t.state().markers.empty());
    CHECK(t.add(2,false,true,120,100,4));
    CHECK(!t.canRedo() && Timeline::valid(t.state()));
    Timeline mac;
    CHECK(mac.state().tracks.size()==4);
    CHECK(mac.add(0,true,true,90,0,0));
    CHECK(!mac.canGroup());
    CHECK(mac.add(1,true,false,90,0,0));
    CHECK(mac.state().clips[2].track==2);
    CHECK(mac.add(2,true,true,60,90,1));
    CHECK(mac.marker(125));
    CHECK(mac.add(3,false,true,10,110,2));
    mac.select(mac.state().clips[0].id);
    CHECK(mac.remove(true));
    CHECK(mac.state().clips[1].start==0 && mac.state().clips.back().start==110);
    CHECK(mac.state().markers.contains(125));
    CHECK(mac.undo());
    CHECK(mac.split(120));
    CHECK(mac.state().clips.size()==8);
    CHECK(mac.undo());
    CHECK(!mac.add(4,true,false,20,149,1,8));
    CHECK(mac.add(4,true,false,20,143,1,8));
    CHECK(mac.state().clips[3].start==163 && mac.state().clips[4].start==163);
    CHECK(mac.undo());
    auto first=mac.state().clips[0].id;
    mac.select(first);
    CHECK(mac.commit(mac.proposal(first,Edit::Right,-10,0,0,9,true)));
    CHECK(mac.state().clips[3].start==80 && mac.state().clips[4].start==80);
    auto locked=mac.state();
    locked.tracks[-1].locked=true;
    CHECK(mac.commit(locked));
    CHECK(!mac.add(5,true,false,45,20,1,8));
    CHECK(mac.add(5,true,true,30,0,0));
    CHECK(mac.state().clips.back().track==-2 && mac.state().clips[6].track==3);
    Timeline sequence;
    CHECK(sequence.add(0,true,true,60,0,1));
    CHECK(sequence.add(1,true,true,60,80,1));
    CHECK(sequence.add(2,true,false,100,0,2));
    sequence.select(sequence.state().clips.front().id);
    CHECK(sequence.rippleTrim(20,true)==0);
    CHECK(sequence.state().clips[1].in==20 && sequence.state().clips[0].length==40);
    CHECK(sequence.state().clips[2].start==60 && sequence.state().clips[4].length==100);
    CHECK(sequence.rippleTrim(30,false)==30 && sequence.state().clips[3].start==50);
    CHECK(sequence.hasGap(1,40) && sequence.closeGaps(1,40,false));
    CHECK(sequence.state().clips[3].start==30 && !sequence.hasGap(1,40));
    CHECK(sequence.undo() && sequence.closeGaps(1,0,true));
    CHECK(sequence.range(15,true) && sequence.range(30,false));
    CHECK(sequence.marker(30));
    CHECK(sequence.sequence(1280,720,60));
    CHECK(sequence.state().inPoint==30 && sequence.state().outPoint==60 && sequence.state().markers.contains(60));
    CHECK(sequence.state().clips[0].end()==sequence.state().clips[2].start);
    CHECK(sequence.range(-1,true) && sequence.state().outPoint<0);
    auto identity=sequence.state().tracks.at(2).identity;
    CHECK(sequence.removeTrack(1) && sequence.state().tracks.at(1).identity==identity);
    CHECK(!sequence.removeTrack(1) && sequence.undo());
    CHECK(sequence.marker(61) && !sequence.sequence(1280,720,10));
    CHECK(sequence.state().rate==60 && sequence.state().markers.contains(61));
    Timeline shortClip;
    CHECK(shortClip.add(0,true,true,1,0,1) && !shortClip.sequence(1280,720,1));
    CHECK(shortClip.duration()==1);
    Transform tf;
    tf.scale=2;tf.x=.3;tf.y=-.25;
    tf.zoom=Move::starter(Move::InOut,1,4);
    CHECK(tf.at(0)==Framing{} && tf.at(4)==Framing{});
    CHECK(tf.at(.5).x==.15 && tf.at(3.5).scale==1.5);
    tf.xMove=Move::starter(Move::In,-.2,4);
    tf.yMove=Move::starter(Move::Out,0,4);
    // At 100% the independent X move starts at its explicit offset.
    CHECK(tf.at(0).x==-.2 && tf.at(2).y==-.25);
    Timeline animated;
    CHECK(animated.add(0,true,true,120,0,1));
    auto original=animated.state();
    original.clips[0].transform=tf;
    CHECK(animated.commit(original));
    auto trim=animated.proposal(original.clips[0].id,Edit::Left,15,0,0);
    CHECK(trim.clips[0].transform.zoom->points[1]==.5 && trim.clips[0].transform.zoom->points[3]==3.5);
    CHECK(animated.commit(trim) && animated.undo());
    CHECK(animated.state().clips[0].transform==tf);
    CHECK(animated.rippleTrim(15,true)==0);
    CHECK(animated.state().clips[0].transform.zoom->points[1]==.5);
    tf.fit(2,.5);
    CHECK(tf.xMove->points[1]==.5 && tf.yMove->points[2]==2);
    tf.resize(2.);
    CHECK(tf.zoom->points[1]==1 && tf.zoom->points[3]==4);
    tf.scale=1.2;tf.clampOffsets();
    CHECK(tf.x<=.1 && tf.xMove->from>=-.1);
    Timeline timed;
    CHECK(timed.add(1,true,true,120,0,1));
    CHECK(timed.add(2,true,true,90,120,1));
    timed.select(timed.state().clips[0].id);
    CHECK(timed.timing(.5,false,false,{}));
    CHECK(timed.duration()==330 && timed.state().clips[3].start==240);
    // Half-speed cuts must preserve the exact source time on both linked tracks.
    CHECK(timed.split(59));
    CHECK(timed.state().clips[4].in==29.5 && timed.state().clips[5].in==29.5);
    CHECK(timed.state().clips[4].sourceAt(1,30)==30);
    CHECK(timed.undo());
    CHECK(timed.split(60));
    CHECK(timed.state().clips[4].in==30 && timed.state().clips[5].in==30);
    CHECK(timed.undo() && timed.undo());
    CHECK(timed.timing(2,false,true,{}));
    CHECK(timed.state().clips[2].start==60 && timed.state().clips[3].start==60);
    CHECK(timed.undo());
    CHECK(timed.timing(2,false,false,{0,.3,.7,1,.5,1}));
    auto clock=timed.state().clips[0].clock;
    for(double position:{0.,.04,.5,1.,2.,3.,3.75,4.}) {
        double t=clock.span(0,position);
        CHECK(std::abs(clock.source(0,t)-position)<1e-7);
    }
    CHECK(timed.timing(1,true,false,{}));
    CHECK(timed.state().clips[0].clock.first==1 && timed.state().clips[0].clock.last==.5);
    CHECK(timed.undo() && timed.undo());
    CHECK(timed.freezeFrame(45));
    CHECK(timed.state().clips.back().clock.freeze && timed.state().clips.back().in==45);
    CHECK(timed.state().clips.back().sourceAt(59,30)==45);
    CHECK(timed.duration()==270 && timed.undo() && timed.duration()==210);
    CHECK(timed.transition(timed.state().clips[0].id,true,"wipe",.5));
    CHECK(timed.duration()==195 && timed.state().clips[3].in==15);
    CHECK(timed.undo() && timed.state().clips[2].in==0);
    // Track Select Forward / Backward (all tracks, Shift single track, and locked track exclusion).
    Timeline trackSel;
    CHECK(trackSel.add(1,true,true,30,0,1));    // V1 [0..30], A1 [0..30]
    CHECK(trackSel.add(2,true,true,30,30,1));   // V1 [30..60], A1 [30..60]
    CHECK(trackSel.add(3,true,true,30,60,1));   // V1 [60..90], A1 [60..90]
    CHECK(trackSel.add(4,true,false,30,45,2));  // V2 [45..75]
    // Forward from frame 30 selects V1/A1 [30..60], [60..90] and V2 [45..75] (5 clips).
    trackSel.selectDirection(30,true,0);
    CHECK(trackSel.state().selected.size()==5);
    // Backward from frame 60 selects V1/A1 [0..30], [30..60] (4 clips; V2 [45..75] ends after 60).
    trackSel.selectDirection(60,false,0);
    CHECK(trackSel.state().selected.size()==4);
    // Single-track forward on V1 from frame 30 selects only V1 clips [30..60] and [60..90] (2 clips).
    trackSel.selectDirection(30,true,1);
    CHECK(trackSel.state().selected.size()==2);
    // Locking V2 excludes it from all-tracks forward selection.
    auto lockedState=trackSel.state();
    lockedState.tracks[2].locked=true;
    CHECK(trackSel.commit(lockedState));
    trackSel.selectDirection(30,true,0);
    CHECK(trackSel.state().selected.size()==4);
    // Single-track on locked lane selects nothing.
    trackSel.selectDirection(0,true,2);
    CHECK(trackSel.state().selected.empty());

    // Audio track merging when conflict-free, same-video-track neighbor alignment, and auto-dodge on collision.
    {
        Timeline iso;
        // A1 holds voiceover [0..70]; V1 [60..90] conflicts with A1 so uses A2, and V1 [90..120] follows on A2.
        CHECK(iso.add(10,false,true,70,0,1));       // A1 [0..70]
        CHECK(iso.add(11,true,true,30,60,1));       // V1 [60..90] -> A2 (A1 overlaps [60..70])
        CHECK(iso.state().clips[1].track==1 && iso.state().clips[2].track==-2);
        CHECK(iso.add(12,true,true,30,90,1));       // V1 [90..120] -> follows nearest V1 neighbor on A2 even though A1 is free
        CHECK(iso.state().clips[3].track==1 && iso.state().clips[4].track==-2);
        // Dropping onto V5 [30..55] conflicts with A1 [0..70] but has NO conflict on A2 -> merges cleanly onto A2.
        CHECK(iso.add(13,true,true,25,30,5,8));
        const int v5VideoId=iso.state().clips[5].id;
        const int v5AudioId=iso.state().clips[6].id;
        CHECK(iso.state().clips[5].track==5 && iso.state().clips[6].track==-2);
        // Dropping another V1 clip right after [90..120] at [125..155] (while A1 is free there AND V5 is on A2)
        // still follows its nearest V1 neighbor on A2 instead of jumping up to A1.
        CHECK(iso.add(14,true,true,30,125,1,8));
        CHECK(iso.state().clips[7].track==1 && iso.state().clips[8].track==-2);
        // Dropping onto V4 [35..65] conflicts with BOTH A1 [0..70] and A2 [30..55]/[60..90] -> spawns A3 (-3) without pushing V1.
        CHECK(iso.add(15,true,true,30,35,4,8));
        CHECK(iso.state().clips[9].track==4 && iso.state().clips[10].track==-3);
        CHECK(iso.state().clips[1].start==60 && iso.state().clips[2].start==60);
        // Pushing the V5+A2 clip [30..55] right into [75..100] (A1 is free [75..100], A2 has V1 [60..90]/[90..120]):
        // sidesteps off A2 onto free A1 without moving V1 clips!
        auto findClip=[](const State& st,int id)->const Clip&{
            for (const auto& c:st.clips) if (c.id==id) return c;
            std::exit(1);
        };
        iso.select(v5VideoId);
        CHECK(iso.commit(iso.proposal(v5VideoId,Edit::Move,45,0,0,8)));
        CHECK(findClip(iso.state(),v5VideoId).start==75 && findClip(iso.state(),v5VideoId).track==5);
        CHECK(findClip(iso.state(),v5AudioId).start==75 && findClip(iso.state(),v5AudioId).track==-1);
        CHECK(iso.state().clips[1].start==60 && iso.state().clips[2].start==60);
        CHECK(iso.state().clips[3].start==90 && iso.state().clips[4].start==90);
    }
    {
        // Legacy saved project where A1 IS busy during the move range: V5+A2 dodges to A3 without pushing V1+A2.
        Timeline legacy;
        CHECK(legacy.add(10,false,true,80,0,1));    // A1 [0..80] busy across move range
        CHECK(legacy.add(11,true,true,30,60,1));    // V1 [60..90] + A2 [60..90]
        CHECK(legacy.add(12,true,true,30,90,1));    // V1 [90..120] + A2 [90..120]
        auto s=legacy.state();
        for (int n=1;n<=5;++n) s.tracks.try_emplace(n);
        const int v5Id=9001, a5Id=9002, link5=9000;
        s.clips.push_back({v5Id,13,5,30,30,0,30,link5});
        s.clips.push_back({a5Id,13,-2,30,30,0,30,link5});
        CHECK(legacy.commit(s));
        auto findClip=[](const State& st,int id)->const Clip&{
            for (const auto& c:st.clips) if (c.id==id) return c;
            std::exit(1);
        };
        // Even a 2-frame nudge right (< gate 8) dodges audio to A3 instead of blocking or pushing V1.
        legacy.select(v5Id);
        auto nudge=legacy.proposal(v5Id,Edit::Move,2,0,0,8);
        CHECK(nudge!=legacy.state());
        CHECK(findClip(nudge,v5Id).start==32 && findClip(nudge,v5Id).track==5);
        CHECK(findClip(nudge,a5Id).start==32 && findClip(nudge,a5Id).track==-3);
        CHECK(nudge.clips[1].start==60 && nudge.clips[2].start==60);
        // Larger push right (+15 frames) into V1+A2's time range sidesteps to A3 without moving V1 clips.
        CHECK(legacy.commit(legacy.proposal(v5Id,Edit::Move,15,0,0,8)));
        CHECK(findClip(legacy.state(),v5Id).start==45 && findClip(legacy.state(),v5Id).track==5);
        CHECK(findClip(legacy.state(),a5Id).start==45 && findClip(legacy.state(),a5Id).track==-3);
        CHECK(legacy.state().clips[1].start==60 && legacy.state().clips[2].start==60);
        CHECK(legacy.state().clips[3].start==90 && legacy.state().clips[4].start==90);
        // Meanwhile, pushing a V1+A2 clip into another V1+A2 clip STILL shifts the same-track clip cleanly.
        const int v1First=legacy.state().clips[1].id;
        legacy.select(v1First);
        CHECK(legacy.commit(legacy.proposal(v1First,Edit::Move,15,0,0,8)));
        CHECK(legacy.state().clips[1].start==75 && legacy.state().clips[2].track==-2);
        CHECK(legacy.state().clips[3].start==105 && legacy.state().clips[4].start==105);
    }
    std::cout << "Timeline OK\n";
}
