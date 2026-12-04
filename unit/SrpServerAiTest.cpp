#include "TestUtils.hpp"
#include "SrpServerAi.h"
#include "HostStopMessage.h"
#include "UpdateAnimationMessage.h"
#include "UpdateMovementMessage.h"
#include "UpdatePropertyMessage.h"

PartOne& GetPartOne();

// SRP 04/12: IA do servidor (protótipo). O servidor guia o bicho e manda o
// mesmo movimento/animação a todos os jogadores; nenhum cliente hospeda.
namespace {
constexpr uint32_t kWolf = 0xff00a001, kP0 = 0xff00a101, kP1 = 0xff00a102;

void Setup(PartOne& p)
{
  p.worldState.npcEnabled = false;
  p.CreateActor(kWolf, { 8300, 0, 128 }, 0, 0x3c);
  for (uint32_t i = 0; i < 2; ++i) {
    DoConnect(p, i);
    p.CreateActor(kP0 + i, { 8192, 0, 128 }, 0, 0x3c);
    p.SetUserActor(i, kP0 + i);
    p.worldState.GetFormAt<MpActor>(kP0 + i).ForceSubscriptionsUpdate();
  }
  p.worldState.GetFormAt<MpActor>(kWolf).ForceSubscriptionsUpdate();
  p.Messages().clear();
}

void Teardown(PartOne& p)
{
  SrpServerDrive(p, kWolf, false);
  for (uint32_t i = 0; i < 2; ++i)
    DoDisconnect(p, i);
  for (auto id : { kWolf, kP0, kP1 })
    if (p.worldState.LookupFormByIdNoLoad(id))
      p.DestroyActor(id);
  p.worldState.hosters.erase(kWolf);
  p.worldState.srpServerDriven.clear();
  p.Messages().clear();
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
    if (uid == user && m.refrId == kWolf && m.propName == "isHostedByOther")
      out.push_back(m.dataDump);
  return out;
}

SrpServerMoveData Step(float x)
{
  SrpServerMoveData d;
  d.pos = { x, 10, 130 };
  d.rot = { 0, 0, 90 };
  d.runMode = "Running";
  d.speed = 300;
  return d;
}
}

TEST_CASE("R38.7 server drive revokes the client host and blocks new hosts",
          "[srp-r387][espm]")
{
  auto& p = GetPartOne();
  Setup(p);
  DoMessage(p, 0, { { "t", MsgType::Host }, { "remoteId", kWolf } });
  REQUIRE(p.worldState.hosters.at(kWolf) == kP0);
  p.Messages().clear();

  REQUIRE(SrpServerDrive(p, kWolf, true));
  REQUIRE(SrpIsServerDriven(p, kWolf));
  REQUIRE_FALSE(p.worldState.hosters.count(kWolf));
  auto stops = Sent<HostStopMessage>(p);
  REQUIRE(stops.size() == 1);
  REQUIRE(stops[0].first == 0);
  REQUIRE(stops[0].second.target == kWolf);
  // os dois jogadores passam a ver o lobo como "hospedado por outro"
  REQUIRE(HostedProps(p, 0) == std::vector<std::string>{ "true" });
  REQUIRE(HostedProps(p, 1) == std::vector<std::string>{ "true" });

  // ninguém mais consegue hospedar
  p.Messages().clear();
  DoMessage(p, 1, { { "t", MsgType::Host }, { "remoteId", kWolf } });
  DoMessage(p, 0, { { "t", MsgType::Host }, { "remoteId", kWolf } });
  REQUIRE_FALSE(p.worldState.hosters.count(kWolf));
  REQUIRE(HostedProps(p, 0).empty());
  Teardown(p);
}

TEST_CASE("R38.7 server move reaches every player with the same packet",
          "[srp-r387][espm]")
{
  auto& p = GetPartOne();
  Setup(p);
  REQUIRE(SrpServerMove(p, kWolf, Step(8400)) == -1); // ainda não guiado
  REQUIRE(Sent<UpdateMovementMessage>(p).empty());

  REQUIRE(SrpServerDrive(p, kWolf, true));
  p.Messages().clear();
  REQUIRE(SrpServerMove(p, kWolf, Step(8400)) == 2);
  auto& wolf = p.worldState.GetFormAt<MpActor>(kWolf);
  REQUIRE(wolf.GetPos() == NiPoint3{ 8400, 10, 130 });
  REQUIRE(wolf.GetAngle() == NiPoint3{ 0, 0, 90 });

  auto moves = Sent<UpdateMovementMessage>(p);
  REQUIRE(moves.size() == 2);
  std::set<Networking::UserId> users;
  for (auto& [uid, m] : moves) {
    users.insert(uid);
    REQUIRE(m.idx == wolf.GetIdx());
    REQUIRE(m.data.worldOrCell == 0x3c);
    REQUIRE(m.data.pos == std::array<float, 3>{ 8400, 10, 130 });
    REQUIRE(m.data.runMode == "Running");
    REQUIRE(m.data.speed == 300);
    REQUIRE(m.data.healthPercentage == 1.f);
    REQUIRE_FALSE(m.data.isDead);
  }
  REQUIRE(users == std::set<Networking::UserId>{ 0, 1 });
  for (auto& m : p.Messages())
    if (dynamic_cast<UpdateMovementMessage*>(m.message.get()))
      REQUIRE_FALSE(m.reliable);
  Teardown(p);
}

TEST_CASE("R38.7 client movement for a server-driven actor is refused",
          "[srp-r387][espm]")
{
  auto& p = GetPartOne();
  Setup(p);
  REQUIRE(SrpServerDrive(p, kWolf, true));
  REQUIRE(SrpServerMove(p, kWolf, Step(8400)) == 2);
  p.Messages().clear();
  auto& wolf = p.worldState.GetFormAt<MpActor>(kWolf);
  auto j = jMovement;
  j["idx"] = wolf.GetIdx();
  j["data"]["pos"] = { 9000.f, 0.f, 128.f };
  DoMessage(p, 0, j);
  REQUIRE(wolf.GetPos() == NiPoint3{ 8400, 10, 130 });
  REQUIRE(Sent<UpdateMovementMessage>(p).empty());
  REQUIRE(Sent<HostStopMessage>(p).size() == 1);
  Teardown(p);
}

TEST_CASE("R38.7 server animation is reliable and counted",
          "[srp-r387][espm]")
{
  auto& p = GetPartOne();
  Setup(p);
  REQUIRE(SrpServerAnim(p, kWolf, "attackStart") == -1);
  REQUIRE(SrpServerDrive(p, kWolf, true));
  p.Messages().clear();
  REQUIRE(SrpServerAnim(p, kWolf, "attackStart") == 2);
  REQUIRE(SrpServerAnim(p, kWolf, "attackStart") == 2);
  auto anims = Sent<UpdateAnimationMessage>(p);
  REQUIRE(anims.size() == 4);
  REQUIRE(anims[0].second.data.animEventName == "attackStart");
  REQUIRE(anims[0].second.data.numChanges + 1 ==
          anims[3].second.data.numChanges);
  for (auto& m : p.Messages())
    if (dynamic_cast<UpdateAnimationMessage*>(m.message.get()))
      REQUIRE(m.reliable);
  Teardown(p);
}

TEST_CASE("R38.7 a late joiner sees the driven actor as hosted by other",
          "[srp-r387][espm]")
{
  auto& p = GetPartOne();
  Setup(p);
  REQUIRE(SrpServerDrive(p, kWolf, true));
  DoDisconnect(p, 1);
  p.Messages().clear();
  DoConnect(p, 1);
  p.SetUserActor(1, kP1);
  p.worldState.GetFormAt<MpActor>(kP1).ForceSubscriptionsUpdate();
  bool seen = false;
  for (auto& m : p.Messages())
    if (auto* c = dynamic_cast<CreateActorMessage*>(m.message.get()))
      if (m.userId == 1 && c->refrId == kWolf) {
        seen = true;
        REQUIRE(c->props.isHostedByOther == true);
      }
  REQUIRE(seen);
  Teardown(p);
}

TEST_CASE("R38.7 drive off returns the actor to client hosting",
          "[srp-r387][espm]")
{
  auto& p = GetPartOne();
  Setup(p);
  REQUIRE(SrpServerDrive(p, kWolf, true));
  p.Messages().clear();
  REQUIRE(SrpServerDrive(p, kWolf, false));
  REQUIRE_FALSE(SrpIsServerDriven(p, kWolf));
  REQUIRE(HostedProps(p, 0) == std::vector<std::string>{ "false" });
  DoMessage(p, 0, { { "t", MsgType::Host }, { "remoteId", kWolf } });
  REQUIRE(p.worldState.hosters.at(kWolf) == kP0);
  // jogador nunca é guiado; ator inexistente devolve false
  REQUIRE_FALSE(SrpServerDrive(p, kP0, true));
  REQUIRE_FALSE(SrpServerDrive(p, 0xff00affe, true));
  REQUIRE_FALSE(p.worldState.srpServerDriven.count(0xff00affe));
  Teardown(p);
}
