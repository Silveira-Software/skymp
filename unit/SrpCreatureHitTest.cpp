#include "HitData.h"
#include "MpActor.h"
#include "PartOne.h"
#include "SrpActorStats.h"
#include "SrpCombatBalance.h"
#include "SrpCreatureHit.h"
#include "TestUtils.hpp"
#include "formulas/TES5DamageFormula.h"
#include <catch2/catch_all.hpp>

PartOne& GetPartOne();

// SRP 06/12: mp.srpCreatureHit, o golpe da IA do servidor pela regra do
// combate (srpCombatBalanceV1). Linhas reais da tabela por porte.
namespace {
constexpr uint32_t kWolf = 0x23abe;   // EncWolf: Nv 18, vida 207, dano 15
constexpr uint32_t kDragon = 0x1ca03; // EncDragon01Fire: Nv 78, 4941, 107
constexpr uint32_t kBear = 0x23a8a;   // EncBear: fora desta tabela de teste

nlohmann::json HitConfig()
{
  return {
    { "schemaVersion", 1 },
    { "enabled", true },
    { "armor", { { "k", 150 }, { "cap", .75 } } },
    { "levelFactor",
      { { "perLevel", .03 }, { "min", .5 }, { "max", 2.0 }, { "pvp", false } } },
    { "player",
      { { "healthPerLevel", 8 },
        { "weaponPerLevel", .05 },
        { "weaponPerLevelPvp", false } } },
    { "powerAttack", { { "player", 2.0 }, { "creature", 1.5 } } },
    { "originals", { { "powerSneak", true }, { "healthFromTable", true } } },
    { "spell",
      { { "skipConditionalEffects", true },
        { "concentrationPulse", true },
        { "maxPulseSeconds", 1.0 },
        { "firstPulseSeconds", .5 } } },
    { "creatureSources", { "FAUNA", "ADMIN", "HUNTING_NATIVE", "CHEFE" } },
    { "creatures",
      { { { "base", "23abe:Skyrim.esm" },
          { "level", 18 },
          { "health", 207 },
          { "damage", 15 } },
        { { "base", "1ca03:Skyrim.esm" },
          { "level", 78 },
          { "health", 4941 },
          { "damage", 107 } } } }
  };
}

struct HitGuard
{
  PartOne& p;
  explicit HitGuard(PartOne& p_) : p(p_)
  {
    p.worldState.ConfigureSrpCombatBalance(HitConfig());
  }
  ~HitGuard() { p.worldState.srpCombatBalance = nullptr; }
};

PartOne& HitWorld()
{
  auto& p = GetPartOne();
  p.SetDamageFormula(std::make_unique<TES5DamageFormula>());
  return p;
}

uint32_t HitNextId()
{
  static uint32_t id = 0xff0e3000;
  return ++id;
}

MpActor& HitPlayer(PartOne& p, uint32_t level)
{
  const uint32_t id = HitNextId();
  static int32_t profile = 7900;
  ++profile;
  p.CreateActor(id, { 0, 0, 0 }, 0, 0x3c, profile);
  auto& actor = p.worldState.GetFormAt<MpActor>(id);
  nlohmann::json proj = {
    { "schemaVersion", 2 }, { "rulesVersion", "SRP-PROGRESSION-A1" },
    { "revision", 1 },      { "level", level },
    { "profileId", std::to_string(profile) },
    { "characterId", "hit-" + std::to_string(profile) },
    { "attributes",
      { { "vigor", 0 },
        { "strength", 0 },
        { "dexterity", 0 },
        { "intelligence", 0 },
        { "willpower", 0 },
        { "constitution", 0 } } }
  };
  actor.SetPropertyValueDump("srpActiveCharacterId",
                             proj.at("characterId").dump(), false, false);
  actor.SetPropertyValueDump("srpProgression", proj.dump(), false, false);
  actor.ApplySrpActorStats(proj);
  actor.SetEquipment(Equipment()); // "sem armadura"
  return actor;
}

MpActor& HitCreature(PartOne& p, uint32_t base, const char* source)
{
  const uint32_t id = HitNextId();
  p.worldState.AddForm(
    std::make_unique<MpActor>(
      LocationalData{ { 0, 0, 0 }, { 0, 0, 0 }, FormDesc::Tamriel() },
      FormCallbacks::DoNothing(), base),
    id);
  auto& actor = p.worldState.GetFormAt<MpActor>(id);
  if (source)
    actor.SetPropertyValueDump("srpSpawnSource",
                               nlohmann::json(source).dump(), false, false);
  return actor;
}

void HitWearIron(MpActor& actor)
{
  // 0x12e46 Iron Gauntlets (10) + 0x12e4b Iron Boots (10) = 20
  Inventory::ExtraData worn;
  worn.worn_ = true;
  Equipment eq;
  eq.inv.entries.push_back(Inventory::Entry(0x12e46, 1, worn));
  eq.inv.entries.push_back(Inventory::Entry(0x12e4b, 1, worn));
  actor.SetEquipment(eq);
}

void Heal(MpActor& a)
{
  auto v = a.GetChangeForm().actorValues;
  v.healthPercentage = 1.f;
  a.SetPercentages(v);
}

SrpCreatureHitResult Bite(PartOne& p, MpActor& a, MpActor& t,
                          bool power = false, float fraction = .05f)
{
  return SrpCreatureHit(p, a.GetFormId(), t.GetFormId(), power, fraction);
}

// Morde ate matar (o alvo fica morto: use um personagem novo para cada conta).
// O golpe que zera a vida mata pelo SetPercentages, com o agressor como autor.
int BitesToKill(PartOne& p, MpActor& a, MpActor& t)
{
  REQUIRE_FALSE(t.IsDead());
  Heal(t); // o personagem novo pode nascer sem a vida cheia
  REQUIRE(t.GetChangeForm().actorValues.healthPercentage == Catch::Approx(1));
  int n = 0;
  float after = 1.f;
  while (after > 0.f && n < 500) {
    const auto r = Bite(p, a, t);
    REQUIRE(r.applied);
    after = r.after;
    ++n;
  }
  REQUIRE(t.IsDead());
  REQUIRE(Bite(p, a, t).mode == "skip:target_dead");
  return n;
}
}

TEST_CASE("srpCreatureHit without the rule keeps the old fixed fraction",
          "[srp-creature-hit]")
{
  auto& p = HitWorld();
  REQUIRE(p.worldState.GetSrpCombatBalance() == nullptr);
  auto& player = HitPlayer(p, 3);
  auto& wolf = HitCreature(p, kWolf, "FAUNA");
  Heal(player);
  const auto r = Bite(p, wolf, player);
  REQUIRE(r.applied);
  REQUIRE(r.mode == "fraction");
  REQUIRE(r.before == Catch::Approx(1));
  REQUIRE(r.after == Catch::Approx(.95));
  REQUIRE(r.damage == Catch::Approx(.05 * r.maxHealth));
  REQUIRE(player.GetChangeForm().actorValues.healthPercentage ==
          Catch::Approx(.95));
  // Sem a regra: 20 mordidas em qualquer nivel (o que o Murilo viu)
  REQUIRE(BitesToKill(p, wolf, HitPlayer(p, 3)) == 20);
  REQUIRE(BitesToKill(p, wolf, HitPlayer(p, 40)) == 20);
}

TEST_CASE("srpCreatureHit: Murilo's case, Nv 3 vs wolf Nv 18 and dragon Nv 78",
          "[srp-creature-hit]")
{
  auto& p = HitWorld();
  HitGuard g(p);
  auto& nv3 = HitPlayer(p, 3);
  auto& nv20 = HitPlayer(p, 20);
  auto& wolf = HitCreature(p, kWolf, "FAUNA");
  auto& dragon = HitCreature(p, kDragon, "CHEFE");
  REQUIRE(nv3.GetMaximumValues().health ==
          Catch::Approx(HitPlayer(p, 1).GetMaximumValues().health + 16));
  const float max3 = nv3.GetMaximumValues().health;

  // Lobo Nv 18 x Nv 3 sem armadura: 15 x (1 + 0,03 x 15) = 21,75 por mordida
  Heal(nv3);
  auto r = Bite(p, wolf, nv3);
  REQUIRE(r.mode == "rule");
  REQUIRE(r.damage == Catch::Approx(15 * 1.45));
  REQUIRE(r.after == Catch::Approx(1 - 15 * 1.45 / max3));
  const int semArmadura = BitesToKill(p, wolf, HitPlayer(p, 3));
  INFO("lobo 18 x Nv 3 sem armadura: " << semArmadura << " mordidas; vida max " << max3 << " mordida " << r.damage << " maxHealth do golpe " << r.maxHealth << " before " << r.before);
  REQUIRE(semArmadura == int(std::ceil(max3 / (15 * 1.45))));

  // Com ferro (armadura 20): 1 - 20/170
  HitWearIron(nv3);
  Heal(nv3);
  r = Bite(p, wolf, nv3);
  REQUIRE(r.damage == Catch::Approx(15 * 1.45 * (1 - 20.0 / 170.0)));
  nv3.SetEquipment(Equipment());
  auto& nv3ferro = HitPlayer(p, 3);
  HitWearIron(nv3ferro);
  const int comArmadura = BitesToKill(p, wolf, nv3ferro);
  INFO("com ferro: " << comArmadura << " mordidas");
  REQUIRE(comArmadura == int(std::ceil(max3 / (15 * 1.45 * (1 - 20.0 / 170.0)))));
  REQUIRE(comArmadura > semArmadura);

  // Mordida forte: x1,5
  Heal(nv3);
  r = Bite(p, wolf, nv3, true);
  REQUIRE(r.damage == Catch::Approx(15 * 1.45 * 1.5));

  // Nv 20 contra o mesmo lobo: fator 1 - 0,06 = 0,94 e vida 100 + 152
  Heal(nv20);
  r = Bite(p, wolf, nv20);
  REQUIRE(r.damage == Catch::Approx(15 * .94));
  // Nv 20: 18 mordidas (3x o Nv 3), contra 20 fixas sem a regra
  REQUIRE(BitesToKill(p, wolf, HitPlayer(p, 20)) ==
          int(std::ceil(nv20.GetMaximumValues().health / (15 * .94))));
  REQUIRE(int(std::ceil(nv20.GetMaximumValues().health / (15 * .94))) == 3 * semArmadura);

  // Dragao Nv 78 x Nv 3: fator no teto 2,0 -> 214, mata com 1 golpe,
  // com ou sem armadura
  Heal(nv3);
  r = Bite(p, dragon, nv3);
  REQUIRE(r.damage == Catch::Approx(107 * 2.0));
  REQUIRE(r.after == Catch::Approx(0));
  REQUIRE(nv3.IsDead()); // o golpe de 214 matou, com o dragao como autor
  auto& nv3ferro2 = HitPlayer(p, 3);
  HitWearIron(nv3ferro2);
  REQUIRE(BitesToKill(p, dragon, nv3ferro2) == 1);
}

TEST_CASE("srpCreatureHit: table creature from the world bites by the table, "
          "others keep the fraction",
          "[srp-creature-hit]")
{
  auto& p = HitWorld();
  HitGuard g(p);
  auto& nv3 = HitPlayer(p, 3);
  auto& fauna = HitCreature(p, kWolf, "FAUNA");
  auto& world = HitCreature(p, kWolf, "WORLD");  // original do esm
  auto& sweep = HitCreature(p, kWolf, nullptr);  // varredura, sem fonte
  auto& bear = HitCreature(p, kBear, "FAUNA");   // fora da tabela
  Heal(nv3);
  const float a = Bite(p, fauna, nv3).damage;
  Heal(nv3);
  const auto w = Bite(p, world, nv3);
  Heal(nv3);
  const auto s = Bite(p, sweep, nv3);
  REQUIRE(w.mode == "rule");
  REQUIRE(s.mode == "rule");
  REQUIRE(w.damage == Catch::Approx(a));
  REQUIRE(s.damage == Catch::Approx(a));
  Heal(nv3);
  const auto b = Bite(p, bear, nv3, false, .07f);
  REQUIRE(b.mode == "fraction");
  REQUIRE(b.after == Catch::Approx(.93));
}

TEST_CASE("srpCreatureHit skips missing/dead actors and checks the fraction",
          "[srp-creature-hit]")
{
  auto& p = HitWorld();
  HitGuard g(p);
  auto& nv3 = HitPlayer(p, 3);
  auto& wolf = HitCreature(p, kWolf, "FAUNA");
  REQUIRE(SrpCreatureHit(p, 0xff0effff, nv3.GetFormId(), false, .05f).mode ==
          "skip:no_aggressor");
  REQUIRE(SrpCreatureHit(p, wolf.GetFormId(), 0xff0effff, false, .05f).mode ==
          "skip:no_target");
  REQUIRE(Bite(p, wolf, wolf).mode == "skip:self");
  REQUIRE_THROWS(Bite(p, wolf, nv3, false, 1.5f));
  REQUIRE_THROWS(Bite(p, wolf, nv3, false, -0.1f));
  Heal(nv3);
  const auto r = Bite(p, wolf, nv3);
  REQUIRE_FALSE(r.mode.rfind("skip", 0) == 0);
}
