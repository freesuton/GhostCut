#include "Timeline.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <deque>

namespace gc {
double Playback::velocity(double t) const {
    if(!ramped)return speed;
    auto blend=[](double x,double y,double f){return x*std::pow(y/x,f*f*(3-2*f));};
    if(t<b)return t<=a?first:blend(first,speed,(t-a)/(b-a));
    if(t>c)return t>=d?last:blend(speed,last,(t-c)/(d-c));
    return speed;
}
double Playback::span(double lo,double hi) const {
    if(!ramped)return (hi-lo)/speed;
    if(hi<lo)return -span(hi,lo);
    double result=0;
    for(double mark:{a,b,c,d,hi}) {
        if(mark<=lo)continue;
        double end=std::min(mark,hi),h=(end-lo)/24;
        double sum=1/velocity(lo)+1/velocity(end);
        for(int j=1;j<24;++j)sum+=(j%2?4:2)/velocity(lo+j*h);
        result+=sum*h/3;
        if(end>=hi)break;
        lo=end;
    }
    return result;
}
double Playback::source(double start,double delta) const {
    if(freeze)return start;
    if(!ramped)return start+delta*speed;
    double limit=delta*std::max({speed,first,last});
    double lo=std::min(0.,limit),hi=std::max(0.,limit);
    for(int i=0;i<42;++i) {
        double m=(lo+hi)/2;
        if(span(start,start+m)<delta)lo=m;else hi=m;
    }
    return start+(lo+hi)/2;
}
void Playback::mirror(double length) {
    reverse=!reverse;
    if(!ramped)return;
    std::swap(first,last);std::swap(a,d);std::swap(b,c);
    a=length-a;b=length-b;c=length-c;d=length-d;
}
double Clip::sourceAt(int delta,double rate) const {
    if(fixed())return in;
    if(!delta)return in;
    double frame=std::clamp(clock.source(in/rate,delta/rate)*rate,0.,double(sourceLength));
    return std::abs(frame-std::round(frame))<1e-8?std::round(frame):frame;
}
int Clip::available(double rate,bool head) const {
    if(fixed())return int(604800*rate);
    double span=head?clock.span(0,in/rate):clock.span(in/rate,sourceLength/rate);
    return int(std::round(std::clamp(span*rate,0.,604800*rate)));
}
namespace {
void clean(State& s) {
    std::set<int> captioned;
    for (auto& c:s.clips) if(c.captioned) captioned.insert(c.asset);
    if (captioned.empty()) s.captionTrack.clear();
    else if (s.captionTrack.empty()) s.captionTrack=R"({"hidden":false,"style":{}})";
    std::erase_if(s.captionFixes,[&](auto& pair){return !captioned.contains(pair.first);});
    std::map<int,int> groups, links;
    for (auto& c : s.clips) { ++groups[c.group]; ++links[c.link]; }
    for (auto& c : s.clips) {
        if (s.locked(c.track)) s.selected.erase(c.id);
        c.fadeIn = std::clamp(c.fadeIn,0,c.length);
        c.fadeOut = std::clamp(c.fadeOut,0,c.length);
        if (groups[c.group] < 2) c.group = 0;
        if (links[c.link] < 2) c.link = 0;
    }
}
// Mirrors Project.shiftsForInsertion. Only the original intersection must cross
// the pointer threshold. Every following clip keeps its original gap.
bool makeRoom(State& s,int gate) {
    std::vector<Clip*> existing, incoming;
    for (auto& c:s.clips) (s.selected.contains(c.id)?incoming:existing).push_back(&c);
    std::sort(incoming.begin(),incoming.end(),[](auto a,auto b){return a->start<b->start;});
    std::sort(existing.begin(),existing.end(),[](auto a,auto b){return a->start<b->start;});
    std::deque<std::pair<Clip*,int>> queue;
    bool activated=false;
    for (auto b:existing) for (auto a:incoming) if (a->track==b->track) {
        int overlap=std::min(a->end(),b->end())-std::max(a->start,b->start);
        if (overlap<=0) continue;
        if (gate<0) return false;
        if (overlap>=gate || overlap*3>=std::min(a->length,b->length)) activated=true;
        queue.emplace_back(b,0);
    }
    if (queue.empty()) return true;
    if (!activated) return false;
    std::map<int,int> shift;
    while (!queue.empty()) {
        auto [b,amount]=queue.front();
        queue.pop_front();
        int start=b->start+std::max(amount,shift[b->id]);
        for (auto a:incoming) if (a->track==b->track && a->start<start+b->length && a->end()>start)
            start=a->end();
        int offset=start-b->start;
        if (offset<=shift[b->id]) continue;
        if (s.locked(b->track)) return false;
        shift[b->id]=offset;
        for (auto c:existing) {
            if (shift[c->id]>=offset) continue;
            if ((c->track==b->track && c->start>b->start) ||
                (b->link && c->link==b->link) || (b->group && c->group==b->group))
                queue.emplace_back(c,offset);
        }
    }
    for (auto c:existing) c->start+=shift[c->id];
    return true;
}

bool carry(const State& old,State& next) {
    std::deque<size_t> queue;
    std::set<int> carried;
    for (size_t i=0;i<old.clips.size();++i)
        if (old.selected.contains(old.clips[i].id)) queue.push_back(i);
    while (!queue.empty()) {
        auto i=queue.front(); queue.pop_front();
        auto& anchor=old.clips[i];
        const Clip* nearest=nullptr;
        for (auto& c:old.clips) if(c.track==anchor.track && c.start>=anchor.end() &&
                (!nearest || c.start<nearest->start)) nearest=&c;
        if (!nearest || old.selected.contains(nearest->id)) continue;
        int delta=next.clips[i].end()-nearest->start;
        if (nearest->start!=anchor.end() && delta<=0) continue;
        for (size_t j=0;j<old.clips.size();++j) {
            auto& c=old.clips[j];
            if (c.id!=nearest->id && !(nearest->link && c.link==nearest->link)) continue;
            if (old.selected.contains(c.id)) continue;
            if (old.locked(c.track)) return false;
            if (carried.contains(c.id) && next.clips[j].start>=c.start+delta) continue;
            next.clips[j].start=c.start+delta;
            carried.insert(c.id);
            queue.push_back(j);
        }
    }
    return true;
}

std::map<int,int> linkedVideoTracks(const State& s,const std::set<int>& excluding) {
    std::map<int,int> map;
    for (const auto& c:s.clips) {
        if (excluding.contains(c.id)) continue;
        if (c.track>0 && c.link) map[c.link]=c.track;
    }
    return map;
}

int pickAudioTrackForVideo(const State& s,int videoTrack,int start,int length,
                           const std::set<int>& excluding,const std::set<int>* displacedLinks,
                           bool allowDisplacingSameTrack,
                           const std::map<int,std::vector<std::pair<int,int>>>& extraBusy) {
    const int end=start+length;
    const auto videoByLink=linkedVideoTracks(s,excluding);
    auto isEmpty=[&](int aTrack){
        return std::none_of(s.clips.begin(),s.clips.end(),[&](const Clip& c){
            return c.track==aTrack && !excluding.contains(c.id);
        });
    };
    auto busyExtra=[&](int aTrack){
        auto it=extraBusy.find(aTrack);
        if (it==extraBusy.end()) return false;
        return std::any_of(it->second.begin(),it->second.end(),[&](const auto& r){
            return r.first<end && r.second>start;
        });
    };
    auto hasBlockingOverlap=[&](int aTrack){
        return std::any_of(s.clips.begin(),s.clips.end(),[&](const Clip& c){
            if (c.track!=aTrack || excluding.contains(c.id)) return false;
            if (c.start>=end || c.end()<=start) return false;
            if (displacedLinks) return !(c.link && displacedLinks->contains(c.link));
            if (allowDisplacingSameTrack && c.link) {
                auto it=videoByLink.find(c.link);
                if (it!=videoByLink.end() && it->second==videoTrack) return false;
            }
            return true;
        });
    };
    auto usable=[&](int aTrack){
        return !s.locked(aTrack) && !busyExtra(aTrack) && !hasBlockingOverlap(aTrack);
    };
    std::vector<int> audioTracks;
    int maxAudioLane=0;
    for (const auto& [lane,_]:s.tracks) {
        if (lane<0) {
            audioTracks.push_back(lane);
            maxAudioLane=std::max(maxAudioLane,-lane);
        }
    }
    std::sort(audioTracks.begin(),audioTracks.end(),std::greater<int>());

    // 1. Follow the audio track of the nearest linked clip on the same video track.
    std::map<int,int> audioByLink;
    for (const auto& c:s.clips) {
        if (!excluding.contains(c.id) && c.track<0 && c.link) audioByLink[c.link]=c.track;
    }
    int bestTrack=0, bestGap=std::numeric_limits<int>::max();
    bool bestPrecedes=false;
    for (const auto& c:s.clips) {
        if (excluding.contains(c.id) || c.track!=videoTrack || !c.link) continue;
        auto it=audioByLink.find(c.link);
        if (it==audioByLink.end()) continue;
        int aTrack=it->second;
        if (!s.tracks.contains(aTrack) || !usable(aTrack)) continue;
        int gap=std::max(0,std::max(c.start-end,start-c.end()));
        bool precedes=c.end()<=start;
        if (gap<bestGap || (gap==bestGap && precedes && !bestPrecedes)) {
            bestGap=gap;
            bestPrecedes=precedes;
            bestTrack=aTrack;
        }
    }
    if (bestTrack<0) return bestTrack;

    // 2. Matching index track (-videoTrack) if it exists and is conflict-free.
    int matching=-videoTrack;
    if (s.tracks.contains(matching) && usable(matching)) return matching;

    // 3. Any completely empty unlocked audio track.
    for (int a:audioTracks) {
        if (usable(a) && isEmpty(a)) return a;
    }
    // 4. Any existing unlocked audio track with no conflict across [start, end].
    for (int a:audioTracks) {
        if (usable(a)) return a;
    }
    // 5. All existing unlocked tracks conflict: spawn a fresh audio track.
    for (int lane=maxAudioLane+1;;++lane) {
        int candidate=-lane;
        if (!busyExtra(candidate)) return candidate;
    }
}
}

bool State::enabled(int lane) const {
    auto& t=tracks.at(lane);
    if (t.muted) return false;
    if (lane>0 || t.solo) return true;
    return std::none_of(tracks.begin(),tracks.end(),[](auto& p){return p.first<0 && p.second.solo;});
}


int Timeline::duration() const {
    int end = 0;
    for (auto& c : current.clips) end = std::max(end, c.end());
    return end;
}

bool Timeline::valid(const State& s) {
    std::map<int,std::vector<Clip>> tracks;
    for (auto& c : s.clips) {
        if (c.start < 0 || !c.track || !s.tracks.contains(c.track) ||
            c.length <= 0 || !std::isfinite(c.in) || c.in < 0 || (!c.fixed() && c.length>c.available(s.rate,false))) return false;
        tracks[c.track].push_back(c);
    }
    for (auto& [lane, clips] : tracks) {
        std::sort(clips.begin(), clips.end(), [](auto& a, auto& b){ return a.start < b.start; });
        for (size_t i = 1; i < clips.size(); ++i)
            if (clips[i-1].end() > clips[i].start) return false;
    }
    return true;
}

bool Timeline::load(State next) {
    if (!valid(next)) return false;
    *this=Timeline{};
    commit(std::move(next));
    past.clear();
    return true;
}

bool Timeline::commit(State next) {
    clean(next);
    if (current == next || !valid(next)) return false;
    for (auto& [lane,t]:next.tracks) if (!t.identity) t.identity=1000000+(++trackSerial);
    for (auto& c:next.clips) serial=std::max({serial,c.id,c.link,c.group});
    if (past.size() == 100) past.erase(past.begin());
    ++commits;
    past.push_back(current);
    current = std::move(next);
    future.clear();
    return true;
}

bool Timeline::undo() {
    if (past.empty()) return false;
    future.push_back(current);
    current = std::move(past.back());
    past.pop_back();
    return true;
}

bool Timeline::redo() {
    if (future.empty()) return false;
    past.push_back(current);
    current = std::move(future.back());
    future.pop_back();
    return true;
}

void Timeline::select(int id, bool toggle,bool within) {
    std::set<int> ids;
    for (auto& c : current.clips) if (c.id == id) {
        for (auto& b : current.clips)
            if (c.id == b.id || (c.link && c.link == b.link) ||
                (!within && c.group && c.group == b.group)) ids.insert(b.id);
    }
    for (auto& c:current.clips) if (ids.contains(c.id) && current.locked(c.track)) {
        ids.erase(c.id);
    }
    bool deselect = toggle && current.selected.contains(id);
    if (!toggle) current.selected.clear();
    for (int key : ids) {
        if (deselect) current.selected.erase(key);
        else current.selected.insert(key);
    }
}

void Timeline::selectDirection(int pivotFrame, bool forward, int onlyLane) {
    current.selected.clear();
    if (onlyLane != 0 && current.locked(onlyLane)) return;
    std::set<int> matched;
    for (const auto& c : current.clips) {
        if (current.locked(c.track)) continue;
        if (onlyLane != 0 && c.track != onlyLane) continue;
        const bool ok = forward ? (c.start >= pivotFrame) : (c.end() <= pivotFrame);
        if (ok) matched.insert(c.id);
    }
    if (onlyLane != 0) {
        current.selected = std::move(matched);
        return;
    }
    std::set<int> expanded = matched;
    bool grew = true;
    while (grew) {
        grew = false;
        for (const auto& c : current.clips) {
            if (!expanded.contains(c.id)) continue;
            for (const auto& b : current.clips) {
                if (expanded.contains(b.id) || current.locked(b.track)) continue;
                if ((c.link && c.link == b.link) || (c.group && c.group == b.group)) {
                    expanded.insert(b.id);
                    grew = true;
                }
            }
        }
    }
    current.selected = std::move(expanded);
}

State Timeline::placement(int asset,bool video,bool audio,int length,int start,int lane,int gate) const {
    if ((!video && !audio) || length<=0 || lane<0) return current;
    auto next=current;
    next.selected.clear();
    auto freeLane=[&](int sign){
        int n=sign;
        while (current.locked(n) || std::any_of(current.clips.begin(),current.clips.end(),[&](auto& c){
            return c.track==n && c.start<start+length && c.end()>start;
        })) n+=sign;
        return n;
    };
    int id=serial;
    int pair=video && audio ? ++id:0;
    int vTrack=0, aTrack=0;
    if (video) {
        vTrack=lane?lane:freeLane(1);
        if (next.locked(vTrack)) return current;
        for (int n=1;n<=vTrack;++n) next.tracks.try_emplace(n);
    }
    if (audio) {
        if (video) {
            const bool allowDisplace=(lane>0 && gate>=0);
            aTrack=pickAudioTrackForVideo(current,vTrack,start,length,{},nullptr,allowDisplace,{});
        } else {
            aTrack=lane?-lane:freeLane(-1);
            if (next.locked(aTrack)) return current;
        }
        for (int n=-1;n>=aTrack;--n) next.tracks.try_emplace(n);
    }
    if (video) {
        next.clips.push_back({++id,asset,vTrack,start,length,0,length,pair});
        next.selected.insert(id);
    }
    if (audio) {
        next.clips.push_back({++id,asset,aTrack,start,length,0,length,pair});
        next.selected.insert(id);
    }
    if (!makeRoom(next,gate)) return current;
    return valid(next)?next:current;
}

bool Timeline::addTitle(int asset,int frame,std::string style,bool solid) {
    int length=int(std::round(current.rate*5)), best=-1,lane=0;
    for (auto& [id,track]:current.tracks) if(id>0 && !track.locked) {
        int at=std::max(0,frame);
        std::vector<const Clip*> here;
        for (auto& c:current.clips) if(c.track==id) here.push_back(&c);
        std::sort(here.begin(),here.end(),[](auto l,auto r){return l->start<r->start;});
        for (auto c:here) {
            if (c->start>=at+length) break;
            at=std::max(at,c->end());
        }
        if (best<0 || at<best) {best=at;lane=id;}
    }
    auto s=placement(asset,true,false,length,best<0?std::max(0,frame):best,lane,-1);
    if(s.clips.size()==current.clips.size()) return false;
    auto& title=s.clips.back();
    title.solid=solid;
    if(solid) title.effects=std::move(style);else title.title=std::move(style);
    title.sourceLength=int(604800*s.rate);
    return commit(std::move(s));
}

bool Timeline::add(int asset,bool video,bool audio,int length,int start,int lane,int gate) {
    return commit(placement(asset,video,audio,length,start,lane,gate));
}

State Timeline::proposal(int id, Edit edit, int delta, int laneDelta, int tolerance,
                         int gate,bool sticky,int playhead) const {
    auto next=current;
    auto anchor=std::find_if(current.clips.begin(),current.clips.end(),[=](auto& c){return c.id==id;});
    if (anchor==current.clips.end() || !current.selected.contains(id)) return current;
    auto target=[&](const Clip& c){return current.selected.contains(c.id);};
    for (auto& c:current.clips) if (target(c) && current.locked(c.track)) return current;
    if (edit==Edit::Left && sticky) {
        sticky=false;
        for (auto& c:current.clips) if (target(c)) {
            if (!c.start) sticky=true;
            for (auto& b:current.clips) if (!target(b) && c.track==b.track && b.end()==c.start) sticky=true;
        }
    }
    int best = tolerance + 1, adjustment = 0;
    auto snap = [&](int dist){
        if (std::abs(dist) < best) { best = std::abs(dist); adjustment = dist; }
    };
    for (auto& c : current.clips) if (target(c)) {
        for (int edge : {c.start,c.end()}) {
            if ((edit==Edit::Left && edge==c.end()) || (edit==Edit::Right && edge==c.start)) continue;
            snap(-edge-delta);
            if (playhead>=0) snap(playhead-edge-delta);
            for (int at:{current.inPoint,current.outPoint}) if (at>=0) snap(at-edge-delta);
            for (auto& [m,mark] : current.markers) snap(m-edge-delta);
            for (auto& b : current.clips) if (!target(b)) {
                snap(b.start-edge-delta);
                snap(b.end()-edge-delta);
            }
        }
    }
    delta += adjustment;
    // A relinked pair may have different source handles. Limit both to the shorter handle.
    for (auto& c : next.clips) if (target(c)) {
        if (edit == Edit::Left) delta = std::clamp(delta, -(sticky?c.available(current.rate,true):std::min(c.available(current.rate,true),c.start)), c.length-1);
        if (edit == Edit::Right) delta = std::clamp(delta, 1-c.length, c.available(current.rate,false)-c.length);
        if (edit == Edit::Move) delta = std::max(delta,-c.start);
    }
    if (edit == Edit::Move) {
        const bool draggingVideo = anchor->track > 0;
        std::set<int> movedLinks, displaced;
        std::map<int,int> origPrimaryTrack, destPrimaryTrack;
        for (auto& c : next.clips) if (target(c) && c.track*anchor->track>0) {
            c.start += delta;
            int lane=std::abs(c.track)+laneDelta;
            if (lane<1) return current;
            int dest=c.track>0?lane:-lane;
            if (next.locked(dest)) return current;
            for (int n=(dest>0?1:-1);std::abs(n)<=std::abs(dest);n+=(dest>0?1:-1)) next.tracks.try_emplace(n);
            if (c.link) {
                origPrimaryTrack[c.link]=c.track;
                movedLinks.insert(c.link);
                destPrimaryTrack[c.link]=dest;
            }
            c.track=dest;
            for (const auto& b:current.clips) {
                if (!target(b) && b.track==dest && b.start<c.end() && b.end()>c.start && b.link)
                    displaced.insert(b.link);
            }
        }
        std::map<int,std::vector<std::pair<int,int>>> placedOther;
        auto taken=[&](int track,int lo,int hi){
            return std::any_of(current.clips.begin(),current.clips.end(),[&](const Clip& b){
                return !target(b) && b.track==track && b.start<hi && b.end()>lo &&
                    !(b.link && displaced.contains(b.link));
            });
        };
        auto selfTaken=[&](int track,int lo,int hi){
            auto it=placedOther.find(track);
            if (it==placedOther.end()) return false;
            return std::any_of(it->second.begin(),it->second.end(),[&](const auto& r){
                return r.first<hi && r.second>lo;
            });
        };
        int maxAudioLane=0;
        for (const auto& [lane,_]:current.tracks) if (lane<0) maxAudioLane=std::max(maxAudioLane,-lane);
        // Place opposite-kind clips that are not linked audio partners of dragged video first.
        for (auto& c : next.clips) if (target(c) && c.track*anchor->track<0) {
            if (draggingVideo && c.link && movedLinks.contains(c.link)) continue;
            c.start += delta;
            if (!draggingVideo && c.link && movedLinks.contains(c.link) &&
                origPrimaryTrack[c.link]==-c.track && laneDelta!=0) {
                int lane=std::abs(c.track)+laneDelta;
                if (lane>=1) {
                    int dest=lane;
                    if (!next.locked(dest) && !taken(dest,c.start,c.end()) && !selfTaken(dest,c.start,c.end())) {
                        for (int n=1;n<=dest;++n) next.tracks.try_emplace(n);
                        c.track=dest;
                    }
                }
            }
            placedOther[c.track].push_back({c.start,c.end()});
        }
        // Linked audio partners when dragging video: follow matching lane deltas when clean,
        // and sidestep off any foreign-track / unrelated collision instead of shoving other video tracks.
        if (draggingVideo) {
            for (auto& c : next.clips) if (target(c) && c.track<0 && c.link && movedLinks.contains(c.link)) {
                c.start += delta;
                const int vDest=destPrimaryTrack[c.link];
                if (origPrimaryTrack[c.link]==-c.track && laneDelta!=0) {
                    int lane=std::abs(c.track)+laneDelta;
                    if (lane>=1) {
                        int dest=-std::min(lane,maxAudioLane+1);
                        if (!next.locked(dest) && !taken(dest,c.start,c.end()) && !selfTaken(dest,c.start,c.end())) {
                            for (int n=-1;n>=dest;--n) next.tracks.try_emplace(n);
                            c.track=dest;
                        }
                    }
                }
                if (next.locked(c.track) || taken(c.track,c.start,c.end()) || selfTaken(c.track,c.start,c.end())) {
                    int dodged=pickAudioTrackForVideo(current,vDest,c.start,c.length,current.selected,&displaced,false,placedOther);
                    for (int n=-1;n>=dodged;--n) next.tracks.try_emplace(n);
                    c.track=dodged;
                }
                placedOther[c.track].push_back({c.start,c.end()});
            }
        }
    } else {
        for (auto& c : next.clips) if (target(c)) {
            if (edit == Edit::Left) {
                if (!sticky) c.start += delta;
                c.in=c.sourceAt(delta,current.rate);
                c.length -= delta;
                c.transform.fit(c.length/current.rate,delta/current.rate);
            } else {
                c.length += delta;
                c.transform.fit(c.length/current.rate);
            }
        }
    }
    if (edit==Edit::Move && !makeRoom(next,gate)) return current;
    if (edit!=Edit::Move && sticky && !carry(current,next)) return current;
    return valid(next) ? next : current;
}

bool Timeline::split(int frame) {
    auto next = current;
    std::map<int,int> links;
    bool selectedHere=std::any_of(next.clips.begin(),next.clips.end(),[&](auto& c){
        return current.selected.contains(c.id) && c.start<frame && frame<c.end();
    });
    std::vector<Clip> right;
    for (auto& c : next.clips) {
        if (current.locked(c.track) || (selectedHere && !current.selected.contains(c.id)) ||
            frame <= c.start || frame >= c.end()) continue;
        auto tail = c;
        tail.id = ++serial;
        tail.start = frame;
        tail.length = c.end()-frame;
        tail.in=c.sourceAt(frame-c.start,current.rate);
        tail.transition.clear();
        c.length = frame-c.start;
        tail.transform.fit(tail.length/current.rate,c.length/current.rate);
        c.transform.fit(c.length/current.rate);
        if (c.link) {
            if (!links.count(c.link)) links[c.link] = ++serial;
            tail.link = links[c.link];
        }
        tail.fadeIn=0;
        c.fadeOut=0;
        right.push_back(tail);
    }
    if (right.empty()) return false;
    next.clips.insert(next.clips.end(),right.begin(),right.end());
    return commit(next);
}

bool Timeline::cut(int id,int frame) {
    auto old=current.selected;
    select(id);
    if (!current.selected.contains(id) || !split(frame)) { current.selected=old;return false; }
    past.back().selected=old;
    current.selected=old;
    return true;
}

bool Timeline::remove(bool ripple) {
    auto next=current;
    std::vector<Clip> removed;
    for (auto& c:next.clips) if (next.selected.contains(c.id)) removed.push_back(c);
    if (removed.empty()) return false;
    std::erase_if(next.clips,[&](auto& c){return next.selected.contains(c.id);});
    next.selected.clear();
    if (ripple) {
        std::sort(removed.begin(),removed.end(),[](auto& a,auto& b){return a.start>b.start;});
        for (auto& r:removed) for (auto& c:next.clips)
            if (c.track==r.track && c.start>=r.end()) c.start-=r.length;
    }
    return commit(next);
}

bool Timeline::canGroup() const {
    std::set<int> groups;
    for (auto& c:current.clips) if (current.selected.contains(c.id))
        groups.insert(c.group?c.group:c.link?c.link:c.id);
    return groups.size()>1;
}

bool Timeline::group(bool enable) {
    if (enable && !canGroup()) return false;
    auto next = current;
    int group = enable ? ++serial : 0;
    for (auto& c : next.clips) if (current.selected.contains(c.id)) c.group = group;
    return commit(next);
}

bool Timeline::link(bool enable) {
    auto next = current;
    std::vector<Clip*> pair;
    for (auto& c : next.clips) if (current.selected.contains(c.id)) pair.push_back(&c);
    if (enable) {
        if (pair.size() != 2 || pair[0]->track * pair[1]->track >= 0 ||
            pair[0]->start != pair[1]->start || pair[0]->length != pair[1]->length) return false;
        pair[0]->link = pair[1]->link = ++serial;
    } else for (auto c : pair) c->link = 0;
    return commit(next);
}

bool Timeline::marker(int frame) {
    if (frame < 0) return false;
    auto next = current;
    if (next.markers.contains(frame)) return false;
    next.markers[frame]={"Marker "+std::to_string(next.markers.size()+1),1,++serial};
    return commit(next);
}
}

namespace gc {
bool Timeline::timing(double speed,bool reverse,bool sticky,const std::vector<double>& ramp) {
    if(!std::isfinite(speed) || speed<.05 || speed>100)return false;
    if(std::any_of(ramp.begin(),ramp.end(),[](double v){return !std::isfinite(v);}))return false;
    if(!ramp.empty() && (ramp.size()!=6 || !std::is_sorted(ramp.begin(),ramp.begin()+4)
        || ramp[0]<0 || ramp[3]>1 || ramp[4]<.05 || ramp[5]<.05 || ramp[4]>100 || ramp[5]>100))return false;
    auto s=current;
    std::map<int,std::vector<Clip*>> lanes;
    for(auto& c:s.clips)if(s.selected.contains(c.id) && !s.locked(c.track) && !c.fixed())lanes[c.track].push_back(&c);
    for(auto& [lane,list]:lanes) {
        std::sort(list.begin(),list.end(),[](auto x,auto y){return x->start<y->start;});
        int shift=0;
        for(auto ptr:list) {
            auto& clip=*ptr;
            auto& clock=clip.clock;
            double last=clip.sourceAt(clip.length,s.rate);
            if(reverse) {
                clip.in=std::max(0.,clip.sourceLength-last);
                clock.mirror(clip.sourceLength/s.rate);
                continue;
            }
            double lo=clip.in/s.rate,hi=last/s.rate;
            if(hi<=lo)return false;
            clock.speed=speed;
            clock.ramped=!ramp.empty();
            if(clock.ramped) {
                auto point=[&](int i){return lo+(hi-lo)*ramp[i];};
                clock.a=point(0);clock.b=point(1);clock.c=point(2);clock.d=point(3);
                clock.first=ramp[4];clock.last=ramp[5];
            }
            int duration=std::max(1,int(std::round(clock.span(lo,hi)*s.rate)));
            if(duration>604800*s.rate)return false;
            clip.start=std::max(0,clip.start+shift);
            shift+=duration-clip.length;
            clip.transform.resize(double(duration)/clip.length);
            clip.length=duration;
        }
    }
    if(!reverse && !(sticky?carry(current,s):makeRoom(s,0)))return false;
    return commit(std::move(s));
}

bool Timeline::freezeFrame(int frame,double seconds) {
    if (!std::isfinite(seconds) || seconds<=0 || seconds>604800) return false;
    auto it=std::find_if(current.clips.begin(),current.clips.end(),[&](auto& c){
        return current.selected.contains(c.id) && c.track>0 && !c.fixed() && c.start<=frame && frame<c.end();
    });
    if(it==current.clips.end())return false;
    auto src=*it;
    auto s=current;
    s.selected.clear();
    std::set<int> tracks;
    for(auto& c:s.clips)if(c.id==src.id || (src.link && c.link==src.link)) {
        if(s.locked(c.track))return false;
        tracks.insert(c.track);s.selected.insert(c.id);
    }
    if(frame>src.start) {
        Timeline tmp;
        tmp.current=s;tmp.serial=serial;
        if(!tmp.split(frame))return false;
        serial=tmp.serial;s=tmp.current;
    }
    int hold=std::max(1,int(std::round(s.rate*seconds)));
    std::set<int> links;
    for(auto& c:s.clips)if(tracks.contains(c.track) && c.start>=frame && c.link)links.insert(c.link);
    for(auto& c:s.clips)if((tracks.contains(c.track) && c.start>=frame) || links.contains(c.link)) {
        if(s.locked(c.track))return false;
        c.start+=hold;
    }
    double at=src.sourceAt(frame-src.start,s.rate);
    if(src.clock.reverse)at=src.sourceLength-at-1;
    Clip still{++serial,src.asset,src.track,frame,hold,std::clamp(at,0.,std::max(0.,src.sourceLength-1.)),src.sourceLength};
    still.origin=still.id;still.clock.freeze=true;still.transform=src.transform;
    still.effects=src.effects;
    s.selected={still.id};s.clips.push_back(still);
    return commit(std::move(s));
}

bool Timeline::transition(int id,bool out,std::string kind,double seconds) {
    auto s=current;
    Clip *a=nullptr,*b=nullptr;
    for(auto& clip:s.clips)if(clip.id==id && clip.track>0 && !s.locked(clip.track)) {
        if(out)a=&clip;else b=&clip;
        for(auto& other:s.clips)if(other.track==clip.track) {
            if(out && other.start==clip.end())b=&other;
            if(!out && other.end()==clip.start)a=&other;
        }
    }
    if(!b || (!a && !kind.empty()))return false;
    b->transition=kind;
    b->transitionSeconds=std::clamp(seconds,1/s.rate,10.);
    if(a && !kind.empty() && kind!="dipToBlack" && !b->fixed() && !b->clock.ramped) {
        int want=std::min({int(std::round(b->transitionSeconds*s.rate)),a->length,b->length-1});
        int head=b->available(s.rate,true),tail=a->available(s.rate,false)-a->length;
        if(want>std::max(head,tail)) {
            int need=want-head,end=b->end();
            std::set<int> lanes;
            for(auto& c:s.clips)if(&c==b || (b->link && c.link==b->link)) {
                if(s.locked(c.track) || c.length<=need)return false;
                lanes.insert(c.track);
                c.in=c.sourceAt(need,s.rate);c.length-=need;c.transform.fit(c.length/s.rate,need/s.rate);
            }
            std::set<int> following;
            for(auto& c:s.clips)if(lanes.contains(c.track) && c.start>=end && c.link)following.insert(c.link);
            for(auto& c:s.clips)if((lanes.contains(c.track) && c.start>=end) || following.contains(c.link)){
                if(s.locked(c.track))return false;
                c.start-=need;
            }
        }
    }
    return commit(std::move(s));
}

bool Timeline::insertCopies(std::vector<Clip> copies,int at,bool otherProject,int firstNewAsset,
        const std::string& captionTrack,const std::map<int,std::string>& fixes) {
    if (copies.empty() || at<0) return false;
    auto s=current;
    // Existing destination styles and corrections apply to the entire sequence.
    if(s.captionTrack.empty()) s.captionTrack=captionTrack;
    s.captionFixes.insert(fixes.begin(),fixes.end());
    s.selected.clear();
    std::map<int,int> links,groups,lanes;
    std::set<int> reserved;
    for (auto& c:copies) if (s.tracks.contains(c.track) && !s.locked(c.track)) reserved.insert(c.track);
    auto fresh=[&](std::map<int,int>& ids,int old){
        if (!old) return 0;
        if (!ids.contains(old)) ids[old]=++serial;
        return ids[old];
    };
    for (auto c:copies) {
        if (!lanes.contains(c.track)) {
            int lane=c.track;
            if (!s.tracks.contains(lane) || s.locked(lane)) {
                int sign=lane>0?1:-1;
                lane=sign;
                while (s.tracks.contains(lane) && (otherProject || s.locked(lane) || reserved.contains(lane))) lane+=sign;
                s.tracks.try_emplace(lane);
                reserved.insert(lane);
            }
            lanes[c.track]=lane;
        }
        c.track=lanes[c.track];c.id=++serial;c.origin=c.id;c.start+=at;
        c.link=fresh(links,c.link); c.group=fresh(groups,c.group);
        s.removedAssets.erase(c.asset);
        if (c.reversedFromAsset>=0) s.removedAssets.erase(c.reversedFromAsset);
        s.clips.push_back(c);s.selected.insert(c.id);
    }
    if (!makeRoom(s,0) || !commit(std::move(s))) return false;
    // The library uses stable indexes across undo. Assets brought in with this
    // paste should be hidden in every state preceding their first appearance.
    std::set<int> imported;
    for (const auto& c:copies) {
        if (c.asset>=firstNewAsset) imported.insert(c.asset);
        if (c.reversedFromAsset>=firstNewAsset) imported.insert(c.reversedFromAsset);
    }
    for (auto& state:past) state.removedAssets.insert(imported.begin(),imported.end());
    return true;
}

int Timeline::rippleTrim(int frame,bool head) {
    auto s=current;
    std::set<int> lanes,links;
    auto crosses=[&](const Clip& c){return !s.locked(c.track) && c.start<frame && frame<c.end();};
    for (auto& c:s.clips) if (crosses(c) && s.selected.contains(c.id)) {
        lanes.insert(c.track);
        if (c.link) links.insert(c.link);
    }
    if (lanes.empty()) {
        for (auto& [lane,t]:s.tracks) if (!t.locked) lanes.insert(lane);
    } else {
        for (auto& c:s.clips) if (links.contains(c.link) && !s.locked(c.track)) lanes.insert(c.track);
    }
    int a=-1,b=duration()+1;
    for (auto& c:s.clips) if (lanes.contains(c.track) && crosses(c)) {
        a=std::max(a,c.start); b=std::min(b,c.end());
    }
    if (a<0) return -1;
    if (head) b=frame; else a=frame;
    std::vector<Clip> kept;
    std::map<int,int> rightLinks;
    for (auto c:s.clips) {
        if (!lanes.contains(c.track) || c.end()<=a) {kept.push_back(c);continue;}
        if (c.start>=b) {c.start-=b-a;kept.push_back(c);continue;}
        if (c.start<a) {
            auto left=c;left.length=a-c.start;left.fadeOut=0;left.transform.fit(left.length/s.rate);kept.push_back(left);
        }
        if (c.end()>b) {
            if (c.start<a) c.id=++serial;
            if (c.link) {
                if (!rightLinks.contains(c.link)) rightLinks[c.link]=++serial;
                c.link=rightLinks[c.link];
            }
            c.transform.fit((c.end()-b)/s.rate,(b-c.start)/s.rate);
            c.in=c.sourceAt(b-c.start,s.rate);c.transition.clear();
            c.length=c.end()-b;c.start=a;c.fadeIn=0;kept.push_back(c);
        } else if (c.start>=a) s.selected.erase(c.id);
    }
    s.clips=std::move(kept);
    return commit(std::move(s))?a:-1;
}

bool Timeline::hasGap(int lane,int frame) const {
    if (current.locked(lane) || frame<0) return false;
    bool later=false;
    for (auto& c:current.clips) if (c.track==lane) {
        if (c.start<=frame && frame<c.end()) return false;
        if (c.start>frame) later=true;
    }
    return later;
}

bool Timeline::closeGaps(int lane,int frame,bool all) {
    if (lane && (current.locked(lane) || (!all && !hasGap(lane,frame)))) return false;
    if (!lane && !all) return false;
    auto s=current;
    std::set<int> targetLanes;
    if (lane) targetLanes.insert(lane);
    else {
        for (auto& c:s.clips) if (s.selected.contains(c.id) && !s.locked(c.track)) targetLanes.insert(c.track);
        if (targetLanes.empty()) for (auto& [k,t]:s.tracks) if (!t.locked) targetLanes.insert(k);
    }
    for (int currentLane:targetLanes) {
        std::vector<Clip*> here;
        for (auto& c:s.clips) if (c.track==currentLane) here.push_back(&c);
        std::sort(here.begin(),here.end(),[](auto a,auto b){return a->start<b->start;});
        for (size_t i=all?1:0;i<here.size();++i) {
            int at=here[i]->start, before=i?here[i-1]->end():0;
            if (at<=before || (!all && (frame<before || frame>=at))) continue;
            int distance=at-before;
            std::set<int> links;
            for (auto c:here) if (c->start>=at && c->link) links.insert(c->link);
            auto moving=[&](const Clip& c){
                return !s.locked(c.track) && ((c.track==currentLane && c.start>=at) || links.contains(c.link));
            };
            for (auto& c:s.clips) if (moving(c)) {
                distance=std::min(distance,c.start);
                for (auto& other:s.clips) if (other.track==c.track && other.end()<=c.start && !moving(other))
                    distance=std::min(distance,c.start-other.end());
            }
            if (!distance) break;
            for (auto& c:s.clips) if (moving(c)) c.start-=distance;
            if (!all || distance<at-before) break;
        }
    }
    return commit(std::move(s));
}

bool Timeline::removeTrack(int lane) {
    if (!lane || !current.tracks.contains(lane) || current.locked(lane)) return false;
    int sign=lane>0?1:-1;
    if (!current.tracks.contains(sign*2)) return false;
    auto s=current;
    std::erase_if(s.clips,[&](auto& c){
        if (c.track==lane) {s.selected.erase(c.id);return true;}
        if (c.track*sign>lane*sign) c.track-=sign;
        return false;
    });
    while (s.tracks.contains(lane+sign)) {
        s.tracks[lane]=s.tracks.at(lane+sign);
        lane+=sign;
    }
    s.tracks.erase(lane);
    return commit(std::move(s));
}

bool Timeline::range(int frame,bool head) {
    auto s=current;
    if (frame<0) s.inPoint=s.outPoint=-1;
    else if (head) {
        s.inPoint=frame;
        if (s.outPoint<=frame) s.outPoint=-1;
    } else {
        s.outPoint=frame;
        if (s.inPoint>=frame) s.inPoint=-1;
    }
    return commit(std::move(s));
}

bool Timeline::retime(std::vector<Clip>& clips,double from,double to) {
    if (from==to) return true;
    if (!std::isfinite(to) || !std::isfinite(from) || from<1 || to<1 || to>240) return false;
    auto scale=[&](int f){return int(std::lround(f*to/from));};
    for (auto& c:clips) {
        // Quantize shared boundaries once so adjacent clips never overlap by a frame.
        int end=scale(c.end());
        c.start=scale(c.start);c.length=end-c.start;
        if (c.length<1) return false;
        c.in*=to/from; c.sourceLength=std::max(int(std::ceil(c.in-1e-8)),scale(c.sourceLength));
        if (c.reversedFromAsset>=0) c.reversedFromIn*=to/from;
        if(!c.fixed() && c.available(to,false)<c.length)
            c.sourceLength=std::max(c.sourceLength,int(std::ceil(c.clock.source(c.in/to,c.length/to)*to)));
        c.transform.fit(c.length/to);
        c.fadeIn=scale(c.fadeIn);c.fadeOut=scale(c.fadeOut);
    }
    return true;
}

bool Timeline::sequence(int width,int height,double rate,std::optional<bool> hdr) {
    auto s=current;
    s.hdr=hdr.value_or(s.hdr);
    if (!retime(s.clips,s.rate,rate)) return false;
    auto scale=[&](int f){return f<0?-1:int(std::lround(f*rate/s.rate));};
    if (rate!=s.rate) {
        s.markers.clear();
        for (auto& [at,m]:current.markers)
            if (!s.markers.emplace(scale(at),m).second) return false;
        s.inPoint=scale(s.inPoint);s.outPoint=scale(s.outPoint);
        if (s.inPoint>=0 && s.inPoint==s.outPoint) return false;
    }
    s.width=width;s.height=height;s.rate=rate;s.settingsLocked=true;
    return commit(std::move(s));
}
}
