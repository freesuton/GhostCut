#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace gc {
// The Mac document stores times in seconds relative to the clip, not the sequence.
struct Move {
    enum Mode { In, InOut, Out } mode=In;
    double from=0;
    std::array<double,4> points{};
    bool smooth=true;
    bool operator==(const Move&) const = default;
    static Move starter(Mode mode,double from,double length) {
        const double m=std::min(std::clamp(length/4,0.5,2.),length/2);
        return {mode,from,{0,mode==Out?0:m,mode==In?length:length-m,length}};
    }
    void fit(double length,double shift=0) {
        double previous=0;
        for (auto& p:points) previous=p=std::clamp(p-shift,previous,length);
    }
    double amount(double time) const {
        bool returning=mode==Out || (mode==InOut && time>=points[2]);
        int i=returning?2:0;
        double span=points[i+1]-points[i];
        double t=span>1e-6?std::clamp((time-points[i])/span,0.,1.):double(time>=points[i]);
        if (smooth) t=t*t*(3-2*t);
        return returning?1-t:t;
    }
};

struct Framing {
    double scale=1,x=0,y=0;
    bool operator==(const Framing&) const = default;
    double limit(double v) const {
        return scale>1.001?std::clamp(v,(1-scale)/2,(scale-1)/2):v;
    }
};
struct Transform : Framing {
    std::optional<Move> zoom,xMove,yMove;
    bool operator==(const Transform&) const = default;
    void clampOffsets() {
        x=limit(x);y=limit(y);
        if (xMove) xMove->from=limit(xMove->from);
        if (yMove) yMove->from=limit(yMove->from);
    }
    void fit(double length,double shift=0) {
        for (auto m:{&zoom,&xMove,&yMove}) if (*m) (*m)->fit(length,shift);
    }
    void resize(double ratio) {
        for (auto m:{&zoom,&xMove,&yMove}) if (*m)
            for (auto& p:(*m)->points) p*=ratio;
    }
    Framing at(double time) const {
        const double k=zoom?zoom->amount(time):1;
        const double start=zoom?zoom->from:1;
        Framing result;
        result.scale=start+(scale-start)*k;
        const double offset=start>1.001 && scale>1.001?(result.scale-1)/(scale-1):k;
        auto pos=[&](double v,const std::optional<Move>& m) {
            return result.limit(m?m->from+(limit(v)-m->from)*m->amount(time):limit(v)*offset);
        };
        result.x=pos(x,xMove);result.y=pos(y,yMove);
        return result;
    }
};
}
