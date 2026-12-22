#pragma once
#include <algorithm>
#include <cmath>
#include <array>
#include <random>
#include <string_view>
#include <vector>
enum class Setup { Plain, Armed, Attached, Table, Avatar, Unsupported };
#include "catalog.hpp"

namespace enemies {
constexpr bool authority(bool network,bool gameMode,bool knownConnection,bool client){
    return !network || (gameMode && knownConnection && !client);
}
// Equipment-table setup can leave plain pawns invisible even with the correct AI unit.
constexpr bool compatibleSetup(Setup slot,Setup donor,bool tableRoute=false){
    return slot==donor || ((slot==Setup::Armed || (slot==Setup::Table && tableRoute)) && donor==Setup::Plain);
}
constexpr bool bridge(Setup slot,Setup donor,bool needsWeapon,bool tableRoute=false){
    return slot!=donor && compatibleSetup(slot,donor,tableRoute) && !needsWeapon;
}
constexpr bool idleMontage(std::wstring_view name){
    return name==L"MNT_BO008_Idle" || name==L"MNT_BO000_Idle" ||
           name==L"MNT_EN006_Base_Idle" || name==L"MNT_EN006_Idle" ||
           name==L"MNT_BO005_Idle";
}
// Use game time, so pauses and loading stalls cannot satisfy this window.
struct Stall {
    float since=-1, last=-1, x=0,y=0,z=0;
    unsigned attempts=0;
    bool engaged=false;
    bool sample(float now,bool idle,bool same,float px,float py,float pz,bool canAttempt=true){
        if(!same){ attempts=0; engaged=false; }
        if(!idle || !(now>=0)){ since=-1; return false; }
        float dx=px-x,dy=py-y,dz=pz-z;
        if(!same || since<0 || now<last || now-last>1.6f || dx*dx+dy*dy+dz*dz>25){
            since=now; x=px; y=py; z=pz;
        }
        last=now;
        if(!canAttempt || now-since<(engaged ? 0.45f : attempts>=2 ? 3.f : 6.f)) return false;
        ++attempts; since=-1;
        return true;
    }
};
// Only single openers present in the equipped library. No rush loops or summons.
inline std::wstring_view opener(std::wstring_view pawn,bool visible,float distance,float dz,float yaw){
    if(!visible || !(distance>10 && distance<=2200 && std::abs(dz)<=550 && std::abs(yaw)<=20)) return {};
    if(pawn==L"BC_BO008_01_C")
        return distance<=510 ? L"ACT_BO008_AttackSwingDown" : L"";
    if(pawn.starts_with(L"BC_BO008_"))
        return distance<=850 ? L"ACT_BO008_AttackSwingDown" : L"";
    if(pawn.starts_with(L"BC_BO000_"))
        return distance<=1150 ? L"ACT_BO000_Attack_HeadButt" : L"ACT_BO000_Attack_Poison";
    if(pawn.starts_with(L"BC_BO005_") || pawn.starts_with(L"BC_EN006_"))
        return distance<=650 ? L"ACT_EN006_Attack_Claw_01" : L"ACT_EN006_Attack_FireBall";
    return {};
}
// Layer 0 only. Reject any event flags, including Interruptible and protected states.
constexpr bool treeRecoveryIdle(std::wstring_view action,std::wstring_view montage,int layer,unsigned flags,unsigned attempt){
    return attempt>0 && layer==0 && flags==0 && idleMontage(montage) &&
        action.starts_with(L"ACT_") && action.substr(4)==montage.substr(4);
}
constexpr bool repairKey(int cmd,bool selfMatches,bool unitMatches,bool empty){
    return cmd==2 && selfMatches && unitMatches && empty;
}
constexpr bool combatRetry(int command,int relation,int ordered,int active,int alive,int attackable,bool matchingAttack=false){
    return (command==0 || command==1 || command==2 || command==254) &&
           relation==1 && (ordered==0 || (ordered==1 && command==2 && matchingAttack)) && active==1 && alive==1 && attackable==1;
}
struct Point {float x,y,z;};
inline float planar(Point a,Point b){ return std::hypot(a.x-b.x,a.y-b.y); }
// Only pursue a stationary goal for one short leg. Never follow across the map.
inline Point approachGoal(Point feet,Point target,float stop){
    float d=planar(feet,target);
    if(!(d>stop && d<4500)) return feet;
    float t=std::min(d-stop,900.f)/d;
    return {feet.x+t*(target.x-feet.x),feet.y+t*(target.y-feet.y),feet.z};
}
inline Point butcherGoal(Point feet,Point target){
    float d=planar(feet,target);
    return approachGoal(feet,target,std::max(300.f,d-520.f));
}
inline float facingError(Point from,Point to,float yaw){
    return std::remainder(std::atan2(to.y-from.y,to.x-from.x)*57.2957795f-yaw,360.f);
}
inline bool shouldTurn(int visible,float distance,float error){
    return visible==1 && distance>=10 && distance<4500 && std::abs(error)>15 && std::abs(error)<=180;
}
// With no path, allow only a small, level step using normal walking collision.
inline bool shortStep(Point start,Point end,Point middle){
    float length=planar(start,end);
    Point half{(start.x+end.x)/2,(start.y+end.y)/2,start.z};
    return length>=60 && length<=220 && std::abs(end.z-start.z)<=45 &&
           planar(half,middle)<=35 && std::abs(middle.z-start.z)<=45;
}
// Limit input to a single checked segment. Stop on drift or a moving target.
inline bool strideAllowed(Point start,Point goal,Point now,Point target,float elapsed,float stop){
    float leg=planar(start,goal), left=planar(now,goal);
    return elapsed>=0 && elapsed<0.7f && leg>=60 && leg<=220 && left>22 &&
        planar(now,start)+left<=leg+12 && std::abs(now.z-start.z)<=45 &&
        planar(now,target)>stop && planar(goal,target)+12<planar(now,target) &&
        planar(now,target)<4500;
}
inline Point stepGoal(Point feet,Point target,float radius,bool retry){
    float d=planar(feet,target);
    float x=d>1?(target.x-feet.x)/d:1, y=d>1?(target.y-feet.y)/d:0;
    float forward=d>radius+350?144.f:0.f;
    float side=(retry?-1.f:1.f)*(forward?96.f:175.f);
    return {feet.x+forward*x-side*y,feet.y+forward*y+side*x,feet.z};
}
constexpr int family(std::wstring_view n) {
    if (!n.starts_with(L"SA_") && !n.starts_with(L"BC_")) return -1;
    n.remove_prefix(3);
    if (n.starts_with(L"Ex_") || n.starts_with(L"ex_")) n.remove_prefix(3);
    if (n.starts_with(L"EN") || n.starts_with(L"BO")) {
        if (n.size()<6 || n[2]!='0' || n[5]!='_') return -1;
        for(int i:{3,4}) if(n[i]<'0' || n[i]>'9') return -1;
        return (n[0]=='B'?100:0)+(n[3]-'0')*10+n[4]-'0';
    }
    int id=200;
    for(auto prefix:{L"AE",L"BHM",L"BoB_",L"EAE_",L"HM",L"UCR"}) {
        if(n.starts_with(prefix)) return id;
        ++id;
    }
    return -1;
}
constexpr bool target(std::wstring_view n) {
    return n.starts_with(L"SA_") && family(n)>=0 && !n.contains(L"Ally");
}
constexpr auto basename(std::wstring_view path) { return path.substr(path.rfind(L'/')+1); }
constexpr bool scripted(std::wstring_view n) {
    return family(n)==107 || family(n)==112 || n.contains(L"_BO07_") || n.contains(L"_BO007") || n.contains(L"_BO012");
}
#ifdef TRACE_BUTCHER
constexpr bool traceButcher=true;
#else
constexpr bool traceButcher=false;
#endif
constexpr bool tracePawn(std::wstring_view n) {
    return (traceButcher && n.starts_with(L"BC_BO000_00")) || n==L"BC_BO005_00_C" || n==L"BC_BO005_01_C" || n==L"BC_BO000_01_C" ||
           n==L"BC_BO008_00_EX_C" || n==L"BC_BO008_01_C" || n==L"BC_EN006_02_C" ||
           n==L"BC_EN006_09_C" || n==L"BC_EN006_CQE_C" || n==L"BC_EN006_07_C";
}
// Only these four families use the corresponding SetAttackTargetRule task.
constexpr bool ruleTask(std::wstring_view pawn,std::wstring_view task){
    return tracePawn(pawn) && task.size()==std::wstring_view(L"BTT_BO008_SetAttackTargetRule_C").size() &&
        task.starts_with(L"BTT_") && task.substr(4,5)==pawn.substr(3,5) &&
        task.substr(9)==L"_SetAttackTargetRule_C";
}
struct RuleWait {
    float since=-1,last=-1;
    bool sample(float now,bool same,bool blocked){
        if(!blocked || !std::isfinite(now) || now<0){ since=-1; return false; }
        if(!same || since<0 || now<last || now-last>1.6f) since=now;
        last=now;
        if(now-since<1.4f) return false;
        since=-1;
        return true;
    }
};
constexpr bool inactivePawn(std::wstring_view n){return n==L"BC_EN014_00_C" || n==L"BC_EN006_07_C" || (!traceButcher && n==L"BC_BO008_01_C");}
constexpr bool eligible(std::wstring_view path) {
    auto n=basename(path);
    auto id=family(n);
    if (n.contains(L"EN014_00_") || (!traceButcher && n.contains(L"BO008_01_")) || n.contains(L"EN006_07_") || !target(n) || scripted(n) || id==99 || id==199) return false;
    if(id>=202 || n.contains(L"_SB_") || n.contains(L"_BO0") && id<100 ||
       n.contains(L"EN012_D") || n.contains(L"Tutorial") || n.contains(L"_K_")) return false;
    return path.contains(L"/Spawner/Child/") || id==200 || id==201 ||
           path.contains(L"/CoopEXQuest/") || id==14;
}
constexpr bool flyer(int id){return id==3 || id==13;}
// Give every family one place in the draw, regardless of template count.
// Reuse scratch space across spawners. Each family has a shuffled linked list.
struct Draw {
    std::array<size_t,206> head;
    std::array<int,8> history{-1,-1,-1,-1,-1,-1,-1,-1};
    size_t cursor=0;
    void remember(int id){history[cursor++%history.size()]=id;}
    std::vector<size_t> indices, next, order;
    std::vector<int> families;
    template<class Entries>
    void shuffle(const Entries& entries,int previous,std::mt19937& rng,int lastSpawn=-1){
        const auto n=entries.size();
        head.fill(n);
        indices.resize(n);
        next.resize(n);
        families.clear();
        order.clear();
        for(size_t i=0;i<n;++i) indices[i]=i;
        std::shuffle(indices.begin(),indices.end(),rng);
        for(auto i:indices){
            int id=entries[i].family;
            if(id<0 || id>=int(head.size())) continue;
            if(head[id]==n) families.push_back(id);
            next[i]=head[id];
            head[id]=i;
        }
        // Exponential races preserve relative weights even when incompatible
        // families get skipped later. No family is removed from the draw.
        std::array<double,206> score;
        std::exponential_distribution<double> race(1.0);
        for(int id:families){
            auto count=std::count(history.begin(),history.end(),id);
            score[id]=race(rng)*(1+count*count)*(id==previous?4:1)*(id==lastSpawn?5:1);
        }
        std::sort(families.begin(),families.end(),[&](int a,int b){return score[a]<score[b];});
        for(int id:families)
            for(auto i=head[id];i!=n;i=next[i]) order.push_back(i);
    }
};
constexpr float lift(int source,int donor){return !flyer(source) && flyer(donor)?180.f:0.f;}

// Never undo a reroll during a later idle refresh. On a respawn
// the original class is a last resort when it is the only alternative.
template<class T>
constexpr bool candidate(T donor,T current,T last,T original,int pass){
    return donor!=current && donor!=last && (pass==2 || donor!=original);
}

// Limit early commitments to a single specialist while the global deck
// is still arriving. This changes priority only, never eligibility.
struct InitialMix {
    std::array<size_t,206> fixed{};
    size_t slots=0;
    bool crowded(int family) const {
        return family>=0 && family<int(fixed.size()) && fixed[family]*10>slots;
    }
    void record(int family,bool specialist){
        ++slots;
        if(specialist && family>=0 && family<int(fixed.size())) ++fixed[family];
    }
};
// Only a unit retained for this exact spawn point constrains a new draw.
template<class T> struct UnitBinding {
    T type{};
    bool blocked=false;
    void observe(T cls,bool occupied){
        if(occupied || !cls || (type && type!=cls)) blocked=true;
        type=cls;
    }
    bool accepts(T requested,T fallback={}) const {
        return !blocked && (!type || type==(requested?requested:fallback));
    }
};
// A spawner can drop its array entry immediately after possession.
template<class Weak> struct Residents {
    std::vector<Weak> pawns;
    template<class P> void remember(P* p){
        if(p && std::none_of(pawns.begin(),pawns.end(),[p](auto& w){return w.Get()==p;}))
            pawns.emplace_back(p);
    }
    bool live(){
        std::erase_if(pawns,[](auto& w){return !w.Get();});
        return !pawns.empty();
    }
};
struct Cycle {
    bool occupied=false;
    bool cleared(bool active) {
        bool result=occupied && !active;
        occupied=active;
        return result;
    }
};
struct Catalog {
    using Group=std::vector<std::wstring_view>;
    std::array<std::array<Group,206>,5> groups;
    std::array<std::vector<int>,5> ids;
    Catalog(){
        for(auto [kind,path]:packages){
            if(!eligible(path)) continue;
            auto id=family(basename(path));
            auto& g=groups[int(kind)][id];
            if(g.empty()) ids[int(kind)].push_back(id);
            g.push_back(path);
        }
    }
    // One random variant per family per round, without replacement.
    Group deck(Setup kind,std::mt19937& rng) const {
        auto buckets=groups[int(kind)];
        auto order=ids[int(kind)];
        Group result;
        for(int id:order) std::shuffle(buckets[id].begin(),buckets[id].end(),rng);
        while(!order.empty()){
            std::shuffle(order.begin(),order.end(),rng);
            for(int id:order){
                result.push_back(buckets[id].back());
                buckets[id].pop_back();
            }
            std::erase_if(order,[&](int id){return buckets[id].empty();});
        }
        return result;
    }
};
}
