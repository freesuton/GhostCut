#include "Typeset.h"
#include "Effects.h"
#include "Analysis.h"
#include <QColor>
#include "TransformIO.h"
#include "Media.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QRegularExpression>
#include <QStandardPaths>
#include <algorithm>

double media::standardRate(double rate) {
    if (rate<=1) return 30;
    constexpr double rates[]={23.976,24,25,29.97,30,50,59.94,60,100,119.88,120};
    return *std::min_element(std::begin(rates),std::end(rates),[rate](double a,double b){
        return std::abs(a-rate)<std::abs(b-rate);
    });
}

QString media::tool(QString name) {
#ifdef Q_OS_WIN
    return QCoreApplication::applicationDirPath() + "/" + name + ".exe";
#else
    return QStandardPaths::findExecutable(name);
#endif
}

std::optional<double> media::meanLevelDB(const QString& path,double startSec,double durationSec) {
    if (durationSec<=0.01 || !QFileInfo::exists(path)) return std::nullopt;
    QProcess p;
    p.start(tool("ffmpeg"),{"-nostdin","-hide_banner","-protocol_whitelist","file",
        "-ss",QString::number(std::max(0.,startSec),'f',6),"-t",QString::number(durationSec,'f',6),
        "-i",path,"-map","0:a:0","-af","volumedetect","-f","null","-"});
    if (!p.waitForFinished(15000) || p.exitCode()) return std::nullopt;
    const auto err=QString::fromUtf8(p.readAllStandardError());
    static const QRegularExpression rx(R"(mean_volume:\s*(-?\d+(?:\.\d+)?)\s*dB)");
    const auto m=rx.match(err);
    if (!m.hasMatch()) return std::nullopt;
    const double db=m.captured(1).toDouble();
    return std::isfinite(db) && db>-80. ? std::optional<double>(db) : std::nullopt;
}

Asset media::probe(const QString& path, const QByteArray& json) {
    auto root = QJsonDocument::fromJson(json).object();
    Asset a;
    a.path = path;
    a.name = QFileInfo(path).fileName();
    for (auto stream : root["streams"].toArray()) {
        auto s = stream.toObject();
        if (s["codec_type"] == "video" && !s["disposition"].toObject()["attached_pic"].toInt()) {
            a.video = true;
            a.metadata["transfer"]=s["color_transfer"].toString();
            auto rate=s["avg_frame_rate"].toString().split('/');
            int rotation=s["tags"].toObject()["rotate"].toString().toInt();
            for (auto entry:s["side_data_list"].toArray()) {
                const auto data=entry.toObject();
                if (data.contains("rotation")) rotation=data["rotation"].toInt();
            }
            bool portrait=std::abs(rotation%180)==90;
            a.metadata["width"]=s[portrait?"height":"width"].toInt();
            a.metadata["height"]=s[portrait?"width":"height"].toInt();
            a.metadata["fps"]=rate.value(1).toDouble()>0?rate.value(0).toDouble()/rate.value(1).toDouble():0;
        }
        if (s["codec_type"] == "audio") a.audio = true;
    }
    auto format = root["format"].toObject();
    QString fmt = format["format_name"].toString();
    a.still = a.video && !a.audio && (fmt.startsWith("image2") || fmt.endsWith("_pipe") || fmt=="bmp");
    double seconds = a.still ? 5 : format["duration"].toString().toDouble();
    if (seconds>0 && seconds<=86400) a.frames = std::max(1,int(seconds*gc::fps+1e-6));
    a.metadata["duration"]=seconds;
    return a;
}

QStringList media::render(const gc::State& state, const QList<Asset>& assets, bool preview,
                          const QString& graphPath, const QString& output,bool rangeOnly,QVariantMap options,int partFrames,const QString& manifest) {
    const bool part=partFrames>0;
    const bool intermediate=part && !preview;
    const bool wav=!preview && options["format"]=="wav";
    const bool hdr=state.hdr && !wav && !(preview && options["sdr_preview"].toBool());
    const bool sound=preview || wav || options.value("audio",true).toBool();
    const bool hevc=hdr || (!preview && options["codec"]=="HEVC");
    const bool web=options["quality"]=="Web";
    auto clips = state.clips;
    if (clips.empty() && !part) return {};
    std::sort(clips.begin(),clips.end(),[](auto& a,auto& b){
        return a.track==b.track ? a.start<b.start : a.track<b.track;
    });
    const auto rate=QString::number(state.rate,'g',12);
    const auto sec = [&](double frame){return QString::number(double(frame)/state.rate,'f',8);};
    const double ratio=preview?std::min(1.,960./std::max(state.width,state.height)):1.;
    const QString size=QString("%1x%2").arg(std::max(2,qRound(state.width*ratio/2)*2))
        .arg(std::max(2,qRound(state.height*ratio/2)*2));
    QSize canvas(std::max(2,qRound(state.width*ratio/2)*2),std::max(2,qRound(state.height*ratio/2)*2));
    int frames = partFrames;
    for (auto& c : clips) frames=std::max(frames,c.end());
    if (!manifest.isEmpty()) clips.clear();
    std::erase_if(clips,[&](auto& c){return !state.enabled(c.track) || assets.at(c.asset).missing || (assets.at(c.asset).generated && c.title.empty() && !c.solid);});
    auto plan=fx::overlaps(state,clips);
    std::erase_if(clips,[&](auto& c){return (wav && c.track>0) || (!sound && c.track<0);});
    QStringList args{"-nostdin","-hide_banner","-loglevel","error","-n","-filter_complex_threads","2"};
    QStringList filters;
    filters << QString("color=c=black:s=%1:r=%2:d=%3[base]").arg(size).arg(rate).arg(sec(frames));
    filters << "anullsrc=r=48000:cl=stereo:d="+sec(frames)+"[silence]";
    QString picture = "[base]", audio = "[silence]";
    int channels = 1,extraInputs=0;
    for (int i=0;i<int(clips.size());++i) {
        auto c=clips[i];
        auto edge=plan[c.id];
        c.in=c.sourceAt(-edge.lead,state.rate);
        c.start-=edge.lead;c.length+=edge.lead+edge.tail;
        auto effects=typeset::unpack(c.effects);
        const auto& a = assets.at(c.asset);
        const auto index = QString::number(i+extraInputs);
        QString audioSource="["+index+":a:0]";
        args << "-threads" << "2" << "-protocol_whitelist" << "file";
        if (!c.title.empty()) {
            auto style=typeset::unpack(c.title);
            auto glyph=typeset::raster(style,canvas,QFileInfo(graphPath).absolutePath());
            if (glyph.path.isEmpty()) return {};
            args << "-loop" << "1" << "-framerate" << rate << "-t" << sec(c.length) << "-i" << glyph.path;
            int x=qRound(style["x"].toDouble(.5)*canvas.width()-glyph.size.width()/2.);
            int y=qRound(style["y"].toDouble(.5)*canvas.height()-glyph.size.height()/2.);
            QString tag="[v"+index+"]";
            QString alpha=fx::video(c,state.rate,canvas,effects,edge,hdr);
            filters << "["+index+":v]format=rgba"+alpha+",setpts=PTS-STARTPTS+"+QString::number(c.start)+"[title"+index+"]";
            filters << picture+"[title"+index+"]overlay="+QString::number(x)+":"+QString::number(y)+
                ":eof_action=pass:repeatlast=0:enable='between(n,"+QString::number(c.start)+","+QString::number(c.end()-1)+")'"+tag;
            picture=tag;continue;
        }
        double stop=c.sourceAt(c.length,state.rate);
        double preroll=0;
        if(c.track>0 && !a.still && !c.solid) {
            // Include the source frame spanning a fractional cut, then discard
            // only its elapsed presentation time. Audio seeks to the exact cut.
            double nativeRate=a.metadata["fps"].toDouble();
            double step=nativeRate>0?state.rate/nativeRate:1.;
            double start=std::floor(c.in/step+1e-8)*step;
            preroll=std::max(0.,c.clock.span(start/state.rate,c.in/state.rate));
            c.in=start;
            stop=std::ceil(stop/step-1e-8)*step;
        }
        double from=c.clock.reverse?std::max(0.,c.sourceLength-stop):c.in;
        if(c.solid) {
            auto color=effects["color"].toObject();
            auto value=QColor::fromRgbF(color["r"].toDouble(),color["g"].toDouble(),color["b"].toDouble()).name().mid(1);
            args<<"-f"<<"lavfi"<<"-i"<<"color=c=0x"+value+":s="+size+":r="+rate+":d="+sec(c.length);
        }else{
            QString source=a.path;
            const double originalFrom=from;
            if(c.track<0 && c.usesStem()){
                auto request=analysis::interval(clips[i],a,state.rate,edge);
                qint64 origin=0;
                auto file=analysis::stem(request,QString::fromStdString(c.separation),origin);
                if(!file.isEmpty()) {
                    source=file;
                    from=std::max(0.,from-state.rate*origin/48000.);
                }else if(!preview)return {};
            }
            if (a.still)args<<"-loop"<<"1"<<"-framerate"<<rate;
            else if(from)args<<"-ss"<<sec(from);
            double len=a.still?c.length:c.clock.freeze?std::max(1,qRound(state.rate)):std::max(.0001,stop-c.in);
            args<<"-t"<<sec(len)<<"-i"<<source;
            if(c.track<0 && source!=a.path && c.voiceAmount>0 && c.voiceAmount<100) {
                args<<"-threads"<<"2"<<"-protocol_whitelist"<<"file"<<"-ss"<<sec(originalFrom)<<"-t"<<sec(len)<<"-i"<<a.path;
                auto dry=QString::number(i+(++extraInputs));
                auto blend="[blend"+index+"]";
                filters<<audioSource+"["+dry+":a:0]amix=inputs=2:duration=first:normalize=0:weights='"
                    +QString::number(c.voiceAmount/100)+" "+QString::number(1-c.voiceAmount/100)+"'"+blend;
                audioSource=blend;
            }
        }
        if (c.track>0) {
            const QString tag="[v"+index+"]";
            auto grade=gradeFilter(effects,a.metadata["transfer"].toString(),hdr,graphPath);
            if(grade=="error")return {};
            QString freeze=c.clock.freeze?",trim=end_frame=1":"";
            double aspect=a.metadata["width"].toDouble()/std::max(1.,a.metadata["height"].toDouble());
            auto stabilize=analysis::warp(clips[i],state.rate,aspect,edge.lead,c.length);
            auto motion=motion::filter(c.transform,state.rate,size);
            if(hdr)motion.replace("format=yuva444p,","format=yuva444p10le,");
            QString align=preroll>1e-8 && !c.clock.freeze
                ?",settb=AVTB,setpts=PTS-"+QString::number(preroll,'f',9)+"/TB":"";
            const QString scaleFlags=preview?":flags=fast_bilinear":"";
            filters<<"["+index+":V:0]"+fx::clock(c,state.rate,true)+align+",fps="+rate+":start_time=0"+freeze+
                ",scale="+size+":force_original_aspect_ratio=decrease:force_divisible_by=2"+scaleFlags+",setsar=1,"
                "tpad=stop_mode=clone:stop_duration="+sec(c.length+1)+",trim=end_frame="+QString::number(c.length)
                +stabilize+grade+fx::video(c,state.rate,canvas,effects,edge,hdr)+motion+",setpts=PTS+"+QString::number(c.start)+"[layer"+index+"]";
            auto layer=fx::shadow("[layer"+index+"]",index,filters,effects,canvas,hdr);
            filters<<picture+layer+"overlay=(W-w)/2:(H-h)/2:eof_action=pass:repeatlast=0:"
                "enable='between(n,"+QString::number(c.start)+","+QString::number(c.end()-1)+")'"+tag;
            picture=tag;
        } else {
            const QString tag="[a"+index+"]";
            filters<<audioSource+fx::clock(c,state.rate,false)+",aresample=48000,"
                "aformat=channel_layouts=stereo,apad,atrim=end_sample="+QString::number(qRound64(c.length*48000./state.rate))
                +fx::audio(c,state,effects,edge)+",volume="+QString::number(c.gain+state.tracks.at(c.track).gain)+"dB,adelay="+QString::number(qRound64(c.start*48000./state.rate))+"S:all=1"+tag;
            audio += tag;
            ++channels;
        }
    }
    if (!manifest.isEmpty()) {
        // Lossless full-resolution intermediates share the original sequence clock.
        args<<"-protocol_whitelist"<<"file"<<"-f"<<"concat"<<"-safe"<<"1"<<"-i"<<manifest;
        filters.clear();
        filters<<"[0:v]settb=expr=1/("+rate+"),setpts=N[base]";
        filters<<"[0:a]asetpts=N/SR/TB[silence]";
        extraInputs=1;
    }
    if (!wav && !state.captionTrack.empty() && !typeset::unpack(state.captionTrack)["hidden"].toBool()) {
        auto stream=typeset::captionStream(state,assets,canvas,frames,graphPath);
        if(stream.isEmpty())return {};
        args << "-protocol_whitelist" << "file" << "-f" << "concat" << "-safe" << "0" << "-i" << stream;
        filters << "["+QString::number(clips.size()+extraInputs)+":v]fps="+rate+",format=rgba[subs]";
        filters << picture+"[subs]overlay=0:0:eof_action=pass:repeatlast=0[captioned]";
        picture="[captioned]";
    }
    filters << audio+"amix=inputs="+QString::number(channels)+":duration=first:normalize=0[out]";
    // Trim after compositing to preserve fades that straddle either boundary.
    QString soundtrack="[out]";
    if (rangeOnly && !preview) {
        int first=std::max(0,state.inPoint);
        int last=state.outPoint<0?frames:std::min(frames,state.outPoint);
        if (last<=first) return {};
        filters << picture+QString("trim=start_frame=%1:end_frame=%2,setpts=PTS-STARTPTS[region]").arg(first).arg(last);
        filters << soundtrack+QString("atrim=start_sample=%1:end_sample=%2,asetpts=PTS-STARTPTS[mix]")
            .arg(qRound64(first*48000./state.rate)).arg(qRound64(last*48000./state.rate));
        picture="[region]"; soundtrack="[mix]"; frames=last-first;
    }
    if(hdr)for(auto& filter:filters)filter.replace(":eof_action=pass",":format=yuv420p10:eof_action=pass");
    int encodedWidth=canvas.width(),encodedHeight=canvas.height();
    if(wav)filters<<picture+"nullsink";
    else if(!preview && !intermediate) {
        int height=options["height"].toInt();
        QString shape=options["shape"].toString();
        double tall=shape=="vertical"?16./9:shape=="square"?1:shape=="portrait"?1.25:0;
        double x=std::clamp(options.value("x",.5).toDouble(),0.,1.),y=std::clamp(options.value("y",.5).toDouble(),0.,1.);
        auto even=[](double v){return 2*std::max(1,qRound(v/2));};
        if(height<0 || height>8192)return {};
        if(tall || height) {
            int w=tall?even(height?height:std::min(state.width,state.height)):even(double(height)*state.width/state.height);
            int h=tall?even(w*tall):even(height);
            if(w>16384 || h>16384)return {};
            encodedWidth=w;encodedHeight=h;
            int cw=even(std::min(double(state.width),double(state.height)*w/h)),ch=even(std::min(double(state.height),double(state.width)*h/w));
            int left=std::clamp(qRound(x*state.width-cw*.5),0,std::max(0,state.width-cw));
            int top=std::clamp(qRound(y*state.height-ch*.5),0,std::max(0,state.height-ch));
            filters<<picture+QString("crop=%1:%2:%3:%4,scale=%5:%6:flags=lanczos,setsar=1[output]").arg(cw).arg(ch).arg(left).arg(top).arg(w).arg(h);
            picture="[output]";
        }
    }
    if(hdr){
        filters<<picture+"format=yuv420p10le,setparams=range=tv:color_primaries=bt2020:color_trc=arib-std-b67:colorspace=bt2020nc[hlg]";
        picture="[hlg]";
    } else if(!wav && !intermediate) {
        filters<<picture+"format=yuv420p,setparams=range=tv:color_primaries=bt709:color_trc=bt709:colorspace=bt709[sdr]";
        picture="[sdr]";
    }
    if(!sound)filters<<soundtrack+"anullsink";
    else if(!preview && !intermediate && options.contains("loudness")) {
        int target=std::clamp(options["loudness"].toInt(),-40,-5);
        filters<<soundtrack+"loudnorm=I="+QString::number(target)+":TP=-1.5:LRA=11,aresample=48000[norm]";
        soundtrack="[norm]";
    }
    QFile graph(graphPath);
    QByteArray content=filters.join(";\n").toUtf8();
    if(!graph.open(QIODevice::WriteOnly) || graph.write(content)!=content.size() || !graph.flush())return {};
    args<<"-/filter_complex"<<graphPath;
    if (const int threads=options.value("threads").toInt(); threads>0)
        args<<"-threads"<<QString::number(threads);
    if(!wav)args<<"-map"<<picture;
    if(sound)args<<"-map"<<soundtrack;
    args<<"-t"<<sec(frames);
    if (intermediate) {
        args<<"-c:v"<<"ffv1"<<"-threads"<<"2"<<"-pix_fmt"<<(hdr?"yuv420p10le":"yuv420p")
            <<"-c:a"<<"pcm_f32le"<<"-ar"<<"48000"<<"-f"<<"nut";
    } else if(wav)args<<"-c:a"<<"pcm_s24le"<<"-ar"<<"48000";
    else {
        QString hw=options["backend"].toString();
        if(!QStringList{"nvenc","qsv","amf"}.contains(hw))hw.clear();
        QString encoder=hw.isEmpty()?(hevc?"libx265":"libx264"):(hevc?"hevc_":"h264_")+hw;
        args<<"-c:v"<<encoder<<"-pix_fmt"<<(hdr?(hw.isEmpty()?"yuv420p10le":"p010le"):"yuv420p");
        if(hw.isEmpty()){
            args<<"-preset"<<(preview?"ultrafast":"veryfast")<<"-crf"<<(preview?"24":web?"25":"18");
            if(hevc)args<<"-x265-params"<<(hdr?"pools=4:log-level=error:colorprim=9:transfer=18:colormatrix=9":"pools=4:log-level=error");
        }else args<<"-b:v"<<QString::number(qRound64(double(encodedWidth)*encodedHeight*std::min(state.rate,60.)*(web?.085:.2)*(hevc?.62:1)));
        if(hevc)args<<"-tag:v"<<"hvc1";
        if(hdr)args<<"-bsf:v"<<"hevc_metadata=colour_primaries=9:transfer_characteristics=18:matrix_coefficients=9"
                   <<"-color_primaries"<<"bt2020"<<"-colorspace"<<"bt2020nc"<<"-color_trc"<<"arib-std-b67"<<"-color_range"<<"tv";
        else args<<"-color_primaries"<<"bt709"<<"-colorspace"<<"bt709"<<"-color_trc"<<"bt709"<<"-color_range"<<"tv";
        args<<"-g"<<(preview?"15":"60");
        if (part) {
            // Compress the continuous soundtrack only once, after joining the parts.
            args<<"-bf"<<"0"<<"-c:a"<<"pcm_s16le"<<"-ar"<<"48000";
        } else {
            if(sound)args<<"-c:a"<<"aac"<<"-b:a"<<"192k";
            args<<"-movflags"<<"+faststart";
        }
    }
    args<<"-progress"<<"pipe:1"<<output;
    return args;
}
