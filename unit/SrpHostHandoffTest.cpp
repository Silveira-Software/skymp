#include "TestUtils.hpp"
#include "HostStartMessage.h"
#include "HostStopMessage.h"
#include "UpdatePropertyMessage.h"
PartOne& GetPartOne();

// SRP 05/12 S3: dono da IA sem vão. When the host of an eligible NPC leaves
// or walks away, the server hands it to the nearest listener at once, so no
// client ever sees "no host" (each PC used to run its own AI in that gap).
namespace {
constexpr uint32_t npcId = 0xff019101, base = 0x829b3;
constexpr uint32_t kA = 0xff001101, kB = 0xff001102, kC = 0xff001103;

void Configure(WorldState& w, bool handoff, bool withKey = true)
{
  w.ConfigureSrpNpcAdmission({{"schemaVersion",1},{"enabled",true},
    {"limits",{{"total",3},{"fauna",2},{"other",2},{"perRegion",2}}},
    {"sources",nlohmann::json::array()},{"faunaBases",{"829b3:Skyrim.esm"}}});
  nlohmann::json c={{"schemaVersion",1},{"enabled",true},
    {"graceMs",uint32_t(30000)},{"maxNpcsPerHost",uint32_t(4)}};
  if (withKey) c["hostHandoff"]=handoff;
  w.ConfigureSrpNpcLiveUnload(c);
  w.npcEnabled = false;
}

MpChangeForm Image(WorldState& w, const char* mountOwner = nullptr,
                   const char* source = R"("FAUNA")",
                   const char* humano = nullptr)
{
  MpChangeForm a;
  a.recType=MpChangeForm::ACHR; a.profileId=-1;
  a.formDesc=FormDesc::FromFormId(npcId,w.espmFiles);
  a.baseDesc=FormDesc::FromFormId(base,w.espmFiles);
  a.worldOrCellDesc=FormDesc::Tamriel(); a.position={8192,0,128};
  if (source) a.dynamicFields.SetValueDump("srpSpawnSource",source);
  a.dynamicFields.SetValueDump("srpMobInstanceId",R"("s3-handoff")");
  if (mountOwner) a.dynamicFields.SetValueDump("srpMountOwner",mountOwner);
  if (humano) a.dynamicFields.SetValueDump("srpHumanoV1",humano);
  return a;
}

// Player i at x (same cold cell as the NPC when x < 12288).
void Player(PartOne& p, uint32_t i, uint32_t id, float x)
{
  DoConnect(p,i); p.CreateActor(id,{x,0,128},0,0x3c); p.SetUserActor(i,id);
}

void Subscribe(PartOne& p, std::initializer_list<uint32_t> ids)
{
  for (auto id : ids) p.worldState.GetFormAt<MpActor>(id).ForceSubscriptionsUpdate();
  p.worldState.GetFormAt<MpActor>(npcId).ForceSubscriptionsUpdate();
}

template <class M>
std::vector<std::pair<Networking::UserId, M>> Sent(PartOne& p)
{
  std::vector<std::pair<Networking::UserId, M>> out;
  for (auto& m : p.Messages())
    if (auto* x = dynamic_cast<M*>(m.message.get()))
      out.push_back({ m.userId, *x });
  return out;
}

// isHostedByOther values sent to one user about the NPC, in order.
std::vector<std::string> HostedProps(PartOne& p, Networking::UserId user)
{
  std::vector<std::string> out;
  for (auto& [uid, m] : Sent<UpdatePropertyMessage>(p))
    if (uid == user && m.refrId == npcId && m.propName == "isHostedByOther")
      out.push_back(m.dataDump);
  return out;
}
}

TEST_CASE("S3 host disconnects: nearest listener gets the NPC at once, nobody sees no-host", "[srp-s3][espm]")
{
  auto& p=GetPartOne(); auto& w=p.worldState; Configure(w,true);
  w.LoadChangeForm(Image(w),p.CreateFormCallbacks());
  Player(p,0,kA,8192); Player(p,1,kB,8400); Player(p,2,kC,9000);
  Subscribe(p,{kA,kB,kC});
  DoMessage(p,0,{{"t",MsgType::Host},{"remoteId",npcId}});
  REQUIRE(w.hosters.at(npcId)==kA);
  p.Messages().clear();
  DoDisconnect(p,0); w.TickSrpNpcLiveUnload();
  REQUIRE(w.hosters.at(npcId)==kB); // B (x=8400) is nearer than C (x=9000)
  // B is told to host it and is the only one told "not hosted by other".
  auto starts=Sent<HostStartMessage>(p);
  REQUIRE(starts.size()==1);
  REQUIRE(starts[0].first==1);
  REQUIRE(starts[0].second.target==npcId);
  REQUIRE(HostedProps(p,1)==std::vector<std::string>{"false"});
  REQUIRE(HostedProps(p,2)==std::vector<std::string>{"true"});
  REQUIRE(w.InspectSrpNpcAdmission().at("hostHandoffs")==1);
  REQUIRE(w.InspectSrpNpcAdmission().at("hostHandoffEnabled")==true);
  DoDisconnect(p,1); DoDisconnect(p,2);
}

TEST_CASE("S3 host walks away: the NPC goes to the player still beside it", "[srp-s3][espm]")
{
  auto& p=GetPartOne(); auto& w=p.worldState; Configure(w,true);
  w.LoadChangeForm(Image(w),p.CreateFormCallbacks());
  Player(p,0,kA,8192); Player(p,1,kB,8300);
  Subscribe(p,{kA,kB});
  DoMessage(p,0,{{"t",MsgType::Host},{"remoteId",npcId}});
  REQUIRE(w.hosters.at(npcId)==kA);
  w.GetFormAt<MpActor>(kA).SetPos({409600,0,128}); // ~100 cold cells away
  p.Messages().clear();
  w.TickSrpNpcLiveUnload();
  REQUIRE(w.hosters.at(npcId)==kB);
  // The old host is told to stop, the new one to start.
  auto stops=Sent<HostStopMessage>(p);
  REQUIRE(stops.size()==1);
  REQUIRE(stops[0].first==0);
  REQUIRE(Sent<HostStartMessage>(p).size()==1);
  DoDisconnect(p,0); DoDisconnect(p,1);
}

TEST_CASE("S3 without a successor the old release to 0 stays", "[srp-s3][espm]")
{
  auto& p=GetPartOne(); auto& w=p.worldState; Configure(w,true);
  w.LoadChangeForm(Image(w),p.CreateFormCallbacks());
  Player(p,0,kA,8192); Player(p,1,kB,409600); // B is far away
  Subscribe(p,{kA,kB});
  DoMessage(p,0,{{"t",MsgType::Host},{"remoteId",npcId}});
  DoDisconnect(p,0); w.TickSrpNpcLiveUnload();
  REQUIRE_FALSE(w.hosters.count(npcId));
  REQUIRE(w.InspectSrpNpcAdmission().at("hostHandoffNoSuccessor")==1);
  REQUIRE(w.InspectSrpNpcAdmission().at("hostHandoffs")==0);
  DoDisconnect(p,1);
}

TEST_CASE("S3 key absent or false keeps the legacy release to 0", "[srp-s3][espm]")
{
  for (int variant = 0; variant < 2; ++variant) {
    // GetPartOne() builds a fresh server each call.
    auto& p=GetPartOne(); auto& w=p.worldState;
    Configure(w,false,variant==0); // 0: hostHandoff=false, 1: key absent
    w.LoadChangeForm(Image(w),p.CreateFormCallbacks());
    Player(p,0,kA,8192); Player(p,1,kB,8300);
    Subscribe(p,{kA,kB});
    DoMessage(p,0,{{"t",MsgType::Host},{"remoteId",npcId}});
    p.Messages().clear();
    DoDisconnect(p,0); w.TickSrpNpcLiveUnload();
    REQUIRE_FALSE(w.hosters.count(npcId));
    REQUIRE(HostedProps(p,1)==std::vector<std::string>{"false"});
    REQUIRE(Sent<HostStartMessage>(p).empty());
    REQUIRE(w.InspectSrpNpcAdmission().at("hostHandoffEnabled")==false);
    DoDisconnect(p,1);
  }
}

TEST_CASE("S3 a mount with an owner and unknown sources keep the old rule", "[srp-s3][espm]")
{
  for (int variant = 0; variant < 2; ++variant) {
    // GetPartOne() builds a fresh server each call.
    auto& p=GetPartOne(); auto& w=p.worldState; Configure(w,true);
    w.LoadChangeForm(variant == 0 ? Image(w,"42") : Image(w,nullptr,R"("ADMIN")"),
                     p.CreateFormCallbacks());
    Player(p,0,kA,8192); Player(p,1,kB,8300);
    Subscribe(p,{kA,kB});
    REQUIRE_FALSE(w.IsSrpNpcHandoffEligible(w.GetFormAt<MpActor>(npcId)));
    DoMessage(p,0,{{"t",MsgType::Host},{"remoteId",npcId}});
    DoDisconnect(p,0); w.TickSrpNpcLiveUnload();
    REQUIRE_FALSE(w.hosters.count(npcId));
    DoDisconnect(p,1);
  }
}

TEST_CASE("S3 S4 server humans (srpHumanoV1 object, no source) are handed over too", "[srp-s3][espm]")
{
  for (int variant = 0; variant < 2; ++variant) {
    // 0: srpHumanoV1 object -> handoff; 1: srpHumanoV1 not an object -> old rule.
    auto& p=GetPartOne(); auto& w=p.worldState; Configure(w,true);
    w.LoadChangeForm(Image(w,nullptr,nullptr,
      variant==0 ? R"({"k":"camp1|ref","eq":[]})" : R"("camp1|ref")"),
      p.CreateFormCallbacks());
    Player(p,0,kA,8192); Player(p,1,kB,8300);
    Subscribe(p,{kA,kB});
    REQUIRE(w.IsSrpNpcHandoffEligible(w.GetFormAt<MpActor>(npcId))==(variant==0));
    DoMessage(p,0,{{"t",MsgType::Host},{"remoteId",npcId}});
    DoDisconnect(p,0); w.TickSrpNpcLiveUnload();
    if (variant == 0) REQUIRE(w.hosters.at(npcId)==kB);
    else REQUIRE_FALSE(w.hosters.count(npcId));
    DoDisconnect(p,1);
  }
}

TEST_CASE("S3 TRYHOST takes over at once when the current host is gone", "[srp-s3][espm]")
{
  auto& p=GetPartOne(); auto& w=p.worldState; Configure(w,true);
  w.LoadChangeForm(Image(w),p.CreateFormCallbacks());
  Player(p,0,kA,8192); Player(p,1,kB,8300);
  Subscribe(p,{kA,kB});
  DoMessage(p,0,{{"t",MsgType::Host},{"remoteId",npcId}});
  REQUIRE(w.hosters.at(npcId)==kA);
  // A valid, fresh host is not stolen (the 2 s rule is unchanged).
  DoMessage(p,1,{{"t",MsgType::Host},{"remoteId",npcId}});
  REQUIRE(w.hosters.at(npcId)==kA);
  // A walks out of range; before any unload pass, B's request wins at once.
  w.GetFormAt<MpActor>(kA).SetPos({409600,0,128});
  DoMessage(p,1,{{"t",MsgType::Host},{"remoteId",npcId}});
  REQUIRE(w.hosters.at(npcId)==kB);
  DoDisconnect(p,0); DoDisconnect(p,1);
}

TEST_CASE("S3 the host's animation of the NPC is kept for late observers", "[srp-s3][espm]")
{
  for (int variant = 0; variant < 2; ++variant) {
    // GetPartOne() builds a fresh server each call.
    auto& p=GetPartOne(); auto& w=p.worldState; Configure(w,variant==0);
    w.LoadChangeForm(Image(w),p.CreateFormCallbacks());
    Player(p,0,kA,8192);
    Subscribe(p,{kA});
    DoMessage(p,0,{{"t",MsgType::Host},{"remoteId",npcId}});
    auto& npc=w.GetFormAt<MpActor>(npcId);
    DoMessage(p,0,{{"t",MsgType::UpdateAnimation},{"idx",npc.GetIdx()},
      {"data",{{"animEventName","IdleSitCrossLeggedEnter"},{"numChanges",1}}}});
    if (variant == 0) {
      REQUIRE(npc.GetLastAnimEvent().has_value());
      REQUIRE(npc.GetLastAnimEvent()->animEventName=="IdleSitCrossLeggedEnter");
    } else {
      REQUIRE_FALSE(npc.GetLastAnimEvent().has_value()); // key off: as before
    }
    // The host's own player animation is still processed as before.
    DoDisconnect(p,0);
  }
}

TEST_CASE("S3 hostHandoff must be a boolean and typos are still rejected", "[srp-s3][espm]")
{
  auto& w=GetPartOne().worldState;
  w.ConfigureSrpNpcAdmission({{"schemaVersion",1},{"enabled",true},
    {"limits",{{"total",3},{"fauna",2},{"other",2},{"perRegion",2}}},
    {"sources",nlohmann::json::array()},{"faunaBases",{"829b3:Skyrim.esm"}}});
  nlohmann::json c={{"schemaVersion",1},{"enabled",true},{"graceMs",uint32_t(0)},{"maxNpcsPerHost",uint32_t(1)}};
  auto both=c;both["tickIntervalMs"]=uint32_t(250);both["hostHandoff"]=true;
  REQUIRE_NOTHROW(w.ConfigureSrpNpcLiveUnload(both));
  REQUIRE(w.SrpNpcHostHandoffEnabled());
  auto only=c;only["hostHandoff"]=false;REQUIRE_NOTHROW(w.ConfigureSrpNpcLiveUnload(only));
  REQUIRE_FALSE(w.SrpNpcHostHandoffEnabled());
  auto num=c;num["hostHandoff"]=1;REQUIRE_THROWS(w.ConfigureSrpNpcLiveUnload(num));
  auto typo=c;typo["hostHandOff"]=true;REQUIRE_THROWS(w.ConfigureSrpNpcLiveUnload(typo));
  // Unload disabled: the handoff is off too.
  auto off=c;off["enabled"]=false;off["hostHandoff"]=true;
  REQUIRE_NOTHROW(w.ConfigureSrpNpcLiveUnload(off));
  REQUIRE_FALSE(w.SrpNpcHostHandoffEnabled());
  w.npcEnabled=false;
}
