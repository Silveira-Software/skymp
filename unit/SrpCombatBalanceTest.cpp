#include "SrpCombatBalance.h"
#include "DynamicFields.h"
#include "HitData.h"
#include "MpActor.h"
#include "PartOne.h"
#include "SrpActorStats.h"
#include "SrpCollision.h"
#include "SrpOriginalImpact.h"
#include "SrpOriginalLifecycle.h"
#include "SrpOriginalReference.h"
#include "SrpOriginalStats.h"
#include "TestUtils.hpp"
#include "database_drivers/FileDatabase.h"
#include "formulas/TES5DamageFormula.h"
#include "save_storages/AsyncSaveStorage.h"
#include <catch2/catch_all.hpp>
#include <filesystem>
#include <unistd.h>

PartOne& GetPartOne();

// SRP E2 (04/12/2026): srpCombatBalanceV1. Rows below are the real porte-table
// rows from Producao/combate-e2-native-20261204/srpCombatBalanceV1.json.
namespace {
constexpr uint32_t kWolf = 0x23abe;       // EncWolf: Nv 18, vida 207, dano 15
constexpr uint32_t kChicken = 0xa91a0;    // EncChicken: Nv 1, vida 20, dano 3
constexpr uint32_t kBear = 0x23a8a;       // EncBear: Nv 39, vida 927, dano 39
constexpr uint32_t kIronDagger = 0x1397e; // 4
constexpr uint32_t kSparks = 0x2dd2a;

nlohmann::json Config()
{
  return {
    { "schemaVersion", 1 },
    { "enabled", true },
    { "armor", { { "k", 150 }, { "cap", .75 } } },
    { "levelFactor",
      { { "perLevel", .03 },
        { "min", .5 },
        { "max", 2.0 },
        { "pvp", true } } },
    { "player",
      { { "healthPerLevel", 8 },
        { "weaponPerLevel", .05 },
        { "weaponPerLevelPvp", true } } },
    { "powerAttack", { { "player", 2.0 }, { "creature", 1.5 } } },
    { "originals", { { "powerSneak", true }, { "healthFromTable", false } } },
    { "spell",
      { { "skipConditionalEffects", true },
        { "concentrationPulse", true },
        { "maxPulseSeconds", 1.0 },
        { "firstPulseSeconds", .5 } } },
    { "creatureSources", { "FAUNA", "ADMIN" } },
    { "creatures",
      { { { "base", "23abe:Skyrim.esm" },
          { "level", 18 },
          { "health", 207 },
          { "damage", 15 } },
        { { "base", "a91a0:Skyrim.esm" },
          { "level", 1 },
          { "health", 20 },
          { "damage", 3 } },
        { { "base", "23a8a:Skyrim.esm" },
          { "level", 39 },
          { "health", 927 },
          { "damage", 39 } },
        { { "base", "10ebaf:Skyrim.esm" }, // not an NPC_ (ACHR): skipped
          { "level", 5 },
          { "health", 50 },
          { "damage", 5 } } } }
  };
}

// Restores the shared world even if a REQUIRE fails mid-case.
struct BalanceGuard
{
  PartOne& p;
  explicit BalanceGuard(PartOne& p_, const nlohmann::json& c = Config())
    : p(p_)
  {
    p.worldState.ConfigureSrpCombatBalance(c);
  }
  ~BalanceGuard() { p.worldState.srpCombatBalance = nullptr; }
};

// Each GetPartOne() is a fresh world with a fake 25-damage formula; E2
// cases use the real chain head (TES5) so the numbers are the native ones.
PartOne& World()
{
  auto& p = GetPartOne();
  p.SetDamageFormula(std::make_unique<TES5DamageFormula>());
  return p;
}

uint32_t NextId()
{
  static uint32_t id = 0xff0e2000;
  return ++id;
}

MpActor& Player(PartOne& p, uint32_t level, uint32_t* idOut = nullptr)
{
  const uint32_t id = NextId();
  static int32_t profile = 7700;
  ++profile;
  p.CreateActor(id, { 0, 0, 0 }, 0, 0x3c, profile);
  auto& actor = p.worldState.GetFormAt<MpActor>(id);
  if (level) {
    nlohmann::json proj = { { "schemaVersion", 2 },
                            { "rulesVersion", "SRP-PROGRESSION-A1" },
                            { "revision", 1 },
                            { "level", level },
                            { "profileId", std::to_string(profile) },
                            { "characterId", "e2-" + std::to_string(profile) },
                            { "attributes",
                              { { "vigor", 0 },
                                { "strength", 0 },
                                { "dexterity", 0 },
                                { "intelligence", 0 },
                                { "willpower", 0 },
                                { "constitution", 0 } } } };
    actor.SetPropertyValueDump("srpActiveCharacterId",
                               proj.at("characterId").dump(), false, false);
    actor.SetPropertyValueDump("srpProgression", proj.dump(), false, false);
    actor.ApplySrpActorStats(proj);
  }
  if (idOut)
    *idOut = id;
  return actor;
}

MpActor& Creature(PartOne& p, uint32_t base, const char* source)
{
  const uint32_t id = NextId();
  p.worldState.AddForm(
    std::make_unique<MpActor>(
      LocationalData{ { 0, 0, 0 }, { 0, 0, 0 }, FormDesc::Tamriel() },
      FormCallbacks::DoNothing(), base),
    id);
  auto& actor = p.worldState.GetFormAt<MpActor>(id);
  if (source)
    actor.SetPropertyValueDump("srpSpawnSource", nlohmann::json(source).dump(),
                               false, false);
  return actor;
}

HitData Hit(const MpActor& a, const MpActor& t, uint32_t source,
            bool power = false)
{
  HitData h;
  h.aggressor = a.GetFormId();
  h.target = t.GetFormId();
  h.source = source;
  h.isPowerAttack = power;
  return h;
}

void WearIron(MpActor& actor)
{
  // 0x12e46 Iron Gauntlets (10) + 0x12e4b Iron Boots (10) = 20
  Inventory::ExtraData worn;
  worn.worn_ = true;
  Equipment eq;
  eq.inv.entries.push_back(Inventory::Entry(0x12e46, 1, worn));
  eq.inv.entries.push_back(Inventory::Entry(0x12e4b, 1, worn));
  actor.SetEquipment(eq);
}
}

TEST_CASE("E2 config is closed, fail-fast and off when absent or disabled",
          "[srp-e2]")
{
  auto& p = World();
  REQUIRE(p.worldState.GetSrpCombatBalance() == nullptr);
  {
    BalanceGuard g(p);
    const auto* b = p.worldState.GetSrpCombatBalance();
    REQUIRE(b);
    REQUIRE(b->creatures.size() == 3);
    REQUIRE(b->skippedBases == 1);
    REQUIRE(b->creatures.at(kWolf).level == 18);
  }
  REQUIRE(p.worldState.GetSrpCombatBalance() == nullptr);

  auto off = Config();
  off["enabled"] = false;
  p.worldState.ConfigureSrpCombatBalance(off);
  REQUIRE(p.worldState.GetSrpCombatBalance() == nullptr);

  auto bad = Config();
  bad["armor"]["cap"] = 1.5;
  REQUIRE_THROWS_WITH(p.worldState.ConfigureSrpCombatBalance(bad),
                      "SRP_COMBAT_BALANCE_INVALID_cap");
  bad = Config();
  bad["typo"] = 1;
  REQUIRE_THROWS_WITH(p.worldState.ConfigureSrpCombatBalance(bad),
                      "SRP_COMBAT_BALANCE_UNKNOWN_KEY_root_typo");
  bad = Config();
  bad["creatures"].push_back(bad["creatures"][0]);
  REQUIRE_THROWS_WITH(p.worldState.ConfigureSrpCombatBalance(bad),
                      "SRP_COMBAT_BALANCE_DUPLICATE_BASE");
  bad = Config();
  bad["creatures"][0]["level"] = 0;
  REQUIRE_THROWS_WITH(p.worldState.ConfigureSrpCombatBalance(bad),
                      "SRP_COMBAT_BALANCE_INVALID_creature");
  bad = Config();
  bad.erase("spell");
  REQUIRE_THROWS_WITH(p.worldState.ConfigureSrpCombatBalance(bad),
                      "SRP_COMBAT_BALANCE_INVALID_spell");
  p.worldState.srpCombatBalance = nullptr;
}

TEST_CASE("E2 armor, level factor and player weapon scale numbers", "[srp-e2]")
{
  auto& p = World();
  BalanceGuard g(p);
  const auto& b = *p.worldState.GetSrpCombatBalance();
  REQUIRE(b.ArmorPenalty(0) == Catch::Approx(1));
  REQUIRE(b.ArmorPenalty(96) == Catch::Approx(1 - 96.0 / 246.0));   // aco 39%
  REQUIRE(b.ArmorPenalty(144) == Catch::Approx(1 - 144.0 / 294.0)); // daed 49%
  REQUIRE(b.ArmorPenalty(100000) == Catch::Approx(.25));            // teto 75%

  auto& p1 = Player(p, 1);
  auto& p10 = Player(p, 10);
  auto& p50 = Player(p, 50);
  auto& legacy = Player(p, 0); // v1/no projection: level unknown
  auto& wolf = Creature(p, kWolf, "FAUNA");
  REQUIRE(b.CombatLevel(p10) == 10u);
  REQUIRE(b.CombatLevel(wolf) == 18u);
  REQUIRE_FALSE(b.CombatLevel(legacy).has_value());

  REQUIRE(b.LevelFactor(wolf, p10) == Catch::Approx(1.24));
  REQUIRE(b.LevelFactor(p10, wolf) == Catch::Approx(.76));
  REQUIRE(b.LevelFactor(p50, p1) == Catch::Approx(2.0)); // 1 + 1.47 -> 2.0
  REQUIRE(b.LevelFactor(p1, p50) == Catch::Approx(.5));  // 1 - 1.47 -> 0.5
  REQUIRE(b.LevelFactor(wolf, legacy) == Catch::Approx(1));
  REQUIRE(b.AttackerScale(p10, wolf) == Catch::Approx(1.45));
  REQUIRE(b.AttackerScale(p1, wolf) == Catch::Approx(1));
  REQUIRE(b.AttackerScale(legacy, wolf) == Catch::Approx(1));
  REQUIRE(b.AttackerScale(wolf, p10) == Catch::Approx(1));

  auto noPvp = Config();
  noPvp["levelFactor"]["pvp"] = false;
  noPvp["player"]["weaponPerLevelPvp"] = false;
  BalanceGuard g2(p, noPvp);
  const auto& c = *p.worldState.GetSrpCombatBalance();
  REQUIRE(c.LevelFactor(p50, p1) == Catch::Approx(1));
  REQUIRE(c.AttackerScale(p50, p1) == Catch::Approx(1));
  REQUIRE(c.AttackerScale(p50, wolf) == Catch::Approx(3.45));
}

TEST_CASE("E2 server creature health and bite; player health per level",
          "[srp-e2]")
{
  auto& p = World();
  auto& p10 = Player(p, 10);
  auto& legacy = Player(p, 0);
  // "Sem armadura": the fixture player spawns with a default outfit (5 worn
  // pieces, armor 60); strip it so the table numbers match.
  p10.SetEquipment(Equipment());
  legacy.SetEquipment(Equipment());
  auto& wolf = Creature(p, kWolf, "FAUNA");
  auto& worldWolf = Creature(p, kWolf, "WORLD");
  auto& bear = Creature(p, kBear, "ADMIN");
  const float playerBefore = p10.GetMaximumValues().health;
  const float legacyBefore = legacy.GetMaximumValues().health;
  const float wolfBefore = wolf.GetMaximumValues().health;
  const float biteBefore = p.CalculateDamage(wolf, p10, Hit(wolf, p10, 0x1f4));

  BalanceGuard g(p);
  REQUIRE(p10.GetMaximumValues().health == Catch::Approx(playerBefore + 72));
  REQUIRE(legacy.GetMaximumValues().health == Catch::Approx(legacyBefore));
  REQUIRE(wolf.GetMaximumValues().health == Catch::Approx(207));
  REQUIRE(bear.GetMaximumValues().health == Catch::Approx(927));
  REQUIRE(worldWolf.GetMaximumValues().health == Catch::Approx(wolfBefore));

  // Server wolf Nv 18 bites a Nv 10 player without armor: 15 x 1.24.
  REQUIRE(p.CalculateDamage(wolf, p10, Hit(wolf, p10, 0x1f4)) ==
          Catch::Approx(18.6));
  // Power bite of a creature: x1.5.
  REQUIRE(p.CalculateDamage(wolf, p10, Hit(wolf, p10, 0x1f4, true)) ==
          Catch::Approx(27.9));
  // Unknown (v1) player level: no level factor.
  REQUIRE(p.CalculateDamage(wolf, legacy, Hit(wolf, legacy, 0x1f4)) ==
          Catch::Approx(15));
  // A WORLD wolf is not a table creature: race bite, but the level factor
  // still uses the table level of its base (18 vs 10).
  REQUIRE(p.CalculateDamage(worldWolf, p10, Hit(worldWolf, p10, 0x1f4)) ==
          Catch::Approx(biteBefore * 1.24));

  // Armor 20 (iron gauntlets + boots): 1 - 20 / 170.
  WearIron(p10);
  REQUIRE(p.CalculateDamage(wolf, p10, Hit(wolf, p10, 0x1f4)) ==
          Catch::Approx(15 * (1 - 20.0 / 170.0) * 1.24));
  p10.SetEquipment(Equipment());

  // Player Nv 10, iron dagger 4, on the wolf: 4 x 1.45 x 0.76.
  REQUIRE(p.CalculateDamage(p10, wolf, Hit(p10, wolf, kIronDagger)) ==
          Catch::Approx(4 * 1.45 * .76));
  // Player power attack: x2.
  REQUIRE(p.CalculateDamage(p10, wolf, Hit(p10, wolf, kIronDagger, true)) ==
          Catch::Approx(4 * 1.45 * .76 * 2));
}

TEST_CASE("E2 spells drop perk-gated effects and pay concentration per pulse",
          "[srp-e2]")
{
  auto& p = World();
  auto& caster = Player(p, 1);
  auto& target = Player(p, 1);
  const auto spell = espm::GetData<espm::SPEL>(kSparks, &p.worldState);
  REQUIRE(spell.spellItem);
  REQUIRE(spell.spellItem->castType == espm::SPEL::CastType::Concentration);
  size_t conditional = 0;
  for (const auto& e : spell.effects)
    conditional += e.hasConditions ||
      espm::GetData<espm::MGEF>(e.effectFormId, &p.worldState).hasConditions;
  REQUIRE(conditional > 0);

  SpellCastData cast{
    caster.GetFormId(), target.GetFormId(), kSparks, false, false,
    SpellType::Left
  };
  TES5DamageFormula formula;
  const float before = formula.CalculateDamage(caster, target, cast);
  BalanceGuard g(p);
  const float after = formula.CalculateDamage(caster, target, cast);
  INFO("Sparks antes " << before << " depois " << after);
  REQUIRE(before == Catch::Approx(208));
  REQUIRE(after == Catch::Approx(8));

  const auto& b = *p.worldState.GetSrpCombatBalance();
  using namespace std::chrono_literals;
  const auto t0 = SrpCombatBalance::Clock::now();
  REQUIRE(b.ConcentrationPulse(1, 2, 3, t0) == Catch::Approx(.5));
  REQUIRE(b.ConcentrationPulse(1, 2, 3, t0 + 200ms) == Catch::Approx(.2));
  REQUIRE(b.ConcentrationPulse(1, 2, 3, t0 + 1700ms) == Catch::Approx(1));
  REQUIRE(b.ConcentrationPulse(1, 2, 3, t0 + 5000ms) == Catch::Approx(.5));
  REQUIRE(b.ConcentrationPulse(1, 9, 3, t0 + 5100ms) == Catch::Approx(.5));
  // 100 hits in one second pay one second of magnitude in total.
  float total = 0;
  for (int i = 1; i <= 100; ++i)
    total +=
      b.ConcentrationPulse(4, 5, 6, t0 + std::chrono::milliseconds(10 * i));
  REQUIRE(total == Catch::Approx(.5 + .99).margin(1e-3));
}

TEST_CASE("E2 old formulas are untouched without the settings key", "[srp-e2]")
{
  auto& p = World();
  REQUIRE(p.worldState.GetSrpCombatBalance() == nullptr);
  auto& a = Player(p, 30);
  auto& t = Player(p, 1);
  WearIron(t);
  // 4 x 0.01 x (100 - 20 x 0.12): the pre-E2 armor term, no level terms.
  REQUIRE(p.CalculateDamage(a, t, Hit(a, t, kIronDagger)) ==
          Catch::Approx(3.904));
  REQUIRE(p.CalculateDamage(a, t, Hit(a, t, kIronDagger, true)) ==
          Catch::Approx(7.808));
}

namespace {
constexpr uint32_t kCowRef = 0x10ebaf;
constexpr Networking::UserId kE2User = 17;

void E2Storage(PartOne& w)
{
  const auto path = std::filesystem::temp_directory_path() /
    ("srp-e2-" + std::to_string(getpid()));
  using Save =
    Viet::AsyncSaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>;
  w.worldState.AttachSaveStorage(
    std::make_shared<Save>(std::make_shared<FileDatabase>(
      path.string(), std::make_shared<spdlog::logger>("e2"), true)));
}
void E2Saved(PartOne& w, MpActor& actor)
{
  const auto g = w.worldState.GetChangeFormGeneration(actor.GetFormId());
  for (int i = 0;
       i < 2200 && !w.worldState.IsChangeFormSaved(actor.GetFormId(), g);
       ++i) {
    w.Tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  REQUIRE(w.worldState.IsChangeFormSaved(actor.GetFormId(), g));
}
nlohmann::json Shape(const std::string& base, const std::string& race)
{
  return {
    { "baseDesc", base },
    { "raceDesc", race },
    { "policy", "SERVER_MESH_PROXY_V1" },
    { "representation", "havok-triangles" },
    { "asset", "cow-proxy.nif" },
    { "localTransform", { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 } },
    { "vertices",
      { { -40, -40, 0 }, { 40, -40, 0 }, { 40, 40, 128 }, { -40, 40, 128 } } },
    { "triangles", { { 0, 1, 2 }, { 0, 2, 3 } } }
  };
}
}

TEST_CASE("E2 original impact records power/sneak of the hit packet",
          "[srp-e2][srp-original-impact]")
{
  auto& w = World();
  E2Storage(w);
  w.worldState.npcEnabled = true;
  auto& cow = w.worldState.GetFormAt<MpActor>(kCowRef);
  w.worldState.npcEnabled = false;
  SrpOriginalReference::Adopt(
    cow, { { "speciesId", "cow" }, { "policyRevision", "impact-1" } });
  E2Saved(w, cow);
  cow.ApplySrpOriginalStats();
  E2Saved(w, cow);
  {
    auto cf = cow.GetChangeForm();
    auto fields = cf.dynamicFields.GetAsJson();
    fields.erase(SrpOriginalImpact::kProperty);
    fields.erase(SrpOriginalImpact::kIdentityProperty);
    cf.dynamicFields = DynamicFields::FromJson(fields);
    cow.ApplyChangeForm(cf);
  }
  E2Saved(w, cow);

  w.serverState.Connect(kE2User, "test-guid-e2");
  NiPoint3 pos = cow.GetPos();
  pos.y -= 50.0f;
  const uint32_t cellId =
    cow.GetCellOrWorld().ToFormId(w.worldState.espmFiles);
  const uint32_t playerId = 0xff0e2fff;
  w.CreateActor(playerId, pos, 0, cellId, 9292);
  auto& player = w.worldState.GetFormAt<MpActor>(playerId);
  w.serverState.actorsMap.Set(kE2User, &player);
  player.SetPropertyValueDump("srpActiveCharacterId", "\"e2-PC\"", false,
                              false);
  nlohmann::json proj = { { "schemaVersion", 2 },
                          { "rulesVersion", "SRP-PROGRESSION-A1" },
                          { "revision", 1 },
                          { "profileId", "9292" },
                          { "characterId", "e2-PC" },
                          { "level", 10 },
                          { "attributes",
                            { { "vigor", 0 },
                              { "strength", 0 },
                              { "dexterity", 0 },
                              { "intelligence", 0 },
                              { "willpower", 0 },
                              { "constitution", 0 } } } };
  player.SetPropertyValueDump("srpProgression", proj.dump(), false, false);
  player.ApplySrpActorStats(proj);
  E2Saved(w, player);

  const auto files = w.worldState.espmFiles;
  const std::string hash(64, 'a');
  const double x = cow.GetPos().x, y = cow.GetPos().y, z = cow.GetPos().z;
  nlohmann::json doc = {
    { "schemaVersion", 1 },
    { "units", "skyrim-world" },
    { "bindings",
      { { "loadOrder",
          nlohmann::json::array(
            { { { "name", "fixture.esm" }, { "sha256", hash } } }) },
        { "assets",
          nlohmann::json::array(
            { { { "path", "cow-proxy.nif" }, { "sha256", hash } } }) },
        { "producerSha256", hash },
        { "coverageAuditSha256", hash } } },
    { "geometry", nlohmann::json::array() },
    { "coverage",
      nlohmann::json::array({ { { "worldOrCell", cellId },
                                { "min", { x - 1e4, y - 1e4, z - 1e4 } },
                                { "max", { x + 1e4, y + 1e4, z + 1e4 } },
                                { "complete", true } } }) },
    { "unresolved", nlohmann::json::array() },
    { "actorShapes",
      nlohmann::json::array(
        { Shape(FormDesc::FromFormId(cow.GetBaseId(), files).ToString(),
                FormDesc::FromFormId(cow.GetRaceId(), files).ToString()),
          Shape(
            FormDesc::FromFormId(player.GetBaseId(), files).ToString(),
            FormDesc::FromFormId(player.GetRaceId(), files).ToString()) }) }
  };
  auto scene = SrpCollision::Scene::Load(doc, doc.at("bindings"),
                                         SrpCollision::Scene::Digest(doc));
  w.worldState.InstallSrpCollisionScene(
    scene,
    { { "schemaVersion", 1 },
      { "dynamicAudit",
        { { "schemaVersion", 1 },
          { "worldOrCell", cellId },
          { "complete", true },
          { "blockers", nlohmann::json::array() } } } });

  BalanceGuard g(w);
  SrpOriginalImpact::StashAttackFlags("req-e2-power", { true, true });
  auto begun = SrpOriginalImpact::Begin(w, kE2User, kCowRef, "req-e2-power");
  SrpOriginalImpact::ForgetAttackFlags("req-e2-power");
  const auto& intent = begun.at("entry").at("intent");
  REQUIRE(intent.at("attack").at("power") == true);
  REQUIRE(intent.at("attack").at("sneak") == true);
  const auto opId = begun.at("operationId").get<std::string>();
  E2Saved(w, player);

  HitData plain;
  plain.aggressor = playerId;
  plain.target = kCowRef;
  plain.source = intent.at("weapon").at("source").get<uint32_t>();
  auto applied = SrpOriginalImpact::Apply(w, kE2User, opId);
  REQUIRE(applied.at("state") == "TARGET_SAVE_PENDING");
  const float damage = applied.at("targetReceipt").at("damage").get<float>();
  const float expected = w.CalculateDamage(player, cow, plain) * 2.f * 1.3f;
  INFO("dano no original " << damage << " esperado " << expected);
  REQUIRE(damage == Catch::Approx(expected));
  E2Saved(w, cow);
  w.worldState.InstallSrpCollisionScene(nullptr);
}
