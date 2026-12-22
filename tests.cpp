#include "shuffle.hpp"
#include "quest.hpp"
#include <cassert>
#include <fstream>
#include <string>
#include <set>
using namespace enemies;
static_assert(authority(false,false,false,false));
static_assert(authority(true,true,true,false));
static_assert(!authority(true,true,true,true) && !authority(true,false,true,false));
static_assert(!authority(true,true,false,false));
static_assert(bridge(Setup::Armed,Setup::Plain,false));
static_assert(!bridge(Setup::Armed,Setup::Plain,true));
static_assert(!bridge(Setup::Plain,Setup::Armed,false));
static_assert(!bridge(Setup::Attached,Setup::Plain,false));
static_assert(target(L"SA_EN001_A_WAS_NM00_C") && target(L"SA_Ex_BO014_02_01_EX_Base_C"));
static_assert(!target(L"SA_EN001_Ally_C") && !target(L"BC_EN001_A_C"));
static_assert(family(L"BC_EN010_A_C")==10 && family(L"SA_Ex_EN001_00_C")==1);
int main(int argc,char** argv){
    static_assert(ruleTask(L"BC_BO008_01_C",L"BTT_BO008_SetAttackTargetRule_C"));
    static_assert(ruleTask(L"BC_EN006_02_C",L"BTT_EN006_SetAttackTargetRule_C"));
    static_assert(!ruleTask(L"BC_BO008_01_C",L"BTT_BO005_SetAttackTargetRule_C"));
    static_assert(!ruleTask(L"BC_BO008_01_C",L"BTT_BO008_SetAttackTarget_C"));
    UnitBinding<int> fresh;
    assert(fresh.accepts(1) && fresh.accepts(2));
    auto cached=fresh;
    cached.observe(1,false);
    cached.observe(1,false);
    assert(cached.accepts(1) && !cached.accepts(2) && !cached.accepts(0));
    assert(cached.accepts(0,1) && !cached.accepts(0,2) && !cached.accepts(2,1));
    InitialMix initialMix;
    for(int i=0;i<100;++i){
        bool special=!initialMix.crowded(108);
        initialMix.record(special?108:2,special);
    }
    assert(initialMix.fixed[108]==10 && !initialMix.crowded(2) && !initialMix.crowded(100));
    auto live=cached;
    live.observe(1,true);
    assert(!live.accepts(1));
    cached.observe(2,false);
    assert(!cached.accepts(1) && !cached.accepts(2));
    assert(fresh.accepts(2));
    RuleWait rule;
    assert(!rule.sample(0,false,true) && !rule.sample(.75f,true,true));
    assert(rule.sample(1.5f,true,true) && !rule.sample(1.75f,true,true));
    assert(!rule.sample(2.5f,true,false) && !rule.sample(3.25f,true,true));
    assert(!rule.sample(5,true,true) && !rule.sample(6,false,true));
    assert(!rule.sample(NAN,true,true));
    Point origin{0,0,0}, goalStep{180,0,0}, prey{1300,0,0};
    assert(strideAllowed(origin,goalStep,{80,0,0},prey,0.3f,720));
    assert(!strideAllowed(origin,goalStep,{175,0,0},prey,0.3f,720));
    assert(!strideAllowed(origin,goalStep,{80,0,0},prey,0.71f,720));
    assert(!strideAllowed(origin,goalStep,{80,50,0},prey,0.2f,720));
    assert(!strideAllowed(origin,goalStep,{80,0,50},prey,0.2f,720));
    assert(!strideAllowed(origin,goalStep,{80,0,0},{-900,0,0},0.2f,720));
    assert(!strideAllowed(origin,goalStep,{80,0,0},{750,0,0},0.2f,720));
    assert(!strideAllowed(origin,goalStep,{NAN,0,0},prey,0.2f,720));
    // 0.7.18 failed approaches, assuming flat ground. Projection is checked live.
    for(float distance:{1829.f,1176.f,2122.f,3250.f,3358.f,3123.f}){
        float stop=distance==1829.f?460.f:720.f;
        Point enemyTarget{distance,0,0};
        auto end=approachGoal(origin,enemyTarget,std::max(stop,distance-180.f));
        assert(shortStep(origin,end,{90,0,0}));
        assert(strideAllowed(origin,end,origin,enemyTarget,0.016f,stop));
    }
    constexpr auto butcherClass=L"BC_BO008_01_C";
    assert(opener(butcherClass,true,488,100,10)==L"ACT_BO008_AttackSwingDown");
    assert(opener(butcherClass,true,851,0,0).empty());
    assert(opener(butcherClass,false,400,0,0).empty());
    assert(opener(butcherClass,true,400,0,21).empty());
    assert(opener(butcherClass,true,400,-551,0).empty());
    assert(opener(butcherClass,true,NAN,0,0).empty());
    assert(opener(L"BC_BO000_00_C",true,737,350,0)==L"ACT_BO000_Attack_HeadButt");
    assert(opener(L"BC_BO000_01_C",true,1791,350,0)==L"ACT_BO000_Attack_Poison");
    assert(opener(L"BC_BO005_01_C",true,156,0,0)==L"ACT_EN006_Attack_Claw_01");
    assert(opener(L"BC_EN006_02_C",true,1100,0,0)==L"ACT_EN006_Attack_FireBall");
    assert(opener(L"BC_EN003_00_C",true,200,0,0).empty());
    assert(facingError({0,0,0},{0,10,200},0)==90);
    assert(std::abs(facingError({0,0,0},{-10,0,0},-179))<2);
    assert(shouldTurn(1,200,-90) && !shouldTurn(0,200,90) && !shouldTurn(-1,200,90));
    assert(!shouldTurn(1,200,10) && !shouldTurn(1,0,90) && !shouldTurn(1,4500,90));
    for(int cmd=-1;cmd<=255;++cmd)
        assert(combatRetry(cmd,1,0,1,1,1)==(cmd==0 || cmd==1 || cmd==2 || cmd==254));
    for(int rel=-1;rel<=6;++rel) assert(combatRetry(0,rel,0,1,1,1)==(rel==1));
    for(int bad:{-1,0}){
        assert(!combatRetry(0,1,0,bad,1,1));
        assert(!combatRetry(0,1,0,1,bad,1));
        assert(!combatRetry(0,1,0,1,1,bad));
    }
    assert(!combatRetry(1,1,1,1,1,1) && !combatRetry(2,1,-1,1,1,1));
    static_assert(idleMontage(L"MNT_BO008_Idle") && idleMontage(L"MNT_BO000_Idle") &&
                  idleMontage(L"MNT_EN006_Base_Idle"));
    static_assert(!idleMontage(L"MNT_BO008_Dead") && !idleMontage(L"MNT_EN006_Damage_Back") &&
                  !idleMontage(L"MNT_BO000_Attack") && !idleMontage(L"Unknown_Idle"));
    // A native team order may only be refreshed for that exact attack.
    for(int cmd=0;cmd<256;++cmd){
        assert(combatRetry(cmd,1,1,1,1,1,true)==(cmd==2));
        assert(!combatRetry(cmd,1,1,1,1,1,false));
    }
    assert(!combatRetry(2,1,-1,1,1,1,true));
    assert(!combatRetry(2,0,1,1,1,1,true));
    for(int cmd=0;cmd<256;++cmd) for(int bits=0;bits<8;++bits)
        assert(repairKey(cmd,bits&1,bits&2,bits&4)==(cmd==2 && bits==7));
    for(auto suffix : {L"BO008_Idle",L"BO000_Idle",L"EN006_Base_Idle"}){
        auto action=std::wstring(L"ACT_")+suffix, montage=std::wstring(L"MNT_")+suffix;
        assert(treeRecoveryIdle(action,montage,0,0,1));
        assert(treeRecoveryIdle(action,montage,0,0,2));
        assert(treeRecoveryIdle(action,montage,0,0,3));
        assert(!treeRecoveryIdle(action,montage,0,0,0));
        assert(!treeRecoveryIdle(action,montage,1,0,1));
        for(unsigned i=0;i<32;++i) assert(!treeRecoveryIdle(action,montage,0,1u<<i,1));
        assert(!treeRecoveryIdle(L"ACT_BO008_Attack",montage,0,0,1));
        assert(!treeRecoveryIdle(action,L"MNT_BO008_Dead",0,0,1));
    }
    assert(opener(butcherClass,true,545,0,0).empty());
    assert(butcherGoal(origin,{1374,0,0}).x==520);
    assert(butcherGoal(origin,{858,0,0}).x==520);
    assert(butcherGoal(origin,{580,0,0}).x==280);
    Stall chase;
    for(int i=0;i<6;i++) assert(!chase.sample(i,true,true,0,0,0));
    assert(chase.sample(6,true,true,0,0,0));
    chase.engaged=true;
    assert(!chase.sample(6.25f,false,true,0,0,0));
    assert(!chase.sample(7,true,true,100,0,0));
    assert(!chase.sample(7.25f,true,true,100,0,0));
    assert(chase.sample(7.5f,true,true,100,0,0));
    assert(!chase.sample(8,true,false,100,0,0) && !chase.engaged);
    assert(!chase.sample(9,true,true,100,0,0));
    Stall pending;
    for(int i=0;i<8;i++) assert(!pending.sample(i,true,true,0,0,0,i<5));
    assert(pending.attempts==0 && pending.sample(8,true,true,0,0,0));
    Stall stall;
    for(int i=0;i<6;++i) assert(!stall.sample(i,true,true,0,0,0));
    assert(!stall.sample(6,true,true,10,0,0)); // moved
    assert(!stall.sample(7,false,true,10,0,0));
    for(int i=8;i<14;++i) assert(!stall.sample(i,true,true,10,0,0));
    assert(!stall.sample(14,true,false,10,0,0)); // changed target
    assert(!stall.sample(25,true,true,10,0,0)); // interrupted sampling
    for(int i=25;i<31;++i) assert(!stall.sample(i,true,true,10,0,0));
    assert(stall.sample(31,true,true,10,0,0));
    for(int i=32;i<38;++i) assert(!stall.sample(i,true,true,10,0,0));
    assert(stall.sample(38,true,true,10,0,0));
    for(int i=39;i<42;++i) assert(!stall.sample(i,true,true,10,0,0));
    assert(stall.sample(42,true,true,10,0,0));
    assert(!stall.sample(43,true,false,10,0,0) && stall.attempts==0);
    assert(std::abs(approachGoal({0,0,5},{3000,0,9},500).x-900)<0.01f);
    assert(std::abs(approachGoal({0,0,5},{0,850,9},500).y-350)<0.01f);
    assert(approachGoal({0,0,5},{400,0,9},500).x==0);
    assert(approachGoal({0,0,5},{4500,0,9},500).x==0);
    Point start{0,0,50}, near{390,0,50}, far{1054,0,50};
    assert(stepGoal(start,near,130,false).y==175);
    assert(stepGoal(start,near,130,true).y==-175);
    auto step=stepGoal(start,far,450,false);
    assert(step.x>0 && shortStep(start,step,{72,48,50}));
    assert(!shortStep(start,step,{72,48,-100}));
    assert(!shortStep(start,{150,0,150},{75,0,50}));
    assert(!shortStep(start,far,{527,0,50}));
    assert(!shortStep(start,start,start));
    for(int i=1;i<argc;++i){
        std::wifstream in(argv[i]);
        std::wstring name;
        int checked=0;
        while(in>>name){ assert(target(name)); ++checked; }
        assert(checked>0);
    }
    static_assert(inactivePawn(L"BC_EN006_07_C") && !inactivePawn(L"BC_EN006_06_C"));
    static_assert(!eligible(L"/Spawner/Child/SA_EN006_07_Base"));
    static_assert(!eligible(L"/CoopEXQuest/SA_Ex_EN006_07_00_EX_Base"));
    static_assert(target(L"SA_EN006_07_SNW00_C"));
    static_assert(inactivePawn(L"BC_BO008_01_C") != traceButcher && !inactivePawn(L"BC_BO008_00_C"));
    static_assert(eligible(L"/Spawner/Child/SA_BO008_01_Base") == traceButcher && target(L"SA_BO008_01_Base_C"));
    static_assert(inactivePawn(L"BC_EN014_00_C") && !inactivePawn(L"BC_EN014_01_C"));
    static_assert(!eligible(L"/Spawner/Child/SA_EN014_00_Base") && target(L"SA_EN014_00_IGD00_C"));
    static_assert(tracePawn(L"BC_BO000_00_C")==traceButcher);
    static_assert(tracePawn(L"BC_BO005_00_C") && tracePawn(L"BC_EN006_CQE_C") && !tracePawn(L"BC_EN000_00_C"));
    struct Entry { int family; };
    std::vector<Entry> entries(20,Entry{13});
    entries.push_back({1});
    entries.push_back({3});
    Draw draw;
    std::mt19937 sim(83);
    int mechs=0,repeated=0;
    for(int i=0;i<12000;++i){
        draw.shuffle(entries,-1,sim);
        assert(draw.order.size()==entries.size());
        mechs+=entries[draw.order.front()].family==13;
        draw.shuffle(entries,13,sim);
        repeated+=entries[draw.order.front()].family==13;
    }
    assert(mechs>3700 && mechs<4300);
    assert(repeated>1150 && repeated<1650);
    Draw mix;
    int prev=-1, streaks=0, sameSlot=0;
    for(int i=0;i<12000;++i){
        mix.shuffle(entries,prev,sim);
        int picked=entries[mix.order.front()].family;
        streaks+=picked==prev;
        mix.remember(picked);
        prev=picked;
        draw.shuffle(entries,-1,sim,13);
        sameSlot+=entries[draw.order.front()].family==13;
    }
    assert(streaks<1500 && sameSlot<1400);
    std::vector<Entry> locked{{108},{108}};
    mix.shuffle(locked,108,sim,108);
    assert(mix.order.size()==2);
    auto sorted=draw.order;
    std::sort(sorted.begin(),sorted.end());
    for(size_t i=0;i<entries.size();++i) assert(sorted[i]==i);
    static_assert(lift(3,1)==0 && lift(13,106)==0);
    Catalog c;
    std::set<std::wstring_view> unique;
    for(auto [kind,p]:packages) assert(target(basename(p)) && unique.insert(p).second);
    static_assert(scripted(L"SA_BO007_00_C") && scripted(L"BC_BO012_B_02_C"));
    static_assert(!eligible(L"/Spawner/Child/SA_EN012_BO007_00_D_Base"));
    static_assert(lift(1,3)>0 && lift(13,3)==0 && lift(1,1)==0);
    std::mt19937 rng(123);
    for(int k=0;k<5;++k){
        auto kind=Setup(k);
        assert(!c.ids[k].empty());
        auto deck=c.deck(kind,rng);
        std::set<int> first;
        std::set<std::wstring_view> paths;
        for(auto path:deck){
            assert(eligible(path) && paths.insert(path).second);
            if(paths.size()<=c.ids[k].size()) assert(first.insert(family(basename(path))).second);
        }
        for(auto [type,path]:packages) if(type==kind && eligible(path)) assert(paths.contains(path));
        if(kind==Setup::Armed) assert(first.contains(3)&&first.contains(13)&&first.contains(106));
        if(kind==Setup::Plain) assert(paths.size()>24);
    }
    static_assert(!candidate(2,3,2,1,0));
    static_assert(!candidate(3,3,2,1,1));
    static_assert(!candidate(1,3,2,1,1));
    static_assert(candidate(1,3,2,1,2));
    static_assert(!candidate(1,3,1,1,2));
    static_assert(candidate(4,3,2,1,0));
    struct Weak {
        bool* alive;
        bool* Get() const { return *alive ? alive : nullptr; }
    };
    Residents<Weak> residents;
    Cycle captured;
    bool butcher=true, second=true;
    residents.remember(&butcher);
    residents.remember(&butcher);
    assert(residents.pawns.size()==1);
    assert(!captured.cleared(true));
    // EnemyE1_4_H lost its array entry after 11 ms, still targeting at 10.6 s.
    for(int ms=11;ms<10600;ms+=11)
        assert(!captured.cleared(residents.live()) && captured.occupied);
    residents.remember(&second);
    butcher=false;
    assert(!captured.cleared(residents.live()));
    second=false;
    assert(captured.cleared(residents.live()));
    assert(!captured.cleared(residents.live()));
    Cycle cycle;
    for(int i=0;i<100;++i){
        assert(!cycle.cleared(false));
        assert(!cycle.cleared(true));
        assert(!cycle.cleared(true));
        assert(cycle.cleared(false));
    }
}


static_assert(reserveQuest(L"Icegarden_EXCoop03",true).contains(L"BC_BO014_02_C"));
static_assert(!reserveQuest(L"Icegarden_EXCoop03",true).contains(L"BC_BO014_01_C"));
static_assert(!reserveQuest(L"Geofront02",false).contains(L"BC_BO008_00_C"));
static_assert(reserveQuest(L"SpaceShip_BossCoop00",true).contains(L"BC_BO010_03_C"));
static_assert(reserveQuest(L"SpaceShip12",true).contains(L"BC_BO009_01_OnlineCoop2_C"));
static_assert([]{for(auto r:objectives) if(!reserveQuest(r.world,true).contains(r.pawn)) return false; return true;}());

static_assert(!bridge(Setup::Table,Setup::Plain,false));
static_assert(bridge(Setup::Table,Setup::Plain,false,true));
static_assert(!bridge(Setup::Table,Setup::Plain,true,true));
static_assert(!bridge(Setup::Table,Setup::Armed,false,true));
static_assert(!bridge(Setup::Avatar,Setup::Plain,false,true));
static_assert(compatibleSetup(Setup::Table,Setup::Table,true));
static_assert(!bridge(Setup::Table,Setup::Plain,true));
static_assert(!bridge(Setup::Table,Setup::Armed,true));
static_assert(!bridge(Setup::Avatar,Setup::Plain,false));
static_assert(compatibleSetup(Setup::Table,Setup::Table));
static_assert(!compatibleSetup(Setup::Table,Setup::Plain));
static_assert(compatibleSetup(Setup::Armed,Setup::Plain));
