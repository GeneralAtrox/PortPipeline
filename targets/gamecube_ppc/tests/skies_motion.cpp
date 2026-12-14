// SPDX-License-Identifier: GPL-2.0-or-later
// Offline GEAE8P regression. Compile with the integration's add-on and
// NativePort include paths, soal-assets.lib, soal-core.lib and d3dcompiler.lib.
// Run from the import_check.py fixture directory, passing decoded/bchara
// and game-addons/character-retarget. No game data goes into this checkout.
#include "render.cpp"
#include "solve.cpp"
#include "soal/assets/ModelTexture.h"
#include "soal/assets/OpeningModelMotion.h"
#include <fstream>
#include <filesystem>
#include <set>
#include <chrono>
namespace fs=std::filesystem;
namespace sa=soal::assets;
namespace {
// Recover the plane independently from the output joint positions. Measure
// its signed direction in the animated source thigh's local frame, so a
// spinning character or a camera cut is not mistaken for a solver flip.
struct Knees {
    U tested{},backward{},flips{},twisted{},shaft{},overflex{},degenerate{};
    float maxAngle{},minAlignment=1;
    V previous[2]{};
    // Only compare the ankle helpers that carry the shin shell. Imported
    // rigs with a shared ankle/boot are free to rotate the foot instead.
    static bool shaftAligned(const Rig& t,const Pose& p,const Limb& b){
        if(b.ankle==b.boot)return true;
        R shin=p[b.knee].r*t.bind[b.knee].r.normal().transpose();
        R shell=p[b.ankle].r*t.bind[b.ankle].r.normal().transpose();
        return dot(unit(shin.x),unit(shell.x))>.999f&&dot(unit(shin.y),unit(shell.y))>.999f&&
               dot(unit(shin.z),unit(shell.z))>.999f;
    }
    void check(const Rig& s,const Pose& q,const Rig& t,const Pose& p,int side,U tick){
        const auto& a=s.map.side[side];
        const auto& b=t.map.side[side];
        auto axis=[](const Rig& r,const Pose& pose,U start,U end){
            V segment=unit(r.bind[end].p-r.bind[start].p);
            V lateral=unit(cross({0,0,1},segment));
            return unit(pose[start].r*(r.bind[start].r.normal().transpose()*lateral));
        };
        V upper=unit(p[b.knee].p-p[b.hip].p),lower=unit(p[b.ankle].p-p[b.knee].p);
        V normal=cross(upper,lower);
        float angle=atan2f(length(normal),dot(upper,lower))*57.29578f;
        require(std::isfinite(angle));
        maxAngle=std::max(maxAngle,angle);
        ++tested;
        if(!shaftAligned(t,p,b))++shaft;
        if(angle>155.01f)++overflex;
        if(length(normal)<1.e-5f)++degenerate;
        V hinge=unit(normal);
        V src=unit(q[a.ankle].p-q[a.hip].p);
        V dst=unit(p[b.ankle].p-p[b.hip].p);
        // Undo just the change of chain direction via shortest-arc parallel
        // transport. Compare consecutive poles in the same moving frame.
        V ref=axis(s,q,a.hip,a.knee);
        V local=unit(hinge-(src+dst)*(dot(hinge,src)/std::max(1.e-6f,1+dot(src,dst))));
        V signedPole{dot(local,ref),dot(local,cross(src,ref)),dot(local,src)};
        minAlignment=std::min(minAlignment,signedPole.x);
        if(signedPole.x<=0)++backward;
        if(tick&&dot(previous[side],signedPole)<0)++flips;
        previous[side]=signedPole;
        if(dot(hinge,axis(t,p,b.hip,b.knee))<.999f||
           dot(hinge,axis(t,p,b.knee,b.ankle))<.999f)++twisted;
    }
};
}
#if __has_include("../skies_playable_humans/humans.h")
// Only the renderer uses these host services. Offline solves must never
// open files through host_data_folder or consult live party state.
Roster humans{};
FILE *selector_file(const char*,const char*){std::abort();}
FILE *human_file(int,const char*){std::abort();}
unsigned human_tier(int){std::abort();}
unsigned human_moon(int){std::abort();}
int human_special(int,unsigned){std::abort();}

// Optional --humans <game-addons/character-retarget> exercises the actual
// compiled donor slots and the two locally built playable-human rigs.
static U check_pair(const fs::path& donor,const fs::path& hero,bool fill){
    auto file=[](const fs::path& path){
        FILE* f=nullptr;
        require(!fopen_s(&f,path.string().c_str(),"rb")&&f);
        return std::unique_ptr<FILE,decltype(&fclose)>(f,fclose);
    };
    Rig s,t;Library source,motion;
    readRig(file(donor/"body.rig").get(),s,nullptr,nullptr);
    readRig(file(hero/"body.rig").get(),t,nullptr,nullptr);
    readMoves(file(donor/"moves.bin").get(),s,source);
    if(fill)readMoves(file(hero/"moves.bin").get(),t,motion);
    Knees check;
    for(U i=0;i<source.size();++i)if(!motion[i].frames&&source[i].frames){
        History history{};
        for(U tick=0;tick<source[i].frames;++tick){
            Pose q,p;
            for(U k=0;k<s.count;++k)q[k]=M::read(source[i].at(tick,k).data());
            solve(s,q,t,p,history,tick+1,i+1);
            for(int side=0;side<2;side++)check.check(s,q,t,p,side,tick);
        }
    }
    printf("%s -> %s %u knees backward %u flips %u twist %u shaft %u overflex %u degenerate %u min alignment %.6f\n",
        donor.filename().string().c_str(),hero.filename().string().c_str(),check.tested,check.backward,
        check.flips,check.twisted,check.shaft,check.overflex,check.degenerate,check.minAlignment);
    return !check.tested+check.backward+check.flips+check.twisted+check.shaft+check.overflex+check.degenerate;
}
int check_fills(const fs::path& packs){
    U errors=0;
    auto bosses=packs.parent_path()/"playable-humans";
    errors+=check_pair(packs/"enrique",bosses/"ramirez",true);
    errors+=check_pair(packs/"vyse",bosses/"galcian",true);
    for(auto pc:{"vyse","aika","fina","drachma","gilder","enrique"}){
        // Reverse routes solve matched party clips or fall back to the live boss pose.
        errors+=check_pair(packs/pc,packs/pc,false);
        for(auto boss:{"ramirez","galcian"})errors+=check_pair(bosses/boss,packs/pc,false);
    }
    return errors!=0;
}
#endif
int main(int argc,char** argv)try{
#if __has_include("../skies_playable_humans/humans.h")
    if(argc==3&&!strcmp(argv[1],"--humans"))return check_fills(argv[2]);
#endif
    if(argc<3)return 1;
    fs::path archive=argv[1],packs=argv[2];
    std::array<Rig,8> rigs;
    int i=0;
    for(auto name:{"vyse","aika","fina","drachma","gilder","enrique","fixture","characters/tinker"}){
        FILE* f=nullptr;
        auto path=(i==6?fs::path("."):packs)/name/"body.rig";
        fopen_s(&f,path.string().c_str(),"rb");
        printf("read %s ",name);fflush(stdout);
        require(f!=nullptr);
        readRig(f,rigs[i++],nullptr,nullptr);
        fclose(f);
        puts("ok");
    }
    U clips=0,allFrames=0,allSolves=0;
    std::array<Knees,8> checks{};
    for(int id=0;id<6;++id){
        auto& s=rigs[id];
        auto file=archive/("ma00"+std::to_string(id)+".mld");
        std::ifstream input(file,std::ios::binary);
        std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(input),{}};
        auto a=sa::ParseModelArchive(bytes).value();
        auto& entry=a.entries.at(0);
        auto& member=entry.models.at(0);
        auto c=std::ranges::find(member.chunks,sa::ModelArchiveChunkType::Geometry,&sa::ModelArchiveChunk::type);
        require(c!=member.chunks.end());
        auto g=sa::ParseTitleModelGeometryChunk(a.Data(c->offset,c->size),c->offset).value();
        std::set<size_t> seen;
        std::array<History,8> histories{};
        U frames=0,solves=0;
        double elapsed=0;
        float planted=0,worst=0,peak=0;
        double total=0;
        int soles=0;
        for(auto offset:entry.motions){
            if(!offset||!seen.insert(*offset).second)continue;
            size_t pos=*offset;
            require(pos<=a.bytes.size()&&a.bytes.size()-pos>=8);
            U size=0;
            for(int j=4;j<8;++j)size=size*256+a.bytes[pos+j];
            auto motion=sa::ParseTitleModelMotionChunk(a.Data(pos,size+8),g.objects.size(),pos);
            require(motion.has_value());
            for(U tick=0;tick<motion->frame_count;++tick){
                auto raw=sa::EvaluateTitleModelPose(g,&*motion,float(tick));
                Pose q;
                for(U k=0;k<s.count;++k)q[k]=M::read(raw.object_world.at(k).data());
                ++frames;
                for(int dst=0;dst<8;++dst)if(dst!=id){
                    auto& t=rigs[dst];
                    Pose p;
                    auto start=std::chrono::steady_clock::now();
                    solve(s,q,t,p,histories[dst],tick+1,U(pos));
                    elapsed+=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
                    ++solves;
                    for(int side=0;side<2;++side)checks[dst].check(s,q,t,p,side,tick);
                    for(U v=0;v<t.vertices.size();++v){
                        V point=t.point(p,v);
                        require(sane(point));
                        peak=std::max(peak,length(point-p[t.map.pelvis].p));
                    }
                    if(id<2&&dst==1-id)for(int side=0;side<2;++side){
                        float d=fabsf(s.lowest(q,side)-t.lowest(p,side));
                        if(d>worst&&d>.0001f)
                            printf("source %d motion %zu tick %u side %d sole error %.7f\n",id,pos,tick,side,d);
                        if(s.lowest(q,side)<s.floor+.4f)planted=std::max(planted,d);
                        worst=std::max(worst,d);
                        total+=d;++soles;
                    }
                }
            }
        }
        clips+=U(seen.size());allFrames+=frames;allSolves+=solves;
        require(worst<.0001f&&peak<20.f);
        printf("source %d, %zu clips %u frames %u solves, %.2f us, peak radius %.3f, swap sole mean %.7f max %.7f planted %.7f\n",
            id,seen.size(),frames,solves,elapsed/solves,peak,soles?total/soles:0,worst,planted);fflush(stdout);
    }
    U knees=0,errors=0;
    for(const auto& m:checks){
        printf("target %td: %u knees backward %u flips %u twist %u shaft %u overflex %u degenerate %u max %.4f min dot %.6f\n",
               &m-checks.data(),m.tested,m.backward,m.flips,m.twisted,m.shaft,m.overflex,
               m.degenerate,m.maxAngle,m.minAlignment);
        knees+=m.tested;
        errors+=m.backward+m.flips+m.twisted+m.shaft+m.overflex+m.degenerate;
    }
    printf("%u clips, %u frames, %u solves, %u knees, %u errors\n",clips,allFrames,allSolves,knees,errors);
    // Every source goes to the other five actors plus the fixture and Tinker.
    return errors||clips!=151||allFrames!=13217||allSolves!=7*allFrames||knees!=2*allSolves;
}catch(const std::exception& e){puts(e.what());return 2;}
