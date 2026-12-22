#define NOMINMAX
#include <Windows.h>
#include <Mod/CppUserModBase.hpp>
#include <Unreal/CoreUObject/UObject/Class.hpp>
#include <Unreal/CoreUObject/UObject/UnrealType.hpp>
#include <Unreal/Hooks/Hooks.hpp>
#include <Unreal/UObjectGlobals.hpp>
#include <Unreal/UObjectHashTables.hpp>
#include <Unreal/UnrealInitializer.hpp>
#include <Unreal/AActor.hpp>
#include <Unreal/World.hpp>
#include <Unreal/FWeakObjectPtr.hpp>
#include <DynamicOutput/DynamicOutput.hpp>
#include "shuffle.hpp"
#include "quest.hpp"
#include <chrono>
#include <unordered_map>
#include <cmath>

using namespace RC;
using namespace RC::Unreal;
namespace {
struct Profile {
    UObject *pawn, *tree, *unit;
    int32 ai;
};
struct Slot {
    UObject **pawn, **tree, **unit;
    int32* ai;
    explicit Slot(UObject* obj) :
        pawn(obj->GetValuePtrByPropertyNameInChain<UObject*>(L"PawnClass")),
        tree(obj->GetValuePtrByPropertyNameInChain<UObject*>(L"BehaviorTree")),
        unit(obj->GetValuePtrByPropertyNameInChain<UObject*>(L"m_unit_class")),
        ai(obj->GetValuePtrByPropertyNameInChain<int32>(L"AI Type")) {}
    bool ready() const { return pawn && *pawn && tree && unit && ai; }
    Profile read() const { return {*pawn,*tree,*unit,*ai}; }
    void apply(Profile p) const {
        *pawn=p.pawn;
        *tree=p.tree;
        *unit=p.unit;
        *ai=p.ai;
    }
};

// These are distinct nativized SetupActorBP implementations. Never put
// a pawn on a spawner that cannot initialize its equipment.

Setup setup(UObject* obj) {
    for (auto cls=obj->GetClassPrivate(); cls; cls=cls->GetSuperClass()) {
        auto n=cls->GetName();
        if (n==L"SA_Spawner_AttachArmed_C") return Setup::Attached;
        if (n==L"SA_Spawner_EquipmentTable_C") return Setup::Table;
        if (n==L"SA_Spawner_Armed_C") return Setup::Armed;
        if (n==L"SA_Spawner_Avatar_C") return Setup::Avatar;
        if (n==L"SA_Spawner_C") return Setup::Plain;
    }
    return Setup::Unsupported;
}

bool transfer(UObject* dst,UObject* src,Setup kind) {
    std::vector<FProperty*> fields;
    auto add=[&](const wchar_t* key) {
        auto prop=dst->GetPropertyByNameInChain(key);
        if (!prop || prop!=src->GetPropertyByNameInChain(key)) return false;
        fields.push_back(prop);
        return true;
    };
    if (!add(L"AddCapsuleHalfHeight") || !add(L"offsetLocation") ||
        !add(L"ScaleMin") || !add(L"ScaleMax") || !add(L"SpawnVfxSetting")) return false;
    if (kind==Setup::Table || kind==Setup::Avatar) {
        auto table=src->GetValuePtrByPropertyNameInChain<UObject*>(L"EquipmentTable");
        if (!table || !*table || !add(L"EquipmentTable")) return false;
    }
    if (dst->GetPropertyByNameInChain(L"weaponSetting") && src->GetPropertyByNameInChain(L"weaponSetting"))
        if (!add(L"weaponSetting") || !add(L"WeaponSetting_Hard")) return false;
    if (kind==Setup::Attached && (!add(L"AttachedCharaWeaponSetting") ||
        !add(L"AttachedCharaWeaponSetting_Hard"))) return false;
    // Copy all three even when empty so a reroll cannot inherit stale loot.
    if (!add(L"m_item_drop_table") || !add(L"m_ufg_item_drop_table") ||
        !add(L"m_break_item_drop_table")) return false;
    // Keep levels, difficulty and encounter team local.
    for (auto prop:fields) prop->CopyCompleteValue_InContainer(dst,src);
    return true;
}

// UE 4.17 soft class references store an FString after the weak pointer
// and tag. LoadAssetClass copies it into an engine-owned latent action.
bool request(UObject* world,const std::wstring& path) {
    auto helper=UObjectGlobals::StaticFindObject<UObject*>(nullptr,nullptr,
        STR("/Script/Engine.Default__KismetSystemLibrary"));
    auto fn=UObjectGlobals::StaticFindObject<UFunction*>(nullptr,nullptr,
        STR("/Script/Engine.KismetSystemLibrary:LoadAssetClass"));
    struct Params {
        UObject* context;
        int32 index=-1,serial=0,tag=0,padding=0;
        FString asset;
        int32 delegateIndex=-1,delegateSerial=0;
        FName delegateName{};
        int32 linkage=-1,uuid=0x45524E44;
        FName execution{};
        UObject* target;
    };
    static_assert(offsetof(Params,asset)==0x18 && offsetof(Params,linkage)==0x38 && sizeof(Params)==0x50);
    if(!helper || !fn || fn->GetParmsSize()!=sizeof(Params)) return false;
    Params args{};
    args.context=args.target=world;
    args.asset=FString(path.c_str());
    helper->ProcessEvent(fn,&args);
    return true;
}

bool ready(UObject* obj){
    return obj && !obj->HasAnyFlags(EObjectFlags(RF_NeedLoad|RF_NeedPostLoad|RF_NeedPostLoadSubobjects|
        RF_BeginDestroyed|RF_FinishDestroyed)) && !obj->HasAnyInternalFlags(EInternalObjectFlags::AsyncLoading);
}

class EnemyRandomizer final : public CppUserModBase {
    using Clock=std::chrono::steady_clock;
    Hook::GlobalCallbackId hook{},tickHook{};
    std::mt19937 rng{std::random_device{}()};
    enemies::Catalog catalog;
    UObject* defaultUnit=nullptr;
    UClass* unarmedBase=nullptr;
    FWeakObjectPtr reportedWorld;
    static bool authoritative(UObject* world){
        auto driver=world->GetValuePtrByPropertyNameInChain<UObject*>(L"NetDriver");
        if(!driver) return false;
        if(!*driver) return true;
        if(!ready(*driver)) return false;
        auto connection=(*driver)->GetValuePtrByPropertyNameInChain<UObject*>(L"ServerConnection");
        return enemies::authority(true,ref(world,L"AuthorityGameMode")!=nullptr,
                                  connection!=nullptr,connection && *connection);
    }
    static bool fastLookup(){
        return UnrealInitializer::ShouldUseHashTables() && FUObjectHashTables::IsAvailable();
    }
    static UClass* resident(const wchar_t* path){
        if(!fastLookup()) return nullptr;
        auto obj=FUObjectHashTables::StaticFindObjectByPath(nullptr,path);
        return ready(obj) && obj->IsA<UClass>() ? static_cast<UClass*>(obj) : nullptr;
    }
    struct Donor { FWeakObjectPtr object, pawn; int family; bool specialist; Setup kind; };
    struct Pool {
        enemies::Catalog::Group deck;
        size_t next=0,revision=0;
        std::vector<Donor> entries;
        enemies::Draw draw;
        enemies::InitialMix mix;
        bool tracked=false;
        int previous=-1;
        std::array<FWeakObjectPtr,2> recent{};
        bool add(UObject* obj,Setup kind,int id,enemies::Reservations reserved){
            if(!ready(obj) || setup(obj)!=kind) return false;
            Slot donor(obj);
            if(!donor.ready() || !ready(*donor.tree) || !ready(*donor.pawn)) return false;
            auto pawn=(*donor.pawn)->GetName();
            if(reserved.contains(pawn) || enemies::inactivePawn(pawn) || enemies::scripted(pawn) || pawn.contains(L"OnlineCoop")) return false;
            std::erase_if(entries,[](auto& d){return !d.object.Get();});
            for(auto& d:entries) if(d.object.Get()==obj) return false;
            auto actual=enemies::family(pawn);
            entries.push_back({FWeakObjectPtr(obj),FWeakObjectPtr(*donor.pawn),actual>=0?actual:id,*donor.unit && (*donor.unit)->GetName()!=L"VGAIUnit",kind});
            ++revision;
            return true;
        }
    };
    // Address of the array header is stable for the lifetime of the spawner.
    struct Actors {
        UObject** data;
        int32 count,capacity;
        bool observe(enemies::Residents<FWeakObjectPtr>& residents) const {
            if(count<0 || count>capacity || count>4096 || (count && !data)) return true;
            bool listed=false;
            for(int i=0;i<count;++i) if(data[i] &&
                !data[i]->HasAnyInternalFlags(EInternalObjectFlags::PendingKill) &&
                !data[i]->HasAnyFlags(EObjectFlags(RF_BeginDestroyed|RF_FinishDestroyed))){
                residents.remember(data[i]);
                listed=true;
            }
            return listed;
        }
    };
    struct Watch {
        FWeakObjectPtr actor;
        Actors* actors;
        Setup kind;
        int source;
        FWeakObjectPtr original;
        enemies::Cycle cycle{};
        enemies::Residents<FWeakObjectPtr> residents;
        UObject* key=nullptr; // identity only, never dereferenced
        bool held=false;
        size_t revision=0;
        bool reroll=false;
        bool loggedBinding=false;
        FWeakObjectPtr lastSpawn{},plainClass{};
        bool sampling=false;
        Clock::time_point nextSample{};
    };
    static UObject* ref(UObject* o,const wchar_t* key){
        auto p=o ? o->GetValuePtrByPropertyNameInChain<UObject*>(key) : nullptr;
        return p && ready(*p) && !(*p)->HasAnyInternalFlags(EInternalObjectFlags::PendingKill) ? *p : nullptr;
    }
    static int query(UObject* o,const wchar_t* key){
        auto fn=o ? o->GetFunctionByNameInChain(key) : nullptr;
        if(!fn || fn->GetParmsSize()!=1) return -1;
        alignas(8) unsigned char out[16]{};
        o->ProcessEvent(fn,out);
        return out[0];
    }
    static void sample(Watch& w,UObject* actor,Clock::time_point now){
        w.nextSample=now+std::chrono::seconds(1);
        auto& a=*w.actors;
        if(!a.data || a.count>a.capacity || a.count>4096) return;
        auto name=[](UObject* o)->std::wstring{return o ? o->GetName() : L"-";};
        for(int i=0;i<a.count;++i){
            auto p=a.data[i];
            if(!ready(p) || p->HasAnyInternalFlags(EInternalObjectFlags::PendingKill) ||
               !enemies::tracePawn(p->GetClassPrivate()->GetName())) continue;
            auto c=ref(p,L"Controller"),brain=ref(c,L"BrainComponent");
            auto move=ref(p,L"CharacterMovement");
            auto mode=move ? move->GetValuePtrByPropertyNameInChain<uint8>(L"MovementMode") : nullptr;
            auto team=p->GetValuePtrByPropertyNameInChain<uint8>(L"m_team_id");
            Output::send<LogLevel::Default>(STR("[EnemyAI] baseline={} source={} pawn={} loot={} team={} controller={} possessed={} tree={} board={} running={} paused={} target={} nav={} movement={}\n"),
                w.original.Get()==p->GetClassPrivate(),actor->GetClassPrivate()->GetName(),name(p),name(ref(actor,L"m_item_drop_table")),team?int(*team):-1,name(c),
                ref(c,L"Pawn")==p,name(ref(actor,L"BehaviorTree")),name(ref(ref(c,L"m_bb_component"),L"BlackboardAsset")),
                query(brain,L"IsRunning"),query(brain,L"IsPaused"),name(ref(c,L"m_current_target")),
                query(c,L"GetMoveStatus"),mode?int(*mode):-1);
        }
    }
#ifdef TRACE_BUTCHER
    // Spawner occupancy can end before the pawn does. Track the actual
    // character independently from BeginPlay until destruction or travel.
    struct Probe {
        FWeakObjectPtr pawn;
        Clock::time_point born, due;
        FWeakObjectPtr target{};
        enemies::Stall stall{};
        FWeakObjectPtr rule{};
        enemies::RuleWait ruleWait{};
        bool loggedUnit=false;
        float resumedAt=-1;
    };
    template<class T> static T readCall(UObject* p,const wchar_t* key,T fallback){
        auto fn=p->GetFunctionByNameInChain(key);
        if(!fn || fn->GetParmsSize()!=sizeof(T)) return fallback;
        alignas(8) T result{};
        p->ProcessEvent(fn,&result);
        return result;
    }
    using Point=enemies::Point;
    // UE 4.17 reflected parameter layouts from the local object dump.
    static bool project(UObject* nav,UObject* pawn,Point point,Point& out,float extent){
        auto fn=nav->GetFunctionByNameInChain(L"K2_ProjectPointToNavigation");
        struct Args {
            UObject* context;
            Point point,projected;
            UObject *data,*filter;
            Point extent;
            uint8 result;
        } args{pawn,point,{},nullptr,nullptr,{extent,extent,90},0};
        static_assert(offsetof(Args,projected)==0x14 && offsetof(Args,result)==0x3c);
        if(!fn || fn->GetParmsSize()!=0x3d) return false;
        nav->ProcessEvent(fn,&args);
        out=args.projected;
        return args.result!=0;
    }
    static int walk(UObject* controller,Point goal,bool path){
        auto fn=controller->GetFunctionByNameInChain(L"MoveToLocation");
        struct Args {
            Point goal;
            float radius=25;
            uint8 overlap=0,pathfinding=1,projectGoal=0,strafe=0;
            UObject* filter=nullptr;
            uint8 partial=0,result=255;
        } args{goal};
        static_assert(offsetof(Args,filter)==0x18 && offsetof(Args,result)==0x21);
        if(!fn || fn->GetParmsSize()!=0x22) return -1;
        args.pathfinding=path;
        controller->ProcessEvent(fn,&args);
        return args.result;
    }
    void reposition(UObject* p,UObject* c,UObject* target,unsigned attempt){
        auto nav=ref(currentWorld.Get(),L"NavigationSystem");
        auto capsule=ref(p,L"CapsuleComponent");
        auto label=p->GetName();
        if(!nav || !capsule) return;
        float height=readCall(capsule,L"GetScaledCapsuleHalfHeight",0.f);
        float radius=readCall(capsule,L"GetScaledCapsuleRadius",0.f);
        if(!(height>0 && radius>0)) return;
        Point feet=readCall<Point>(p,L"K2_GetActorLocation",{});
        Point aim=readCall<Point>(target,L"K2_GetActorLocation",{});
        feet.z-=height;
        Point floor{},goal{},mid{};
        bool found=project(nav,p,feet,floor,220);
        float gap=found?enemies::planar(feet,floor):-1;
        bool valid=false;
        if(found && gap>=60 && gap<=220 && std::abs(floor.z-feet.z)<=45){
            goal=floor;
            valid=true;
        } else {
            auto desired=enemies::stepGoal(feet,aim,radius,attempt>1);
            valid=project(nav,p,desired,goal,65);
        }
        int path=-1,direct=-1;
        float length=valid?enemies::planar(feet,goal):-1;
        if(valid && length>=60 && length<=240 && std::abs(goal.z-feet.z)<=75){
            Point half{(feet.x+goal.x)/2,(feet.y+goal.y)/2,feet.z};
            bool safe=project(nav,p,half,mid,35) && enemies::shortStep(feet,goal,mid);
            path=walk(c,goal,true);
            if(path==0 && safe && ref(c,L"Pawn")==p && ref(c,L"m_current_target")==target &&
               query(c,L"GetMoveStatus")==0) direct=walk(c,goal,false);
        }
        Output::send<LogLevel::Default>(STR("[EnemyRecovery] pawn={} attempt={} radius={:.0f} height={:.0f} floorGap={:.0f} floorZ={:.0f} step={:.0f} path={} direct={}\n"),
            label,attempt,radius,height,gap,found?floor.z-feet.z:0,length,path,direct);
    }
    static int commandOf(UObject* unit){
        auto cmd=unit?unit->GetValuePtrByPropertyNameInChain<uint8>(L"m_command"):nullptr;
        return cmd?int(*cmd):-1;
    }
    static int relationTo(UObject* unit,UObject* other){
        auto fn=unit && other?unit->GetFunctionByNameInChain(L"GetRelation"):nullptr;
        struct Args { UObject* other; uint8 result; } args{other,255};
        if(!fn || fn->GetParmsSize()!=9) return -1;
        unit->ProcessEvent(fn,&args);
        return args.result;
    }
    static bool matchingAttack(UObject* unit,UObject* target){
        auto attack=ref(unit,L"m_attack_unit");
        return target && attack && ref(unit,L"m_target_unit")==attack && ref(attack,L"m_actor")==target;
    }
    static void perception(UObject* p,UObject* unit,UObject* target){
        if(!matchingAttack(unit,target)) return;
        auto fn=unit->GetFunctionByNameInChain(L"GetPerceptionData");
        struct Info {
            uint8 perceived,sight; float reliability;
            uint8 unknown,battle,bullet,attackable;
            float distance,hate,maxHate; uint8 update; float damage; uint8 camouflage;
        };
        struct Args { UObject* other; Info info; uint8 valid; } args{ref(unit,L"m_attack_unit"),{},0};
        static_assert(offsetof(Args,valid)==0x2c && offsetof(Info,attackable)==0xb && offsetof(Info,distance)==12);
        if(!fn || fn->GetParmsSize()!=0x2d) return;
        unit->ProcessEvent(fn,&args);
        auto& i=args.info;
        Output::send<LogLevel::Default>(STR("[EnemySight] pawn={} valid={} perceived={} sight={} unknown={} battle={} attackable={} distance={:.0f} hate={:.1f}\n"),
            p->GetName(),args.valid,i.perceived,i.sight,i.unknown,i.battle,i.attackable,i.distance,i.hate);
    }
    // A combat order need not change facing. Never leave a persistent focus override.
    static bool faceTarget(UObject* p,UObject* c,UObject* target){
        auto los=c->GetFunctionByNameInChain(L"LineOfSightTo");
        struct Sight { UObject* other; Point view; uint8 alternate,result; } sight{target,{},0,0};
        static_assert(offsetof(Sight,result)==0x15);
        if(!los || los->GetParmsSize()!=0x16) return false;
        c->ProcessEvent(los,&sight);
        struct Rotation {float pitch,yaw,roll;};
        auto body=readCall<Rotation>(p,L"K2_GetActorRotation",{0,NAN,0});
        auto control=readCall<Rotation>(c,L"GetControlRotation",{0,NAN,0});
        auto from=readCall<Point>(p,L"K2_GetActorLocation",{NAN,NAN,0});
        auto to=readCall<Point>(target,L"K2_GetActorLocation",{NAN,NAN,0});
        float distance=enemies::planar(from,to);
        float error=enemies::facingError(from,to,body.yaw);
        float aimError=enemies::facingError(from,to,control.yaw);
        bool rotated=false,aimed=false,updated=false;
        if(enemies::shouldTurn(sight.result,distance,error)){
            auto turn=p->GetFunctionByNameInChain(L"K2_SetActorRotation");
            struct Turn {Rotation rotation; uint8 teleport,result;} args{body,0,0};
            static_assert(offsetof(Turn,result)==13);
            args.rotation.yaw=std::remainder(body.yaw+error,360.f);
            if(turn && turn->GetParmsSize()==14){
                p->ProcessEvent(turn,&args);
                rotated=args.result!=0;
            }
        }
        if(enemies::shouldTurn(sight.result,distance,aimError)){
            auto aim=c->GetFunctionByNameInChain(L"SetControlRotation");
            if(aim && aim->GetParmsSize()==12){
                control.yaw=std::remainder(control.yaw+aimError,360.f);
                c->ProcessEvent(aim,&control);
                aimed=true;
            }
        }
        if(auto listener=ref(c,L"PerceptionComponent")){
            auto update=listener->GetFunctionByNameInChain(L"RequestStimuliListenerUpdate");
            if(update && update->GetParmsSize()==0){
                listener->ProcessEvent(update,nullptr);
                updated=true;
            }
        }
        Output::send<LogLevel::Default>(STR("[EnemyFacing] pawn={} los={} bodyError={:.0f} aimError={:.0f} rotated={} aimed={} listener={}\n"),
            p->GetName(),sight.result,error,aimError,rotated,aimed,updated);
        return sight.result==1;
    }
    template<class T> static T boardRead(UObject* bb,const wchar_t* getter,const wchar_t* key,T fallback){
        auto fn=bb->GetFunctionByNameInChain(getter);
        struct Args {FName key; T value;};
        static_assert(offsetof(Args,value)==8);
        if(!fn || fn->GetParmsSize()!=8+sizeof(T)) return fallback;
        Args a{FName(key),fallback};
        bb->ProcessEvent(fn,&a);
        return a.value;
    }
    static void inspectBoard(UObject* p,UObject* c,UObject* unit,UObject* target,unsigned attempt){
        auto brain=ref(c,L"BrainComponent"),bb=ref(brain,L"BlackboardComp");
        if(!bb) bb=ref(c,L"m_bb_component");
        auto asset=ref(bb,L"BlackboardAsset");
        if(!asset || (asset->GetName()!=L"VBB_Enemy" && (!ref(asset,L"Parent") || ref(asset,L"Parent")->GetName()!=L"VBB_Enemy"))) return;
        auto actor=[&](const wchar_t* key){
            return boardRead<UObject*>(bb,L"GetValueAsObject",key,nullptr);
        };
        auto label=[](UObject* o)->std::wstring{return o?o->GetName():L"-";};
        auto cmd=boardRead<uint8>(bb,L"GetValueAsEnum",L"Command",255);
        auto self=actor(L"SelfActor");
        if(!attempt){
            auto home=boardRead<Point>(bb,L"GetValueAsVector",L"HomeLocation",{NAN,NAN,NAN});
            Output::send<LogLevel::Default>(STR("[EnemyBoard] pawn={} shared={} self={} cmd={} commandTarget={} attack={} move={} condition={} hate1={} perception={} returnHome={} sequence={} canAttack={} home={:.0f},{:.0f},{:.0f}\n"),
                label(p),bb==ref(c,L"m_bb_component"),label(self),int(cmd),label(actor(L"CommandTargetActor")),
                label(actor(L"AttackTargetActor")),label(actor(L"MoveTargetActor")),label(actor(L"ConditionTargetActor")),
                label(actor(L"FirstHateTarget")),int(boardRead<uint8>(bb,L"GetValueAsBool",L"PerceptionFlag",255)),
                asset->GetName()==L"VBB_Enemy_BO008"?int(boardRead<uint8>(bb,L"GetValueAsBool",L"ForceReturnHome",255)):-1,
                boardRead<int32>(bb,L"GetValueAsInt",L"ActionSequence",-1),query(unit,L"IsAttackableTarget"),home.x,home.y,home.z);
            return;
        }
        auto set=bb->GetFunctionByNameInChain(L"SetValueAsObject");
        auto get=bb->GetFunctionByNameInChain(L"GetValueAsObject");
        if(!get || get->GetParmsSize()!=16 || !set || set->GetParmsSize()!=16 || ref(brain,L"BlackboardComp")!=bb) return;
        // A setter may wake a tree observer. Check the current order before each write.
        auto fill=[&](const wchar_t* key,const wchar_t* field){
            if(ref(c,L"Pawn")!=p || ref(c,L"m_current_target")!=target || commandOf(unit)!=2 ||
               !matchingAttack(unit,target) || !enemies::repairKey(boardRead<uint8>(bb,L"GetValueAsEnum",L"Command",255),
               self==p,ref(ref(unit,field),L"m_actor")==target,!actor(key))) return false;
            struct Args {FName key; UObject* value;} args{FName(key),target};
            static_assert(sizeof(Args)==16);
            bb->ProcessEvent(set,&args);
            return actor(key)==target;
        };
        bool command=fill(L"CommandTargetActor",L"m_target_unit");
        bool attack=fill(L"AttackTargetActor",L"m_attack_unit");
        bool move=fill(L"MoveTargetActor",L"m_move_unit");
        Output::send<LogLevel::Default>(STR("[EnemyBoardRepair] pawn={} command={} attack={} move={}\n"),label(p),command,attack,move);
    }
    struct Stride {
        FWeakObjectPtr pawn,target;
        Point start,goal;
        float born,stop,lastElapsed=0;
        unsigned inputs=0;
    };
    std::vector<Stride> strides;
    bool beginStride(UObject* p,UObject* target,UObject* nav,Point feet,Point to,float stop){
        if(strides.size()>=4) return false;
        for(auto& s:strides) if(s.pawn.Get()==p) return false;
        float d=enemies::planar(feet,to);
        if(!(d>stop+60 && d<4500)) return false;
        auto desired=enemies::approachGoal(feet,to,std::max(stop,d-180.f));
        Point goal{},mid{};
        if(!project(nav,p,desired,goal,30) || enemies::planar(desired,goal)>30 ||
           !project(nav,p,{(feet.x+goal.x)/2,(feet.y+goal.y)/2,feet.z},mid,30) ||
           !enemies::shortStep(feet,goal,mid)) return false;
        auto start=readCall<Point>(p,L"K2_GetActorLocation",{NAN,NAN,NAN});
        goal.z=start.z;
        float born=readCall(p,L"GetGameTimeSinceCreation",-1.f);
        if(!(born>=0 && enemies::strideAllowed(start,goal,start,to,0,stop))) return false;
        strides.push_back({FWeakObjectPtr(p),FWeakObjectPtr(target),start,goal,born,stop});
        return true;
    }
    void advanceStrides(){
        std::erase_if(strides,[](Stride& s){
            auto p=s.pawn.Get(),t=s.target.Get();
            if(!p || !t) return true;
            auto at=readCall<Point>(p,L"K2_GetActorLocation",{NAN,NAN,NAN});
            auto to=readCall<Point>(t,L"K2_GetActorLocation",{NAN,NAN,NAN});
            float dt=readCall(p,L"GetGameTimeSinceCreation",-1.f)-s.born;
            auto c=ref(p,L"Controller"), move=ref(p,L"CharacterMovement");
            auto unit=ref(ref(c,L"m_ai_unit_component"),L"m_unit");
            auto montage=readCall<UObject*>(p,L"GetCurrentMontage",nullptr);
            auto fn=p->GetFunctionByNameInChain(L"AddMovementInput");
            if(!(dt>s.lastElapsed) || !enemies::strideAllowed(s.start,s.goal,at,to,dt,s.stop) ||
               !fn || fn->GetParmsSize()!=0x11 || !unit || !montage ||
               !enemies::idleMontage(montage->GetName()) || ref(c,L"Pawn")!=p ||
               ref(c,L"m_current_target")!=t || commandOf(unit)!=2 || !matchingAttack(unit,t) ||
               query(unit,L"IsMoveEnable")!=1 || query(unit,L"IsCharaAlive")!=1 ||
               query(unit,L"IsCharaActive")!=1 || query(ref(unit,L"m_attack_unit"),L"IsCharaAlive")!=1 ||
               query(c,L"GetMoveStatus")!=0 || query(move,L"IsWalking")!=1 ||
               query(p,L"IsMoveInputIgnored")!=0 || query(p,L"GetActorEnableCollision")!=1 ||
               query(p,L"IsPlayingRootMotion")!=0 || query(ref(c,L"BrainComponent"),L"IsPaused")!=0){
                Output::send<LogLevel::Default>(STR("[EnemyStride] pawn={} inputs={} moved={:.0f} seconds={:.2f}\n"),
                    p->GetName(),s.inputs,enemies::planar(at,s.start),dt);
                return true;
            }
            float d=enemies::planar(at,s.goal);
            struct Input {Point direction; float scale; uint8 force;} args{
                {(s.goal.x-at.x)/d,(s.goal.y-at.y)/d,0},0.65f,0};
            static_assert(offsetof(Input,force)==0x10);
            p->ProcessEvent(fn,&args);
            s.lastElapsed=dt;
            ++s.inputs;
            return false;
        });
    }
    bool approach(UObject* p,UObject* c,UObject* unit,UObject* target,Point from,Point to){
        auto nav=ref(currentWorld.Get(),L"NavigationSystem"), capsule=ref(p,L"CapsuleComponent");
        if(!nav || !capsule || query(unit,L"IsMoveEnable")!=1) return false;
        float height=readCall(capsule,L"GetScaledCapsuleHalfHeight",0.f);
        float radius=readCall(capsule,L"GetScaledCapsuleRadius",0.f);
        if(!(height>0 && radius>0)) return false;
        from.z-=height;
        bool butcher=p->GetClassPrivate()->GetName()==L"BC_BO008_01_C";
        float stop=butcher?300.f:std::max(460.f,radius+270.f);
        auto desired=butcher?enemies::butcherGoal(from,to):enemies::approachGoal(from,to,stop);
        Point goal{};
        if(enemies::planar(from,desired)<80 || !project(nav,p,desired,goal,90) ||
           std::abs(goal.z-from.z)>85 || enemies::planar(goal,to)+60>=enemies::planar(from,to) ||
           ref(c,L"Pawn")!=p || ref(c,L"m_current_target")!=target || query(c,L"GetMoveStatus")!=0) return false;
        int result=walk(c,goal,true);
        Output::send<LogLevel::Default>(STR("[EnemyApproach] pawn={} distance={:.0f} leg={:.0f} path={}\n"),
            p->GetName(),enemies::planar(from,to),enemies::planar(from,goal),result);
        return result==2 || (result==0 && beginStride(p,target,nav,from,to,stop));
    }
    bool actionState(UObject* p,UObject* c,UObject* unit,UObject* target,unsigned attempt,bool visible=false){
        struct SlotPrefix {
            int32 id; UObject *action,*previous; float time,current,last;
            uint8 finished; uint32 flags;
        };
        static_assert(offsetof(SlotPrefix,action)==8 && offsetof(SlotPrefix,flags)==0x28);
        struct Slots { SlotPrefix* data; int32 count,capacity; };
        auto comp=ref(p,L"m_action_component");
        auto slots=comp?comp->GetValuePtrByPropertyNameInChain<Slots>(L"m_actions"):nullptr;
        if(!slots || !slots->data || slots->count<1 || slots->count>slots->capacity || slots->count>64) return false;
        auto slot=*slots->data;
        auto asset=slot.action;
        if(!ready(asset) || asset->HasAnyInternalFlags(EInternalObjectFlags::PendingKill)) return false;
        auto layer=asset->GetValuePtrByPropertyNameInChain<int32>(L"layer_index");
        if(!layer) return false;
        auto name=asset->GetName();
        Output::send<LogLevel::Default>(STR("[EnemyAction] pawn={} action={} layer={} id={} flags={} interruptBit={} current={:.3f} last={:.3f} finished={} attempt={}\n"),
            p->GetName(),name,*layer,slot.id,slot.flags,(slot.flags&0x800u)!=0,slot.current,slot.last,int(slot.finished),attempt);
        if(!attempt || !unit || !target || ref(c,L"Pawn")!=p || ref(c,L"m_current_target")!=target ||
           commandOf(unit)!=2 || !matchingAttack(unit,target) || query(c,L"GetMoveStatus")!=0 ||
           query(unit,L"IsAttackableTarget")!=1 || query(unit,L"IsCharaAlive")!=1) return false;
        auto montage=readCall<UObject*>(p,L"GetCurrentMontage",nullptr);
        if(!montage || !enemies::treeRecoveryIdle(name,montage->GetName(),*layer,slot.flags,attempt)) return false;
        auto state=comp->GetFunctionByNameInChain(L"HasActionState");
        if(!state || state->GetParmsSize()!=2) return false;
        // EVGActionState::Idle must be the only state on this character.
        for(uint8 i=0;i<30;++i){
            struct Args {uint8 state,result;} args{i,0};
            comp->ProcessEvent(state,&args);
            if(bool(args.result)!=(i==0)) return false;
        }
        if(!slots->data || slots->count<1 || slots->data->action!=asset || slots->data->flags) return false;
        // Verify the live assignment and the owner before requesting any action.
        auto source=ref(unit,L"m_spawner"), brain=ref(c,L"BrainComponent");
        auto tree=ref(source,L"BehaviorTree"), bb=ref(brain,L"BlackboardComp");
        auto assetBB=ref(tree,L"BlackboardAsset");
        bool matches=tree && assetBB && bb && ref(source,L"PawnClass")==p->GetClassPrivate() &&
            ref(bb,L"BlackboardAsset")==assetBB && ref(brain,L"AIOwner")==c &&
            boardRead<UObject*>(bb,L"GetValueAsObject",L"SelfActor",nullptr)==p;
        int tick=query(brain,L"IsComponentTickEnabled");
        Output::send<LogLevel::Default>(STR("[EnemyTree] pawn={} matches={} tick={} controllerTick={} tree={}\n"),
            p->GetName(),matches,tick,query(c,L"IsActorTickEnabled"),tree?tree->GetName():L"-");
        if(!matches || query(brain,L"IsPaused")!=0 || query(brain,L"IsRunning")!=1) return false;
        if(tick==0){
            auto enable=brain->GetFunctionByNameInChain(L"SetComponentTickEnabled");
            if(enable && enable->GetParmsSize()==1){
                uint8 on=1;
                brain->ProcessEvent(enable,&on);
            }
            return false;
        }
        if(!visible || tick!=1 || slot.id!=0 || query(comp,L"IsComponentTickEnabled")!=1) return false;
        auto from=readCall<Point>(p,L"K2_GetActorLocation",{NAN,NAN,NAN});
        auto to=readCall<Point>(target,L"K2_GetActorLocation",{NAN,NAN,NAN});
        struct Rotation {float pitch,yaw,roll;};
        auto body=readCall<Rotation>(p,L"K2_GetActorRotation",{0,NAN,0});
        auto wanted=enemies::opener(p->GetClassPrivate()->GetName(),visible,enemies::planar(from,to),
                                    to.z-from.z,enemies::facingError(from,to,body.yaw));
        if(wanted.empty()) return approach(p,c,unit,target,from,to);
        if(p->GetClassPrivate()->GetName()==L"BC_BO008_01_C"){
            // Only moves observed on a fighting Butcher. Keep the spawn RNG independent.
            static constexpr std::wstring_view moves[]={L"ACT_BO008_AttackSwingDown",
                L"ACT_BO008_AttackSwingLeft",L"ACT_BO008_AttackSwingRight",
                L"ACT_BO008_AttackSwingUp",L"ACT_BO008_AttackComboU"};
            static std::mt19937 combatRng{std::random_device{}()};
            wanted=moves[std::uniform_int_distribution<int>(0,enemies::planar(from,to)<380?4:3)(combatRng)];
        }
        // Read only loaded assets. Require the active idle and the requested
        // move in the same library, with no conflicting ID in any other bank.
        auto libs=comp->GetValuePtrByPropertyNameInChain<Actors>(L"m_action_libraries");
        if(!libs || !libs->data || libs->count<1 || libs->count>libs->capacity || libs->count>32) return false;
        int32 id=-1;
        for(int pass=0;pass<2;++pass){
            for(int i=0;i<libs->count;++i){
                auto lib=libs->data[i];
                if(!lib) continue;
                if(!ready(lib) || lib->HasAnyInternalFlags(EInternalObjectFlags::PendingKill)) return false;
                auto list=lib->GetValuePtrByPropertyNameInChain<Actors>(L"m_actions");
                if(!list || list->count<0 || list->count>list->capacity || list->count>4096 ||
                   (list->count && !list->data)) return false;
                bool ownsIdle=false;
                int32 found=-1;
                for(int n=0;n<list->count;++n){
                    auto move=list->data[n];
                    if(!move) continue;
                    if(move==asset) ownsIdle=true;
                    if(!ready(move) || move->HasAnyInternalFlags(EInternalObjectFlags::PendingKill)) return false;
                    auto key=move->GetValuePtrByPropertyNameInChain<int32>(L"action_id");
                    if(!key) return false;
                    if(pass){
                        if(*key==id && move->GetName()!=wanted) return false;
                    }else if(*key>=600 && *key<700 && move->GetName()==wanted){
                        auto index=move->GetValuePtrByPropertyNameInChain<int32>(L"layer_index");
                        if(!index || *index!=0) return false;
                        found=*key;
                    }
                }
                if(!pass && ownsIdle && found>=0) id=found;
            }
            if(id<0){
                Output::send<LogLevel::Default>(STR("[EnemyOpener] pawn={} missing={}\n"),p->GetName(),wanted);
                return approach(p,c,unit,target,from,to);
            }
        }
        auto reserve=comp->GetFunctionByNameInChain(L"ReserveAction");
        if(!reserve || reserve->GetParmsSize()!=0x11 || ref(c,L"m_current_target")!=target ||
           !slots->data || slots->count<1 || slots->data->action!=asset || slots->data->flags) return false;
        struct Request {int32 id; float delay,blend,rate; uint8 local;} request{id,0.f,1.f,1.f,1};
        static_assert(offsetof(Request,local)==0x10);
        comp->ProcessEvent(reserve,&request);
        Output::send<LogLevel::Default>(STR("[EnemyOpener] pawn={} requested={} id={} attempt={}\n"),
            p->GetName(),wanted,id,attempt);
        return true;
    }
    // Use the owning brain's instanced Blueprint tasks. Never modify a shared
    // tree template or swap the team's live unit out from under other actors.
    static UObject* activeRule(UObject* p,UObject* c,UObject* brain,UObject* unit,Probe& probe){
        if(!brain || ref(brain,L"AIOwner")!=c) return nullptr;
        auto nodes=brain->GetValuePtrByPropertyNameInChain<Actors>(L"NodeInstances");
        if(!nodes || !nodes->data || nodes->count<1 || nodes->count>nodes->capacity || nodes->count>1024) return nullptr;
        auto pawn=p->GetClassPrivate()->GetName();
        int rules=0;
        UObject* active=nullptr;
        for(int i=0;i<nodes->count;++i){
            auto task=nodes->data[i];
            if(!ready(task) || task->GetOuterPrivate()!=brain ||
                !enemies::ruleTask(pawn,task->GetClassPrivate()->GetName())) continue;
            ++rules;
            if(ref(task,L"AIOwner")==c && query(task,L"IsTaskExecuting")==1 &&
               query(task,L"IsTaskAborting")==0) active=task;
        }
        if(!probe.loggedUnit || active || probe.stall.attempts==1){
            auto src=ref(unit,L"m_spawner"), expected=ref(src,L"m_unit_class");
            auto cast=active ? active->GetValuePtrByPropertyNameInChain<uint8>(L"K2Node_DynamicCast_bSuccess") : nullptr;
            auto state=c->GetValuePtrByPropertyNameInChain<int32>(L"m_owner_state_code");
            Output::send<LogLevel::Default>(STR("[EnemyRule] pawn={} unit={} configured={} rules={} active={} cast={} ownerState={}\n"),
                p->GetName(),unit->GetClassPrivate()->GetName(),expected?expected->GetName():L"-",rules,
                active?active->GetName():L"-",cast?int(*cast):-1,
                state?*state:-1);
            probe.loggedUnit=true;
        }
        return active;
    }
    static bool finishRule(UObject* task,UObject* p,UObject* c,UObject* unit,UObject* target){
        auto bb=ref(ref(c,L"BrainComponent"),L"BlackboardComp");
        auto asset=ref(bb,L"BlackboardAsset");
        if(!asset || (asset->GetName()==L"VBB_Enemy_BO008" &&
           boardRead<uint8>(bb,L"GetValueAsBool",L"ForceReturnHome",1)!=0)) return false;
        auto fn=task->GetFunctionByNameInChain(L"FinishExecute");
        auto other=ref(unit,L"m_attack_unit");
        if(!bb || !fn || fn->GetParmsSize()!=1 || ref(unit,L"m_actor")!=p ||
           ref(c,L"m_current_target")!=target || ref(c,L"Pawn")!=p ||
           !matchingAttack(unit,target) || commandOf(unit)!=2 || relationTo(unit,other)!=1 ||
           query(unit,L"IsCharaAlive")!=1 || query(unit,L"IsCharaActive")!=1 ||
           query(unit,L"IsAttackEnable")!=1 || query(ref(unit,L"m_team"),L"IsAttackEnable")!=1 ||
           query(other,L"IsCharaAttackableTarget")!=1 || query(other,L"IsCharaAlive")!=1 ||
           boardRead<UObject*>(bb,L"GetValueAsObject",L"SelfActor",nullptr)!=p ||
           boardRead<UObject*>(bb,L"GetValueAsObject",L"AttackTargetActor",nullptr)!=target ||
           query(task,L"IsTaskExecuting")!=1 || query(task,L"IsTaskAborting")!=0) return false;
        // The current hostile target is already valid. Let the next native
        // SetCurrentTarget task publish it and the tree choose its own action.
        Output::send<LogLevel::Default>(STR("[EnemyRuleResume] pawn={} task={} target={}\n"),
            p->GetName(),task->GetName(),target->GetName());
        alignas(8) uint8 result[8]{1};
        task->ProcessEvent(fn,result);
        return true;
    }
    bool retryCombat(UObject* p,UObject* c,UObject* unit,UObject* target,unsigned attempt,bool engaged){
        if(!unit || ref(unit,L"m_actor")!=p || ref(c,L"m_current_target")!=target) return false;
        auto other=ref(ref(ref(target,L"Controller"),L"m_ai_unit_component"),L"m_unit");
        if(ref(other,L"m_actor")!=target) other=nullptr;
        int cmd=commandOf(unit),relation=relationTo(unit,other),order=query(unit,L"IsOrder");
        int active=query(unit,L"IsCharaActive"),alive=query(unit,L"IsCharaAlive");
        int attackable=query(other,L"IsCharaAttackableTarget");
        bool same=matchingAttack(unit,target) && ref(unit,L"m_attack_unit")==other;
        bool allowed=other && enemies::combatRetry(cmd,relation,order,active,alive,attackable,same)
            && query(unit,L"IsAttackEnable")==1
            && query(other,L"IsCharaAlive")==1 && query(ref(unit,L"m_team"),L"IsAttackEnable")==1;
        // Yield to the native tree as soon as it has selected a combat branch.
        auto bb=ref(ref(c,L"BrainComponent"),L"BlackboardComp");
        auto board=ref(bb,L"BlackboardAsset");
        if(!board || (board->GetName()!=L"VBB_Enemy" && (!ref(board,L"Parent") ||
           ref(board,L"Parent")->GetName()!=L"VBB_Enemy")) ||
           boardRead<int32>(bb,L"GetValueAsInt",L"ActionSequence",-1)!=0 ||
           boardRead<UObject*>(bb,L"GetValueAsObject",L"ConditionTargetActor",p) ||
           (board->GetName()==L"VBB_Enemy_BO008" && boardRead<uint8>(bb,L"GetValueAsBool",L"ForceReturnHome",1)!=0)) return false;
        // Only the first two attempts can issue commands. Later stalls use the
        // existing order without reinitializing the controller or blackboard.
        if(engaged || attempt>2){
            if(allowed && same && cmd==2 && query(unit,L"IsAttackableTarget")==1 &&
               boardRead<UObject*>(bb,L"GetValueAsObject",L"AttackTargetActor",nullptr)==target &&
               boardRead<UObject*>(bb,L"GetValueAsObject",L"SelfActor",nullptr)==p)
                return actionState(p,c,unit,target,attempt,faceTarget(p,c,target));
            return false;
        }
        auto fn=unit->GetFunctionByNameInChain(L"SetCommand");
        auto node=c->GetValuePtrByPropertyNameInChain<FName>(L"m_current_target_node_name");
        bool sent=false,refresh=false,retarget=false;
        if(allowed && fn && node && fn->GetParmsSize()==0x18){
            // Preserve the controller's actual target and target socket.
            struct Args { uint8 command; UObject* other; FName node; } args{2,other,*node};
            static_assert(offsetof(Args,other)==8 && offsetof(Args,node)==16 && sizeof(Args)==24);
            unit->ProcessEvent(fn,&args);
            sent=true;
            auto update=unit->GetFunctionByNameInChain(L"SetTarget");
            if(update && update->GetParmsSize()==0 && commandOf(unit)==2 &&
               ref(c,L"m_current_target")==target){
                unit->ProcessEvent(update,nullptr);
                refresh=true;
                // Reassert the same controller target and socket after the unit refresh.
                auto set=c->GetFunctionByNameInChain(L"SetCurrentTarget");
                if(set && set->GetParmsSize()==16 && ref(c,L"Pawn")==p &&
                   ref(c,L"m_current_target")==target && matchingAttack(unit,target)){
                    struct ControllerArgs { UObject* actor; FName socket; } current{target,args.node};
                    static_assert(sizeof(ControllerArgs)==16);
                    c->ProcessEvent(set,&current);
                    retarget=true;
                }
            }
        }
        Output::send<LogLevel::Default>(STR("[EnemyCombat] pawn={} attempt={} command={} relation={} order={} active={} alive={} attackable={} same={} sent={} refresh={} retarget={} after={}\n"),
            p->GetName(),attempt,cmd,relation,order,active,alive,attackable,same,sent,refresh,retarget,commandOf(unit));
        if(retarget && same && cmd==2){
            inspectBoard(p,c,unit,target,attempt);

        }
        // Reserve walking for a second stall with an existing attack command.
        auto montage=readCall<UObject*>(p,L"GetCurrentMontage",p);
        if(retarget && ref(c,L"Pawn")==p && ref(c,L"m_current_target")==target &&
           matchingAttack(unit,target) && query(c,L"GetMoveStatus")==0 &&
           montage && enemies::idleMontage(montage->GetName())){
            bool visible=faceTarget(p,c,target);
            if(same && cmd==2 && actionState(p,c,unit,target,attempt,visible)) return true;
        }
        if(attempt==2 && refresh && cmd==2 && commandOf(unit)==2 && matchingAttack(unit,target) && query(unit,L"IsMoveEnable")==1 && ref(c,L"Pawn")==p && ref(c,L"m_current_target")==target &&
           query(c,L"GetMoveStatus")==0 && montage && enemies::idleMontage(montage->GetName()))
            reposition(p,c,target,attempt);
        return false;
    }
    bool replaced(UObject* spawner,UObject* pawn){
        if(!spawner) return false;
        for(auto& w:watches) if(w.actor.Get()==spawner)
            return w.original.Get() && w.original.Get()!=pawn->GetClassPrivate();
        return false;
    };
    std::vector<Probe> probes;
    size_t probeCursor=0;
    void follow(Clock::time_point now){
        for(size_t n=probes.size();n && !probes.empty();--n){
            if(probeCursor>=probes.size()) probeCursor=0;
            auto& probe=probes[probeCursor];
            auto p=probe.pawn.Get();
            if(!ready(p) || p->HasAnyInternalFlags(EInternalObjectFlags::PendingKill)){
                probe=probes.back();
                probes.pop_back();
                continue;
            }
            ++probeCursor;
            if(now<probe.due) continue;
            probe.due=now+std::chrono::milliseconds(750);
            auto c=ref(p,L"Controller"),brain=ref(c,L"BrainComponent");
            auto target=ref(c,L"m_current_target");
            auto move=ref(p,L"CharacterMovement");
            struct Vec {float x,y,z;};
            auto root=ref(p,L"RootComponent");
            auto pos=root ? root->GetValuePtrByPropertyNameInChain<Vec>(L"RelativeLocation") : nullptr;
            auto v=move ? move->GetValuePtrByPropertyNameInChain<Vec>(L"Velocity") : nullptr;
            auto name=[](UObject* o)->std::wstring{return o ? o->GetName() : L"-";};
            auto unit=ref(ref(c,L"m_ai_unit_component"),L"m_unit");
            auto source=ref(unit,L"m_spawner");
            auto mode=move ? move->GetValuePtrByPropertyNameInChain<uint8>(L"MovementMode") : nullptr;
            auto tr=ref(target,L"RootComponent");
            auto tp=tr ? tr->GetValuePtrByPropertyNameInChain<Vec>(L"RelativeLocation") : nullptr;
            float distance=pos && tp ? std::hypot(tp->x-pos->x,tp->y-pos->y) : -1;
            int nav=query(c,L"GetMoveStatus");
            auto age=readCall(p,L"GetGameTimeSinceCreation",-1.f);
            auto montage=readCall<UObject*>(p,L"GetCurrentMontage",p);
            auto animation=name(montage);
            bool resting=enemies::idleMontage(animation);
            bool randomized=replaced(source,p);
            int rootMotion=query(p,L"IsPlayingRootMotion");
            int collision=query(p,L"GetActorEnableCollision");
            bool idle=target && target!=p && distance>=0 && distance<4500 &&
                mode && *mode==1 && nav==0 && (resting || !montage) && v && std::hypot(v->x,v->y)<2 &&
                ref(c,L"Pawn")==p && query(brain,L"IsRunning")==1 && query(brain,L"IsPaused")==0 &&
                (resting || rootMotion==0) && collision==1 &&
                query(p,L"IsActorBeingDestroyed")==0 && query(target,L"IsActorBeingDestroyed")==0 &&
                randomized;
            // Do not spend a retry while the team is still choosing its command.
            bool eligible=idle && unit && (query(unit,L"IsOrder")==0 ||
                (commandOf(unit)==2 && matchingAttack(unit,target)));
            // Command NONE can briefly interrupt the same stationary pursuit.
            // Count stillness through it but never dispatch a retry during that gap.
            bool waiting=idle && unit && commandOf(unit)==254;
            bool recover=probe.stall.sample(age,eligible || waiting,probe.target.Get()==target,
                pos?pos->x:0,pos?pos->y:0,pos?pos->z:0,eligible);
            bool sameTarget=probe.target.Get()==target;
            probe.target=FWeakObjectPtr(target);
            Output::send<LogLevel::Default>(STR("[EnemyFollow] pawn={} ageMs={} controller={} possessed={} running={} paused={} target={} nav={} pos={:.0f},{:.0f},{:.0f} speedXY={:.0f} brainTick={} controllerTick={} dist={:.0f} mode={} source={} montage={} idle={} gameSec={:.1f} randomized={} rootMotion={} collision={}\n"),
                name(p),std::chrono::duration_cast<std::chrono::milliseconds>(now-probe.born).count(),
                name(c),ref(c,L"Pawn")==p,query(brain,L"IsRunning"),query(brain,L"IsPaused"),
                name(target),nav,pos?pos->x:0,pos?pos->y:0,pos?pos->z:0,
                v?std::hypot(v->x,v->y):-1.f,query(brain,L"IsComponentTickEnabled"),query(c,L"IsActorTickEnabled"),distance,mode?int(*mode):-1,name(source),animation,idle,age,randomized,rootMotion,collision);
            if(unit && target){
                if(move && (recover || age<2 || nav==3)){
                    struct Agent {uint32 flags; float radius,height;};
                    auto props=move->GetValuePtrByPropertyNameInChain<Agent>(L"NavAgentProps");
                    auto speed=move->GetValuePtrByPropertyNameInChain<float>(L"MaxWalkSpeed");
                    auto path=ref(c,L"PathFollowingComponent");
                    Output::send<LogLevel::Default>(STR("[EnemyNav] pawn={} path={} bound={} radius={} height={} maxSpeed={} ignored={} walking={} tick={}\n"),
                        name(p),name(path),ref(path,L"MovementComp")==move,props?props->radius:-1.f,
                        props?props->height:-1.f,speed?*speed:-1.f,query(p,L"IsMoveInputIgnored"),
                        query(move,L"IsWalking"),query(move,L"IsComponentTickEnabled"));
                }
                inspectBoard(p,c,unit,target,0);
                actionState(p,c,unit,target,0);
                perception(p,unit,target);
                auto team=ref(unit,L"m_team");
                Output::send<LogLevel::Default>(STR("[EnemyUnit] pawn={} cmd={} unitTarget={} attackTarget={} moveTarget={} attack={} move={} team={} teamAttack={} order={} sourceClass={}\n"),
                    name(p),commandOf(unit),name(ref(ref(unit,L"m_target_unit"),L"m_actor")),
                    name(ref(ref(unit,L"m_attack_unit"),L"m_actor")),name(ref(ref(unit,L"m_move_unit"),L"m_actor")),
                    query(unit,L"IsAttackEnable"),query(unit,L"IsMoveEnable"),name(team),
                    query(team,L"IsAttackEnable"),query(unit,L"IsOrder"),source?source->GetClassPrivate()->GetName():L"-");
            }
            auto task=unit && target ? activeRule(p,c,brain,unit,probe) : nullptr;
            if(probe.resumedAt>=0){
                auto bb=ref(brain,L"BlackboardComp");
                auto condition=bb?boardRead<UObject*>(bb,L"GetValueAsObject",L"ConditionTargetActor",nullptr):nullptr;
                int seq=bb?boardRead<int32>(bb,L"GetValueAsInt",L"ActionSequence",-1):-1;
                Output::send<LogLevel::Default>(STR("[EnemyRuleResult] pawn={} elapsed={:.2f} sameTarget={} active={} condition={} sequence={} montage={}\n"),
                    name(p),age-probe.resumedAt,sameTarget,name(task),name(condition),seq,animation);
                if(!sameTarget || age-probe.resumedAt>=2 || seq>0) probe.resumedAt=-1;
            }
            auto cast=task ? task->GetValuePtrByPropertyNameInChain<uint8>(L"K2Node_DynamicCast_bSuccess") : nullptr;
            bool blocked=eligible && resting && task && cast && !*cast &&
                unit->GetClassPrivate()->GetName()!=L"AIU_"+p->GetClassPrivate()->GetName().substr(3,5)+L"_C";
            bool resume=probe.ruleWait.sample(age,sameTarget && probe.rule.Get()==task,blocked);
            probe.rule=task ? FWeakObjectPtr(task) : FWeakObjectPtr{};
            if(resume && finishRule(task,p,c,unit,target)){
                probe.resumedAt=age;
                probe.stall={};
                probe.due=now+std::chrono::milliseconds(250);
                break;
            }
            if(recover && retryCombat(p,c,unit,target,probe.stall.attempts,probe.stall.engaged) &&
               p->GetClassPrivate()->GetName()==L"BC_BO008_01_C") probe.stall.engaged=true;
            if(probe.stall.engaged && distance>=0 && distance<4500)
                probe.due=now+std::chrono::milliseconds(250);
            break;
        }
    }
#endif
    std::vector<Watch> watches;
    std::unordered_map<UObject*,size_t> watchIndex;
    struct Birth { FWeakObjectPtr pawn; int retries=3; };
    std::vector<Birth> births;

    // SA_Spawner::OnSpawnedCharacter dispatches SetupActorBP directly
    // through +0x618. The plain implementation uses only the common base.
    // Keep the actual spawner, level and pawn, and initialize exactly once.
    using SetupFn=void(*)(UObject*,UObject*,int32);
    inline static EnemyRandomizer* ownerMod=nullptr;
    inline static SetupFn originalTable=nullptr,plainSetup=nullptr;
    void** tableEntry=nullptr;
    static void dispatchTable(UObject* source,UObject* pawn,int32 level){
        auto mod=ownerMod;
        if(mod && pawn){
            auto it=mod->watchIndex.find(source);
            if(it!=mod->watchIndex.end()){
                auto& w=mod->watches[it->second];
                if(w.actor.Get()==source && w.plainClass.Get()==pawn->GetClassPrivate()){
#ifdef TRACE_BUTCHER
                    Output::send<LogLevel::Default>(STR("[EnemySetup] source={} pawn={} level={} route=plain\n"),
                        source->GetName(),pawn->GetName(),level);
#endif
                    return plainSetup(source,pawn,level);
                }
            }
        }
        originalTable(source,pawn,level);
    }
    static bool exchangeSetup(void** entry,SetupFn expected,SetupFn replacement){
        DWORD prev{},unused{};
        if(!VirtualProtect(entry,sizeof(void*),PAGE_READWRITE,&prev)) return false;
        auto found=InterlockedCompareExchangePointer(entry,reinterpret_cast<void*>(replacement),
                                                     reinterpret_cast<void*>(expected));
        VirtualProtect(entry,sizeof(void*),prev,&unused);
        return found==reinterpret_cast<void*>(expected);
    }
    bool installTableRoute(){
        auto base=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
        auto dos=reinterpret_cast<IMAGE_DOS_HEADER*>(base);
        auto pe=reinterpret_cast<IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
        if(pe->FileHeader.TimeDateStamp!=0x5e0517a6 || pe->OptionalHeader.SizeOfImage!=0xfa65000 ||
           memcmp(base+0x3482190,"\x48\x8b\x01\x48\x89\x91\x20\x05\x00\x00\x44\x89\x81\x28\x05\x00\x00\x48\xff\xa0\x18\x06\x00\x00",24) ||
           memcmp(base+0x3482230,"\xe9\x9b\x1c\x8f\x0b",5) ||
           memcmp(base+0x3482320,"\xe9\x3b\x1e\x8f\x0b",5) ||
           *reinterpret_cast<void**>(base+0x4572230)!=base+0x3482230) return false;
        auto entry=reinterpret_cast<void**>(base+0x4581748);
        originalTable=reinterpret_cast<SetupFn>(base+0x3482320);
        plainSetup=reinterpret_cast<SetupFn>(base+0x3482230);
        if(!exchangeSetup(entry,originalTable,dispatchTable)) return false;
        tableEntry=entry;
        ownerMod=this;
        return true;
    }
    bool routesTable(UObject* actor) const {
        return tableEntry && *reinterpret_cast<void***>(actor)+0x618/sizeof(void*)==tableEntry &&
               *tableEntry==reinterpret_cast<void*>(dispatchTable);
    }

    // Resolve after possession, before either pool refresh or respawn rolls.
    // This also catches pawns whose entire array lifetime fell between scans.
    void bindBirths(){
        std::erase_if(births,[this](Birth& birth){
            auto p=birth.pawn.Get();
            if(!p) return true;
            auto unit=ref(ref(ref(p,L"Controller"),L"m_ai_unit_component"),L"m_unit");
            auto source=ref(unit,L"m_spawner");
            if(!source || ref(unit,L"m_actor")!=p) return --birth.retries<=0;
            auto it=watchIndex.find(source);
            if(it!=watchIndex.end()){
                auto& w=watches[it->second];
                if(w.actor.Get()==source){
                    w.residents.remember(p);
#ifdef TRACE_BUTCHER
                    auto expected=ref(source,L"m_unit_class");
                    if(!expected) expected=defaultUnit;
                    if(expected)
                        Output::send<LogLevel::Default>(STR("[EnemyBirth] source={} pawn={} expected={} actual={} match={} guarded={} setup={} original={}\n"),
                            source->GetName(),p->GetName(),expected->GetName(),unit->GetClassPrivate()->GetName(),
                            expected==unit->GetClassPrivate(),w.loggedBinding,int(w.kind),w.original.Get()?w.original.Get()->GetName():L"-");
#endif
                }
            }
            return true;
        });
    }
    std::array<Pool,5> pools;
    // A VGUnarmed pawn cannot consume the slot's external weapon.
    // Keep the real armed spawner and its initialized settings intact.
    bool registerTemplate(UObject* obj,Setup kind,int id){
        auto& pool=pools[int(kind)];
        if(!pool.add(obj,kind,id,reserved)) return false;
        auto& donor=pool.entries.back();
        auto pawn=donor.pawn.Get();
        if(kind==Setup::Plain && unarmedBase && ready(pawn) && pawn->IsA<UClass>() &&
           static_cast<UClass*>(pawn)->IsChildOf(unarmedBase)){
            for(auto target:{Setup::Armed,Setup::Table}){
                if(!enemies::bridge(target,kind,false,tableEntry!=nullptr)) continue;
                auto& dest=pools[int(target)];
                std::erase_if(dest.entries,[](auto& d){return !d.object.Get();});
                dest.entries.push_back(donor);
                ++dest.revision;
            }
        }
        return true;
    }
    size_t cursor=0,nextKind=0;
    enemies::Reservations reserved;
    FWeakObjectPtr currentWorld;
    std::wstring pending;
    int pendingId=0,pendingKind=0;
    Clock::time_point deadline{},nextLoad{},nextPoll{};
    bool disabled=false;
    struct Timing {
        Clock::time_point start{},last{};
        int frames=0,slow=0;
        double total=0,peak=0;
        void finish(Clock::time_point begin){
            using namespace std::chrono;
            if(start==Clock::time_point{}) return;
            if(last!=Clock::time_point{} && begin-last>=25ms) ++slow;
            last=begin;
            auto ms=duration<double,std::milli>(Clock::now()-begin).count();
            ++frames;
            total+=ms;
            peak=std::max(peak,ms);
            if(begin-start<10s) return;
            Output::send<LogLevel::Default>(STR("[EnemyTiming] frames={} gapsOver25ms={} tickAvgMs={:.3f} tickMaxMs={:.3f} elapsedMs={}\n"),
                frames,slow,total/frames,peak,duration_cast<milliseconds>(begin-start).count());
            start={};
        }
    } timing;

    // Teams can own a unit before the pawn exists and after despawn. A later
    // m_unit_class write cannot change the class of an existing UObject.
    static enemies::UnitBinding<UObject*> binding(UObject* actor){
        enemies::UnitBinding<UObject*> result;
        auto team=ref(actor,L"m_team");
        if(!team) return result;
        for(auto key:{L"m_unit",L"m_respawn_unit"}){
            auto units=team->GetValuePtrByPropertyNameInChain<Actors>(key);
            if(!units || units->count<0 || units->count>units->capacity ||
               units->count>4096 || (units->count && !units->data)){
                result.blocked=true;
                return result;
            }
            for(int i=0;i<units->count;++i){
                auto unit=units->data[i];
                if(!ready(unit) || unit->HasAnyInternalFlags(EInternalObjectFlags::PendingKill) ||
                   ref(unit,L"m_spawner")!=actor) continue;
                result.observe(unit->GetClassPrivate(),ref(unit,L"m_actor")!=nullptr);
            }
        }
        return result;
    }

    // Visit every setup's shuffled family rounds, using only resident classes.
    // Share the initial budget across setups and finish on subsequent frames.
    std::array<size_t,5> scanned{};
    size_t scanKind=0;
    void seedResident(UClass* base,int budget){
        if(!fastLookup()) return;
        auto start=Clock::now();
        for(int empty=0;empty<5;){
            auto k=scanKind++%5;
            auto& pool=pools[k];
            if(scanned[k]>=pool.deck.size()){++empty; continue;}
            empty=0;
            auto path=pool.deck[scanned[k]++];
            auto name=enemies::basename(path);
            auto full=std::wstring(path)+L"."+std::wstring(name)+L"_C";
            auto cls=resident(full.c_str());
            if(ready(cls) && cls->IsA<UClass>() && cls->IsChildOf(base))
                registerTemplate(cls->GetClassDefaultObject(),Setup(k),enemies::family(name));
            if(Clock::now()-start>=std::chrono::microseconds(budget)) return;
        }
    }

    bool assign(Watch& w,UObject* actor){
        auto& pool=pools[int(w.kind)];
        w.revision=pool.revision;
        if(pool.entries.empty()) return false;
        Slot slot(actor);
        if(!slot.ready()) return false;
        auto retained=binding(actor);
        if(retained.blocked) return false;
        auto last=w.lastSpawn.Get();
        auto original=w.original.Get();
        pool.draw.shuffle(pool.entries,pool.previous,rng,last?enemies::family(last->GetName()):-1);
        // Prefer a fresh variant within each family, never across families.
        auto recent=[&](size_t i){
            auto p=pool.entries[i].pawn.Get();
            return p==pool.recent[0].Get() || p==pool.recent[1].Get();
        };
        auto& order=pool.draw.order;
        for(auto first=order.begin();first!=order.end();){
            auto end=std::find_if(first,order.end(),[&](auto i){return pool.entries[i].family!=pool.entries[*first].family;});
            std::partition(first,end,[&](auto i){return !recent(i);});
            first=end;
        }
        const bool initial=!retained.type && !w.reroll && !last && (w.kind==Setup::Plain || w.kind==Setup::Armed || w.kind==Setup::Table);
        if(initial) std::stable_partition(order.begin(),order.end(),[&](size_t i){
            const auto& d=pool.entries[i];
            return !d.specialist || !pool.mix.crowded(d.family);
        });
        for(int pass=0;pass<1+2*int(w.reroll);pass+=2) for(auto i:pool.draw.order){
            auto& d=pool.entries[i];
            auto pawn=d.pawn.Get();
            if(!pawn || !enemies::candidate(pawn,*slot.pawn,last,original,pass)) continue;
            auto obj=d.object.Get();
            if(!obj) continue;
            Slot donor(obj);
            if(!donor.ready() || *donor.pawn!=pawn || !*donor.tree || !enemies::candidate(*donor.pawn,*slot.pawn,last,original,pass)) continue;
            if(!retained.accepts(*donor.unit,defaultUnit)){
#ifdef TRACE_BUTCHER
                if(!w.loggedBinding){
                    Output::send<LogLevel::Default>(STR("[EnemyBinding] source={} retained={} rejected={} respawn={}\n"),
                        actor->GetName(),retained.type->GetName(),(*donor.pawn)->GetName(),w.reroll);
                    w.loggedBinding=true;
                }
#endif
                continue;
            }
            if(!enemies::compatibleSetup(w.kind,d.kind,w.kind==Setup::Table && routesTable(actor))) continue;
            if(!transfer(actor,obj,d.kind)) continue;
            slot.apply(donor.read());
            w.plainClass=(w.kind==Setup::Table && d.kind==Setup::Plain) ? d.pawn : FWeakObjectPtr{};
            if(initial) pool.mix.record(d.family,d.specialist);
            pool.previous=d.family;
            pool.draw.remember(d.family);
            pool.recent[1]=pool.recent[0];
            pool.recent[0]=d.pawn;
            struct Offset {float x,y,z;};
            auto offset=actor->GetValuePtrByPropertyNameInChain<Offset>(L"offsetLocation");
            if(offset) offset->z+=enemies::lift(w.source,d.family);
            if(w.reroll) Output::send<LogLevel::Default>(STR("[EnemyRandomizer] respawn {} -> {}\n"),
                actor->GetName(),(*slot.pawn)->GetName());
            w.reroll=false;
            return true;
        }
        return false;
    }

    void track(AActor* actor,UClass* base){
        auto name=actor->GetClassPrivate()->GetName();
        if(!enemies::target(name) || enemies::scripted(name)) return;
        // UE4SS AActor::GetWorld walks package outers. Streamed levels
        // have different outer worlds but share the gameplay OwningWorld.
        auto level=actor->GetLevel();
        auto owner=level ? level->GetValuePtrByPropertyNameInChain<UObject*>(L"OwningWorld") : nullptr;
        auto world=owner ? *owner : nullptr;
        if(!world) return;
        auto driver=world->GetValuePtrByPropertyNameInChain<UObject*>(L"NetDriver");
        bool allowed=authoritative(world);
        if(reportedWorld.Get()!=world){
            reportedWorld=FWeakObjectPtr(world);
            Output::send<LogLevel::Default>(STR("[EnemyWorld] world={} network={} authority={} armedBridge={}\n"),
                world->GetName(),driver && *driver,allowed,unarmedBase!=nullptr);
        }
        if(!allowed) return;
        auto actors=actor->GetValuePtrByPropertyNameInChain<Actors>(L"m_spawn_actors");
        Slot slot(actor);
        auto kind=setup(actor);
        if(!actors || !slot.ready() || kind==Setup::Unsupported || enemies::scripted((*slot.pawn)->GetName())) return;
        if(currentWorld.Get()!=world){
            currentWorld=FWeakObjectPtr(world);
            reserved=enemies::reserveQuest(world->GetName(),driver && *driver);
            for(auto row:reserved.rows)
                Output::send<LogLevel::Default>(STR("[EnemyQuest] reserve={} world={}\n"),row.pawn,row.world);
            timing={Clock::now()};
            watches.clear();
            watchIndex.clear();
            births.clear();
#ifdef TRACE_BUTCHER
            probes.clear(); strides.clear();
#endif
            pools={};
            scanned={};
            scanKind=0;
            for(int k=0;k<5;++k) pools[k].deck=catalog.deck(Setup(k),rng);
            seedResident(base,750);
            Output::send<LogLevel::Default>(STR("[EnemyPool] fastLookup={} defaultUnit={}\n"),fastLookup(),defaultUnit!=nullptr);
            pending.clear();
            cursor=nextKind=0;
            nextLoad=nextPoll={};
            Output::send<LogLevel::Default>(STR("[EnemyRandomizer] gameplay world {}\n"),world->GetFullName());
        }
        if(reserved.contains((*slot.pawn)->GetName())){
            Output::send<LogLevel::Default>(STR("[EnemyQuest] preserve={} source={}\n"),(*slot.pawn)->GetName(),actor->GetName());
            return;
        }
        auto& pool=pools[int(kind)];
        if(!pool.tracked){
            if(kind==Setup::Table)
                Output::send<LogLevel::Default>(STR("[EnemySetup] firstTable={} verifiedSlot={}\n"),
                    name,routesTable(actor));
            pool.tracked=true;
            Output::send<LogLevel::Default>(STR("[EnemyRandomizer] tracking setup={} deck={} first={}\n"),
                int(kind),pool.deck.size(),name);
        }
        auto cls=actor->GetClassPrivate();
        int source=enemies::family(name);
        // Map-specific classes often inherit a ready-to-use Child template.
        for(;cls && enemies::target(cls->GetName());cls=cls->GetSuperClass()){
            auto path=cls->GetOuterPrivate()->GetName();
            if(!enemies::eligible(path)) continue;
            registerTemplate(cls->GetClassDefaultObject(),kind,enemies::family(enemies::basename(path)));
            break;
        }
        auto& w=watches.emplace_back(Watch{FWeakObjectPtr(actor),actors,kind,source,FWeakObjectPtr(*slot.pawn)});
        w.key=actor;
        watchIndex[actor]=watches.size()-1;
        w.cycle.occupied=actors->observe(w.residents);
        w.sampling=enemies::tracePawn((*slot.pawn)->GetName());
        if(w.cycle.occupied) w.lastSpawn=FWeakObjectPtr(*slot.pawn);
        else assign(w,actor);
    }

    void stream(UObject* world,UClass* base,Clock::time_point now){
        using namespace std::chrono_literals;
        if(disabled || now<nextPoll) return;
        if(pending.empty()){
            if(now<nextLoad) return;
            for(int i=0;i<5;++i){
                pendingKind=nextKind++%5;
                auto& pool=pools[pendingKind];
                if(!pool.tracked && !(pendingKind==int(Setup::Plain) && unarmedBase && (pools[int(Setup::Armed)].tracked || (tableEntry && pools[int(Setup::Table)].tracked)))) continue;
                if(pool.deck.empty()) continue;
                if(pool.next==pool.deck.size()){
                    std::shuffle(pool.deck.begin(),pool.deck.end(),rng);
                    pool.next=0;
                }
                auto path=pool.deck[pool.next++];
                pendingId=enemies::family(enemies::basename(path));
                pending=std::wstring(path)+L"."+std::wstring(enemies::basename(path))+L"_C";
                break;
            }
            if(pending.empty()) return;
            deadline=now+10s;
            if(!request(world,pending)){
                disabled=true;
                Output::send<LogLevel::Warning>(STR("[EnemyRandomizer] LoadAssetClass unavailable, resident classes only\n"));
            }
            nextPoll=now+100ms;
            return;
        }
        nextPoll=now+100ms;
        auto cls=fastLookup()?resident(pending.c_str()):UObjectGlobals::StaticFindObject<UClass*>(nullptr,nullptr,pending.c_str());
        if(ready(cls) && cls->IsA<UClass>() && cls->IsChildOf(base) && ready(cls->GetClassDefaultObject())){
            auto& pool=pools[pendingKind];
            if(registerTemplate(cls->GetClassDefaultObject(),Setup(pendingKind),pendingId))
                Output::send<LogLevel::Default>(STR("[EnemyRandomizer] streamed {} setup={} available={}\n"),
                    cls->GetName(),pendingKind,pool.entries.size());
        } else if(now<deadline) return;
        else Output::send<LogLevel::Warning>(STR("[EnemyRandomizer] stream timeout {}\n"),pending);
        pending.clear();
        nextLoad=now+900ms;
    }

    void tick(UClass* base){
        auto world=currentWorld.Get();
        if(!world || watches.empty()) return;
        if(!authoritative(world)) return;
        auto now=Clock::now();
#ifdef TRACE_BUTCHER
        advanceStrides();
        follow(now);
#endif
        bindBirths();
        seedResident(base,100);
        stream(world,base,now);
        int changes=0;
        bool sampled=false;
        for(size_t n=std::min<size_t>(96,watches.size());n && !watches.empty();--n){
            if(cursor>=watches.size()) cursor=0;
            auto& w=watches[cursor];
            auto actor=w.actor.Get();
            if(!actor){
                auto it=watchIndex.find(w.key);
                if(it!=watchIndex.end() && it->second==cursor) watchIndex.erase(it);
                if(cursor+1<watches.size()){
                    w=std::move(watches.back());
                    if(w.actor.Get()) watchIndex[w.key]=cursor;
                }
                watches.pop_back();
                continue;
            }
            ++cursor;
            bool listed=w.actors->observe(w.residents);
            bool live=w.residents.live();
            bool active=listed || live;
            if(!listed && live && !w.held){
#ifdef TRACE_BUTCHER
                auto p=w.residents.pawns.front().Get();
                if(p && enemies::tracePawn(p->GetClassPrivate()->GetName()))
                    Output::send<LogLevel::Default>(STR("[EnemyHold] source={} pawn={} tree={}\n"),
                        actor->GetName(),p->GetName(),ref(actor,L"BehaviorTree")?ref(actor,L"BehaviorTree")->GetName():L"-");
#endif
                w.held=true;
            }
            if(!active) w.held=false;
            if(active && !w.cycle.occupied){
                Slot slot(actor);
                if(slot.ready()) w.lastSpawn=FWeakObjectPtr(*slot.pawn);
                w.sampling=slot.ready() && enemies::tracePawn((*slot.pawn)->GetName());
                w.reroll=false;
            }
            if(active && w.sampling && !sampled && now>=w.nextSample){
                sample(w,actor,now);
                sampled=true;
            }
            if(w.cycle.cleared(active)){
                w.loggedBinding=false;
                w.reroll=true;
                w.revision=0;
            }
            if(w.cycle.occupied || w.revision==pools[int(w.kind)].revision) continue;
            // Spread new arrivals across idle slots without rewriting the
            // entire level whenever another variant becomes available.
            auto& pool=pools[int(w.kind)];
            if(!w.reroll && w.revision && pool.entries.size()>8 &&
               std::uniform_int_distribution<size_t>(1,pool.entries.size())(rng)>8){
                w.revision=pool.revision;
                continue;
            }
            assign(w,actor);
            if(++changes>=4 || Clock::now()-now>std::chrono::microseconds(400)) break;
        }
    }
public:
    EnemyRandomizer() {
        ModName=STR("EnemyRandomizer");
        ModVersion=STR("0.7.29");
#ifdef TRACE_BUTCHER
        ModVersion=STR("0.7.29-trace");
#endif
        ModDescription=STR("Randomize Fatal Bullet enemies across areas");
    }
    void on_unreal_init() override {
        auto base=UObjectGlobals::StaticFindObject<UClass*>(nullptr,nullptr,STR("/Script/VOS_Product.VGAISpawner"));
        if (!base) {
            Output::send<LogLevel::Error>(STR("[EnemyRandomizer] VGAISpawner unavailable\n"));
            return;
        }
        unarmedBase=UObjectGlobals::StaticFindObject<UClass*>(nullptr,nullptr,STR("/Script/VOS_Product.VGUnarmed"));
        defaultUnit=UObjectGlobals::StaticFindObject<UClass*>(nullptr,nullptr,STR("/Script/VOS_Product.VGAIUnit"));
        bool routed=unarmedBase && installTableRoute();
        Output::send<LogLevel::Default>(STR("[EnemySetup] tableRoute={}\n"),routed);
        auto character=UObjectGlobals::StaticFindObject<UClass*>(nullptr,nullptr,STR("/Script/VOS_Product.VGCharacter"));
        hook=Hook::RegisterBeginPlayPreCallback([this,base,character](auto&,AActor* actor){
            if (actor && actor->IsA(base)) track(actor,base);
            else if(actor && character && actor->IsA(character) && currentWorld.Get()){
                auto level=actor->GetLevel();
                if(level && ref(level,L"OwningWorld")==currentWorld.Get()){
                    births.push_back({FWeakObjectPtr(actor)});
#ifdef TRACE_BUTCHER
                    if(enemies::tracePawn(actor->GetClassPrivate()->GetName())){
                        auto now=Clock::now();
                        probes.push_back({FWeakObjectPtr(actor),now,now});
                    }
#endif
                }
            }
        },{false,true,STR("EnemyRandomizer"),STR("GlobalPool")});
        tickHook=Hook::RegisterEngineTickPostCallback([this,base](auto&,UEngine*,float,bool idle){
            if(!idle){
                auto begin=Clock::now();
                tick(base);
                timing.finish(begin);
            }
        },{false,true,STR("EnemyRandomizer"),STR("Respawns")});
        if(!tickHook) Output::send<LogLevel::Error>(STR("[EnemyRandomizer] Tick hook unavailable\n"));
        Output::send<LogLevel::Default>(STR("[EnemyRandomizer] BeginPlay hook {}\n"),hook ? STR("ready") : STR("failed"));
    }
    ~EnemyRandomizer() override {
        if(ownerMod==this){
            ownerMod=nullptr;
            exchangeSetup(tableEntry,dispatchTable,originalTable);
        }
        if(tickHook) Hook::UnregisterCallback(tickHook);
        if(hook) Hook::UnregisterCallback(hook);
    }
};
}
extern "C" __declspec(dllexport) CppUserModBase* start_mod(){ return new EnemyRandomizer; }
extern "C" __declspec(dllexport) void uninstall_mod(CppUserModBase* mod){ delete mod; }
