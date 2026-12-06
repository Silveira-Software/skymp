#include "TestUtils.hpp"
#include "CreateActorMessage.h"
#include "HostStartMessage.h"
#include "HostStopMessage.h"
#include "UpdatePropertyMessage.h"
PartOne& GetPartOne();

// SRP 05/12: trava "nada no PC do jogador" (srpNoClientHostV1). A locked
// actor never gets a PC host: TRYHOST, the S3 handoff and an old host are all
// refused, and every client sees it as hosted by the server. Two keys:
// creatures (off/animal/all) and npcs (humans), each turned on when the
// server drives that group.
namespace {
constexpr uint32_t npcId = 0xff019201;
constexpr uint32_t kFox = 0x829b3;    // EncFox, FoxRace (ActorTypeAnimal)
constexpr uint32_t kDraugr = 0xe989e; // EncDraugr01..., DraugrRace (template)
constexpr uint32_t kBandit = 0x1bcd8; // EncBandit01..., NordRace (template)
constexpr uint32_t kA = 0xff001201, kB = 0xff001202;

void Configure(WorldState& w)
{
  w.ConfigureSrpNpcAdmission({{"schemaVersion",1},{"enabled",true},
    {"limits",{{"total",3},{"fauna",2},{"other",2},{"perRegion",2}}},
    {"sources",nlohmann::json::array()},{"faunaBases",{"829b3:Skyrim.esm"}}});
  w.ConfigureSrpNpcLiveUnload({{"schemaVersion",1},{"enabled",true},
    {"graceMs",uint32_t(30000)},{"maxNpcsPerHost",uint32_t(4)},
    {"hostHandoff",true}});
  w.npcEnabled = false;
}

nlohmann::json Key(const char* creatures, bool npcs = false)
{
  return {{"schemaVersion",1},{"creatures",creatures},{"npcs",npcs}};
}

void Load(PartOne& p, uint32_t base, const char* extraField = nullptr,
          const char* extraValue = nullptr)
{
  auto& w = p.worldState;
  MpChangeForm a;
  a.recType=MpChangeForm::ACHR; a.profileId=-1;
  a.formDesc=FormDesc::FromFormId(npcId,w.espmFiles);
  a.baseDesc=FormDesc::FromFormId(base,w.espmFiles);
  a.worldOrCellDesc=FormDesc::Tamriel(); a.position={8192,0,128};
  a.dynamicFields.SetValueDump("srpSpawnSource",R"("FAUNA")");
  a.dynamicFields.SetValueDump("srpMobInstanceId",R"("criatura")");
  if (extraField) a.dynamicFields.SetValueDump(extraField,extraValue);
  w.LoadChangeForm(a,p.CreateFormCallbacks());
}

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

std::vector<std::string> HostedProps(PartOne& p, Networking::UserId user)
{
  std::vector<std::string> out;
  for (auto& [uid, m] : Sent<UpdatePropertyMessage>(p))
    if (uid == user && m.refrId == npcId && m.propName == "isHostedByOther")
      out.push_back(m.dataDump);
  return out;
}

void TryHost(PartOne& p, Networking::UserId user)
{
  DoMessage(p,user,{{"t",MsgType::Host},{"remoteId",npcId}});
}
}

TEST_CASE("Trava: key absent keeps the old rule (a PC hosts the fox)", "[srp-trava][espm]")
{
  auto& p=GetPartOne(); auto& w=p.worldState; Configure(w);
  Load(p,kFox);
  Player(p,0,kA,8192); Subscribe(p,{kA});
  REQUIRE_FALSE(w.IsSrpNoClientHost(w.GetFormAt<MpActor>(npcId)));
  TryHost(p,0);
  REQUIRE(w.hosters.at(npcId)==kA);
  REQUIRE(w.InspectSrpNoClientHost().at("creatures")=="off");
  REQUIRE(w.InspectSrpNoClientHost().at("npcs")==false);
  DoDisconnect(p,0);
}

TEST_CASE("Trava: the fox never becomes hosted, not by TRYHOST nor by handoff", "[srp-trava][espm]")
{
  auto& p=GetPartOne(); auto& w=p.worldState; Configure(w);
  w.ConfigureSrpNoClientHost(Key("animal")); // as read from server-settings at boot
  Load(p,kFox);
  // Messages since the server started: the CreateActor of the fox included.
  Player(p,0,kA,8192); Player(p,1,kB,8300);
  Subscribe(p,{kA,kB});
  // A new listener is told "hosted by other" in CreateActor.
  bool sawCreate=false;
  for (auto& [uid, m] : Sent<CreateActorMessage>(p))
    if (m.refrId==npcId) {
      sawCreate=true;
      REQUIRE(m.props.isHostedByOther.value_or(false)==true);
    }
  REQUIRE(sawCreate);
  p.Messages().clear();
  for (int i=0;i<5;++i) { TryHost(p,0); TryHost(p,1); w.TickSrpNpcLiveUnload(); }
  REQUIRE_FALSE(w.hosters.count(npcId));
  REQUIRE(Sent<HostStartMessage>(p).empty());
  // Each refusal answers the requester with isHostedByOther=true.
  REQUIRE(HostedProps(p,0)==std::vector<std::string>(5,"true"));
  auto s=w.InspectSrpNoClientHost();
  REQUIRE(s.at("refused")==10);
  REQUIRE(s.at("lockedWithPcHost")==0);
  // The fox waits for the gamemode to adopt it; once driven it leaves the list.
  REQUIRE(s.at("waiting")==nlohmann::json::array({npcId}));
  w.srpServerDriven.insert(npcId);
  REQUIRE(w.InspectSrpNoClientHost().at("waitingCount")==0);
  w.srpServerDriven.erase(npcId);
  // Movement from a PC that is not the host is refused (SendToNeighbours).
  REQUIRE_FALSE(w.CanSrpNpcHost(w.GetFormAt<MpActor>(npcId),w.GetFormAt<MpActor>(kA)));
  DoDisconnect(p,0); DoDisconnect(p,1);
}

TEST_CASE("Trava: turning the key on live takes the fox from its PC host, off gives it back", "[srp-trava][espm]")
{
  auto& p=GetPartOne(); auto& w=p.worldState; Configure(w);
  Load(p,kFox);
  Player(p,0,kA,8192); Player(p,1,kB,8300); Subscribe(p,{kA,kB});
  TryHost(p,0);
  REQUIRE(w.hosters.at(npcId)==kA);
  p.Messages().clear();
  w.ConfigureSrpNoClientHost(Key("animal"));
  REQUIRE_FALSE(w.hosters.count(npcId));
  auto stops=Sent<HostStopMessage>(p);
  REQUIRE(stops.size()==1);
  REQUIRE(stops[0].first==0);
  REQUIRE(HostedProps(p,0)==std::vector<std::string>{"true"});
  REQUIRE(HostedProps(p,1)==std::vector<std::string>{"true"});
  REQUIRE(w.InspectSrpNoClientHost().at("revoked")==1);
  // The S3 tick does not hand it to B.
  p.Messages().clear();
  w.TickSrpNpcLiveUnload(); TryHost(p,1);
  REQUIRE_FALSE(w.hosters.count(npcId));
  REQUIRE(Sent<HostStartMessage>(p).empty());
  // Off again: everyone is told "free", and the old rule is back.
  p.Messages().clear();
  w.ConfigureSrpNoClientHost(Key("off"));
  REQUIRE(HostedProps(p,0)==std::vector<std::string>{"false"});
  REQUIRE(HostedProps(p,1)==std::vector<std::string>{"false"});
  TryHost(p,1);
  REQUIRE(w.hosters.at(npcId)==kB);
  DoDisconnect(p,0); DoDisconnect(p,1);
}

TEST_CASE("Trava: mount (owner or MOUNT source) and srpHostExempt keep a PC host", "[srp-trava][espm]")
{
  for (int variant=0; variant<3; ++variant) {
    auto& p=GetPartOne(); auto& w=p.worldState; Configure(w);
    w.ConfigureSrpNoClientHost(Key("all",true));
    if (variant==0) Load(p,kFox,"srpMountOwner","4278194689");
    else if (variant==1) Load(p,kFox,"srpHostExempt","true");
    else Load(p,kFox,"srpSpawnSource",R"("MOUNT")");
    Player(p,0,kA,8192); Subscribe(p,{kA});
    REQUIRE_FALSE(w.IsSrpNoClientHost(w.GetFormAt<MpActor>(npcId)));
    TryHost(p,0);
    REQUIRE(w.hosters.at(npcId)==kA);
    DoDisconnect(p,0);
  }
}

TEST_CASE("Trava: separate keys for creatures and NPCs, by race", "[srp-trava][espm]")
{
  struct Case { uint32_t base; const char* creatures; bool npcs; bool locked; };
  const Case cases[] = {
    { kFox, "off", false, false },    { kFox, "animal", false, true },
    { kFox, "all", false, true },     { kFox, "off", true, false },
    { kDraugr, "animal", false, false }, { kDraugr, "all", false, true },
    { kDraugr, "off", true, false },
    { kBandit, "all", false, false }, { kBandit, "off", true, true },
    { kBandit, "all", true, true },
  };
  for (const auto& c : cases) {
    INFO(std::hex << c.base << " " << c.creatures << " " << c.npcs);
    auto& p=GetPartOne(); auto& w=p.worldState; Configure(w);
    w.ConfigureSrpNoClientHost(Key(c.creatures,c.npcs));
    Load(p,c.base);
    REQUIRE(w.IsSrpNoClientHost(w.GetFormAt<MpActor>(npcId))==c.locked);
  }
}

TEST_CASE("Trava: npcs key takes a human from its PC host and refuses TRYHOST", "[srp-trava][espm]")
{
  auto& p=GetPartOne(); auto& w=p.worldState; Configure(w);
  Load(p,kBandit);
  Player(p,0,kA,8192); Subscribe(p,{kA});
  TryHost(p,0);
  REQUIRE(w.hosters.at(npcId)==kA);
  p.Messages().clear();
  w.ConfigureSrpNoClientHost(Key("off",true));
  REQUIRE_FALSE(w.hosters.count(npcId));
  REQUIRE(Sent<HostStopMessage>(p).size()==1);
  TryHost(p,0); w.TickSrpNpcLiveUnload();
  REQUIRE_FALSE(w.hosters.count(npcId));
  REQUIRE(w.InspectSrpNoClientHost().at("refused")==1);
  // the creatures key alone does not touch humans
  w.ConfigureSrpNoClientHost(Key("all",false));
  TryHost(p,0);
  REQUIRE(w.hosters.at(npcId)==kA);
  DoDisconnect(p,0);
}

TEST_CASE("Trava: a player is never covered and a bad key is refused", "[srp-trava][espm]")
{
  auto& p=GetPartOne(); auto& w=p.worldState; Configure(w);
  w.ConfigureSrpNoClientHost(Key("all",true));
  Player(p,0,kA,8192);
  REQUIRE_FALSE(w.IsSrpNoClientHost(w.GetFormAt<MpActor>(kA)));
  REQUIRE_THROWS(w.ConfigureSrpNoClientHost({{"schemaVersion",1},{"creatures","all"}}));
  REQUIRE_THROWS(w.ConfigureSrpNoClientHost(Key("bicho")));
  REQUIRE_THROWS(w.ConfigureSrpNoClientHost({{"schemaVersion",1},{"creatures","animal"},{"npcs","sim"}}));
  REQUIRE_THROWS(w.ConfigureSrpNoClientHost({{"schemaVersion",1},{"creatures","animal"},{"npcs",false},{"extra",1}}));
  REQUIRE(w.InspectSrpNoClientHost().at("creatures")=="all");
  REQUIRE(w.InspectSrpNoClientHost().at("npcs")==true);
  DoDisconnect(p,0);
}
