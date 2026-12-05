#include "DynamicFields.h"
#include "HitData.h"
#include "MpActor.h"
#include "PartOne.h"
#include "SpellCastData.h"
#include "SrpActorModifiers.h"
#include "SrpActorStats.h"
#include "SrpCollision.h"
#include "SrpCombatBalance.h"
#include "SrpOriginalImpact.h"
#include "SrpOriginalReference.h"
#include "SrpOriginalStats.h"
#include "SrpPerkCombat.h"
#include "TestUtils.hpp"
#include "database_drivers/FileDatabase.h"
#include "formulas/TES5DamageFormula.h"
#include "save_storages/AsyncSaveStorage.h"
#include <catch2/catch_all.hpp>
#include <filesystem>
#include <unistd.h>

PartOne& GetPartOne();

// SRP perks Fase 2 (04/12/2026): srpPerkCombatV1. Perks come only from the
// gamemode ledger private.srpPerkAuthorityV1 (same rule as CTDA 448).
namespace {
// Skyrim.esm weapons / armor / spells used by the numbers below.
constexpr uint32_t kSteelSword = 0x13989;      // 1H sword, 8
constexpr uint32_t kIronDagger = 0x1397e;      // 1H dagger, 4
constexpr uint32_t kSteelGreatsword = 0x13987; // 2H sword
constexpr uint32_t kSteelBattleaxe = 0x13980;  // 2H axe
constexpr uint32_t kHuntingBow = 0x13985;      // bow
constexpr uint32_t kUnarmed = 0x1f4;
constexpr uint32_t kSteelCuirass = 0x13952;   // heavy, 31
constexpr uint32_t kLeatherCuirass = 0x3619e; // light, 26
constexpr uint32_t kFarmClothes = 0x1be1a;    // clothing
constexpr uint32_t kFirebolt = 0x1c789; // 0x12fcd is Flames (8)
constexpr uint32_t kIceSpike = 0x2b96c;
constexpr uint32_t kLightningBolt = 0x2dd29;

const char* kArmsman00 = "babe4:Skyrim.esm";   // x1.2
const char* kArmsman20 = "79343:Skyrim.esm";   // x1.4
const char* kArmsman80 = "79345:Skyrim.esm";   // x2.0
const char* kBarbarian40 = "79347:Skyrim.esm"; // x1.6
const char* kOverdraw60 = "7934d:Skyrim.esm";  // x1.8
const char* kJuggernaut00 = "bcd2a:Skyrim.esm";  // x1.2
const char* kJuggernaut80 = "79374:Skyrim.esm";  // x2.0
const char* kAgile20 = "79376:Skyrim.esm";       // x1.4
const char* kAugFlames = "581e7:Skyrim.esm";     // x1.25
const char* kAugFlames60 = "10fcf8:Skyrim.esm";  // x1.5
const char* kAugFrost = "581ea:Skyrim.esm";      // x1.25
const char* kAugShock60 = "10fcfa:Skyrim.esm";   // x1.5

// Restores the shared world even if a REQUIRE fails mid-case.
struct PerkGuard
{
  PartOne& p;
  explicit PerkGuard(PartOne& p_, nlohmann::json value = true)
    : p(p_)
  {
    p.worldState.ConfigureSrpPerkCombat(value);
  }
  ~PerkGuard() { p.worldState.srpPerkCombat = nullptr; }
};
struct BalanceOff
{
  PartOne& p;
  ~BalanceOff() { p.worldState.srpCombatBalance = nullptr; }
};

PartOne& World()
{
  auto& p = GetPartOne();
  p.SetDamageFormula(std::make_unique<TES5DamageFormula>());
  return p;
}

uint32_t NextId()
{
  static uint32_t id = 0xff0f2000;
  return ++id;
}

std::string CharacterId(const MpActor& a)
{
  return "pk-" + std::to_string(a.GetProfileId());
}

// Player actor with a character id and NO equipment (so armor is explicit).
MpActor& Player(PartOne& p, uint32_t level = 0)
{
  const uint32_t id = NextId();
  static int32_t profile = 8800;
  ++profile;
  p.CreateActor(id, { 0, 0, 0 }, 0, 0x3c, profile);
  auto& actor = p.worldState.GetFormAt<MpActor>(id);
  actor.SetPropertyValueDump("srpActiveCharacterId",
                             nlohmann::json(CharacterId(actor)).dump(), false,
                             false);
  if (level) {
    nlohmann::json proj = {
      { "schemaVersion", 2 },
      { "rulesVersion", "SRP-PROGRESSION-A1" },
      { "revision", 1 },
      { "level", level },
      { "profileId", std::to_string(profile) },
      { "characterId", CharacterId(actor) },
      { "attributes",
        { { "vigor", 0 },
          { "strength", 0 },
          { "dexterity", 0 },
          { "intelligence", 0 },
          { "willpower", 0 },
          { "constitution", 0 } } }
    };
    actor.SetPropertyValueDump("srpProgression", proj.dump(), false, false);
    actor.ApplySrpActorStats(proj);
  }
  actor.SetEquipment(Equipment{});
  return actor;
}

nlohmann::json LedgerJson(const MpActor& a, std::vector<std::string> perks)
{
  return { { "schemaVersion", 1 },
           { "authority", "SRP-PERKS-V1" },
           { "complete", true },
           { "profileId", std::to_string(a.GetProfileId()) },
           { "characterId", CharacterId(a) },
           { "revision", 3 },
           { "perks", perks } };
}

void SetLedger(MpActor& a, const nlohmann::json& ledger)
{
  a.SetPropertyValueDump(SrpActorModifiers::kPerkAuthorityProperty,
                         ledger.dump(), false, false);
}

void Perks(MpActor& a, std::vector<std::string> perks)
{
  SetLedger(a, LedgerJson(a, std::move(perks)));
}

void Wear(MpActor& a, std::vector<uint32_t> armor)
{
  Equipment eq;
  for (auto id : armor) {
    Inventory::Entry e(id, 1);
    e.SetWorn(Inventory::Worn::Right);
    eq.inv.entries.push_back(e);
  }
  a.SetEquipment(eq);
}

HitData Hit(const MpActor& a, const MpActor& t, uint32_t source)
{
  HitData h;
  h.aggressor = a.GetFormId();
  h.target = t.GetFormId();
  h.source = source;
  return h;
}

SpellCastData Cast(const MpActor& a, const MpActor& t, uint32_t spell)
{
  return { a.GetFormId(), t.GetFormId(), spell, false, false,
           SpellType::Left };
}

using C = SrpPerkCombat::Category;

// srpCombatBalanceV1 as in Producao/combate-e2-native-20261204 (no creatures).
nlohmann::json E2Config()
{
  return
    { { "schemaVersion", 1 },
      { "enabled", true },
      { "armor", { { "k", 150 }, { "cap", .75 } } },
      { "levelFactor",
        { { "perLevel", .03 }, { "min", .5 }, { "max", 2.0 }, { "pvp", true } } },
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
      { "creatureSources", { "FAUNA" } },
      { "creatures", nlohmann::json::array() } };
}

// Hostile Health magnitude of a spell split by the MGEF resist value:
// first = effects with the given resist, second = every other summed effect.
std::pair<float, float> Split(PartOne& p, uint32_t spell, espm::ActorValue resist,
                              bool skipConditional = false)
{
  std::pair<float, float> out{ 0.f, 0.f };
  for (const auto& e : espm::GetData<espm::SPEL>(spell, &p.worldState).effects) {
    if (!e.effectItem || !e.effectFormId)
      continue;
    const auto m = espm::GetData<espm::MGEF>(e.effectFormId, &p.worldState);
    if (skipConditional && (e.hasConditions || m.hasConditions))
      continue;
    if (!(m.data.IsFlagSet(espm::MGEF::Flags::Hostile) ||
          m.data.IsFlagSet(espm::MGEF::Flags::Detrimental)) ||
        m.data.primaryAV != espm::ActorValue::Health)
      continue;
    (m.data.resistValue == resist ? out.first : out.second) +=
      e.effectItem->magnitude;
  }
  return out;
}

// Pre-E2 armor term: 0.01 x (100 - min(A x 0.12, 80)).
float OldArmor(float a)
{
  return 0.01f * (100.f - std::min(a * 0.12f, 80.f));
}
}

TEST_CASE("Perks config: boolean, off when absent/false, table resolves",
          "[srp-perks]")
{
  auto& p = World();
  REQUIRE(p.worldState.GetSrpPerkCombat() == nullptr);
  {
    PerkGuard g(p);
    const auto* pc = p.worldState.GetSrpPerkCombat();
    REQUIRE(pc);
    REQUIRE(SrpPerkCombat::Table().size() == 31);
    REQUIRE(pc->perks.size() == 31);
    REQUIRE(pc->skippedPerks == 0);
  }
  REQUIRE(p.worldState.GetSrpPerkCombat() == nullptr);
  p.worldState.ConfigureSrpPerkCombat(false);
  REQUIRE(p.worldState.GetSrpPerkCombat() == nullptr);
  REQUIRE_THROWS_WITH(p.worldState.ConfigureSrpPerkCombat("true"),
                      "SRP_PERK_COMBAT_INVALID");
  REQUIRE_THROWS_WITH(p.worldState.ConfigureSrpPerkCombat(
                        nlohmann::json{ { "enabled", true } }),
                      "SRP_PERK_COMBAT_INVALID");
  REQUIRE(p.worldState.GetSrpPerkCombat() == nullptr);
}

TEST_CASE("Perks ledger: valid, invalid, foreign character; best rank wins",
          "[srp-perks]")
{
  auto& p = World();
  PerkGuard g(p);
  const auto& pc = *p.worldState.GetSrpPerkCombat();
  auto& a = Player(p);

  // No ledger: x1.
  REQUIRE(pc.Read(a)[C::OneHanded] == 1.f);

  // Ranks do not stack: 1/5 + 2/5 = x1.4 (never 1.2 x 1.4).
  Perks(a, { kArmsman00, kArmsman20 });
  REQUIRE(pc.Read(a)[C::OneHanded] == 1.4f);
  Perks(a, { kArmsman80, kArmsman00 });
  REQUIRE(pc.Read(a)[C::OneHanded] == 2.f);
  Perks(a, { kAugFlames, kAugFlames60, kJuggernaut00, kAgile20, kBarbarian40,
             kOverdraw60, kAugFrost, kAugShock60 });
  auto f = pc.Read(a);
  REQUIRE(f[C::OneHanded] == 1.f);
  REQUIRE(f[C::TwoHanded] == 1.6f);
  REQUIRE(f[C::Archery] == 1.8f);
  REQUIRE(f[C::HeavyArmor] == 1.2f);
  REQUIRE(f[C::LightArmor] == 1.4f);
  REQUIRE(f[C::Fire] == 1.5f);
  REQUIRE(f[C::Frost] == 1.25f);
  REQUIRE(f[C::Shock] == 1.5f);

  // A valid non-combat perk is simply ignored.
  Perks(a, { "581f9:Skyrim.esm", kArmsman20 });
  REQUIRE(pc.Read(a)[C::OneHanded] == 1.4f);

  // Invalid ledgers: every factor x1 (same rule as CTDA 448).
  const auto good = LedgerJson(a, { kArmsman80 });
  std::vector<nlohmann::json> bad(9, good);
  bad[0]["schemaVersion"] = 2;
  bad[1]["authority"] = "OTHER";
  bad[2]["complete"] = false;
  bad[3]["revision"] = 0;
  bad[4]["profileId"] = "999999";
  bad[5]["characterId"] = "outro-personagem";
  bad[6]["perks"] = nlohmann::json::array({ kArmsman80, kArmsman80 });
  bad[7]["perks"] = nlohmann::json::array({ kArmsman80, "1397e:Skyrim.esm" });
  bad[8]["perks"] = nlohmann::json::array({ kArmsman80, "zz:Nada.esm" });
  for (size_t i = 0; i < bad.size(); ++i) {
    INFO("ledger invalido " << i);
    SetLedger(a, bad[i]);
    REQUIRE(pc.Read(a)[C::OneHanded] == 1.f);
  }
  SetLedger(a, good);
  REQUIRE(pc.Read(a)[C::OneHanded] == 2.f);

  // Ledger of another character on this actor (character switched): x1.
  a.SetPropertyValueDump("srpActiveCharacterId", "\"outro\"", false, false);
  REQUIRE(pc.Read(a)[C::OneHanded] == 1.f);
}

TEST_CASE("Perks weapon: one hand vs two hands vs bow vs unarmed",
          "[srp-perks]")
{
  auto& p = World();
  auto& a = Player(p);
  auto& t = Player(p);
  const auto anim = [&](uint32_t id) {
    return espm::GetData<espm::WEAP>(id, &p.worldState).weapDNAM->animType;
  };
  using A = espm::WEAP::AnimType;
  REQUIRE(anim(kSteelSword) == A::OneHandSword);
  REQUIRE(anim(kIronDagger) == A::OneHandDagger);
  REQUIRE(anim(kSteelGreatsword) == A::TwoHandSword);
  REQUIRE(anim(kSteelBattleaxe) == A::TwoHandAxe);
  REQUIRE(anim(kHuntingBow) == A::Bow);

  std::map<uint32_t, float> before;
  for (auto w : { kSteelSword, kIronDagger, kSteelGreatsword, kSteelBattleaxe,
                  kHuntingBow, kUnarmed })
    before[w] = p.CalculateDamage(a, t, Hit(a, t, w));
  // Steel sword 8, no armor: 8.
  REQUIRE(before[kSteelSword] == Catch::Approx(8));

  PerkGuard g(p);
  Perks(a, { kArmsman00 });
  REQUIRE(p.CalculateDamage(a, t, Hit(a, t, kSteelSword)) ==
          Catch::Approx(8 * 1.2));
  Perks(a, { kArmsman00, kArmsman80 });
  REQUIRE(p.CalculateDamage(a, t, Hit(a, t, kSteelSword)) ==
          Catch::Approx(16));
  REQUIRE(p.CalculateDamage(a, t, Hit(a, t, kIronDagger)) ==
          Catch::Approx(before[kIronDagger] * 2));
  // One-handed perk does nothing for 2H, bow or fists.
  for (auto w : { kSteelGreatsword, kSteelBattleaxe, kHuntingBow, kUnarmed })
    REQUIRE(p.CalculateDamage(a, t, Hit(a, t, w)) == before[w]);

  Perks(a, { kBarbarian40 });
  REQUIRE(p.CalculateDamage(a, t, Hit(a, t, kSteelGreatsword)) ==
          Catch::Approx(before[kSteelGreatsword] * 1.6));
  REQUIRE(p.CalculateDamage(a, t, Hit(a, t, kSteelBattleaxe)) ==
          Catch::Approx(before[kSteelBattleaxe] * 1.6));
  REQUIRE(p.CalculateDamage(a, t, Hit(a, t, kSteelSword)) ==
          before[kSteelSword]);

  Perks(a, { kOverdraw60 });
  REQUIRE(p.CalculateDamage(a, t, Hit(a, t, kHuntingBow)) ==
          Catch::Approx(before[kHuntingBow] * 1.8));
  REQUIRE(p.CalculateDamage(a, t, Hit(a, t, kUnarmed)) == before[kUnarmed]);

  // Perks of the TARGET never scale the attacker's weapon.
  Perks(a, {});
  Perks(t, { kArmsman80, kBarbarian40, kOverdraw60 });
  for (const auto& [w, d] : before)
    REQUIRE(p.CalculateDamage(a, t, Hit(a, t, w)) == d);
}

TEST_CASE("Perks armor: heavy vs light vs clothing, old and E2 reduction",
          "[srp-perks]")
{
  auto& p = World();
  auto& a = Player(p);
  auto& t = Player(p);
  const auto data = [&](uint32_t id) {
    return espm::GetData<espm::ARMO>(id, &p.worldState);
  };
  REQUIRE(data(kSteelCuirass).armorType == 1);
  REQUIRE(data(kLeatherCuirass).armorType == 0);
  REQUIRE(data(kFarmClothes).armorType == 2);
  const float steel = data(kSteelCuirass).baseRatingX100 / 100.f;
  const float leather = data(kLeatherCuirass).baseRatingX100 / 100.f;
  INFO("aco " << steel << " couro " << leather);
  REQUIRE(steel == Catch::Approx(31));
  REQUIRE(leather == Catch::Approx(26));

  const auto hit = [&] {
    return p.CalculateDamage(a, t, Hit(a, t, kSteelSword));
  };
  Wear(t, { kSteelCuirass, kFarmClothes });
  const float heavyBefore = hit();
  REQUIRE(heavyBefore == Catch::Approx(8 * OldArmor(steel)));
  Wear(t, { kLeatherCuirass, kFarmClothes });
  const float lightBefore = hit();
  REQUIRE(lightBefore == Catch::Approx(8 * OldArmor(leather)));

  PerkGuard g(p);
  Perks(t, { kJuggernaut00 });
  Wear(t, { kSteelCuirass, kFarmClothes });
  REQUIRE(hit() == Catch::Approx(8 * OldArmor(steel * 1.2f)));
  Perks(t, { kJuggernaut00, kJuggernaut80 });
  REQUIRE(hit() == Catch::Approx(8 * OldArmor(steel * 2.f)));
  // Juggernaut does nothing for light armor; Agile Defender nothing for heavy.
  Wear(t, { kLeatherCuirass, kFarmClothes });
  REQUIRE(hit() == lightBefore);
  Perks(t, { kAgile20 });
  REQUIRE(hit() == Catch::Approx(8 * OldArmor(leather * 1.4f)));
  Wear(t, { kSteelCuirass, kFarmClothes });
  REQUIRE(hit() == heavyBefore);
  // Clothing alone (rating 0) stays 0 with any perk.
  Perks(t, { kJuggernaut80, kAgile20 });
  Wear(t, { kFarmClothes });
  REQUIRE(hit() == Catch::Approx(8));
  // Perks of the ATTACKER never raise the target's armor.
  Perks(t, {});
  Perks(a, { kJuggernaut80, kAgile20 });
  Wear(t, { kSteelCuirass });
  REQUIRE(hit() == heavyBefore);

  // E2 reduction A/(A+150) uses the scaled rating too.
  BalanceOff off{ p };
  p.worldState.ConfigureSrpCombatBalance(E2Config());
  Perks(a, {});
  const float e2Before = hit();
  REQUIRE(e2Before == Catch::Approx(8 * (1 - steel / (steel + 150))));
  Perks(t, { kJuggernaut80 });
  const float s2 = steel * 2.f;
  REQUIRE(hit() == Catch::Approx(8 * (1 - s2 / (s2 + 150))));
}

TEST_CASE("Perks spells: fire, frost, shock and effects without resist",
          "[srp-perks]")
{
  auto& p = World();
  auto& a = Player(p);
  auto& t = Player(p);
  TES5DamageFormula formula;
  const auto base = [&](uint32_t spell) {
    return formula.CalculateDamage(a, t, Cast(a, t, spell));
  };
  using AV = espm::ActorValue;
  const float fire = base(kFirebolt), frost = base(kIceSpike),
              shock = base(kLightningBolt);
  const auto fb = Split(p, kFirebolt, AV::FireResist);
  const auto is = Split(p, kIceSpike, AV::FrostResist);
  const auto lb = Split(p, kLightningBolt, AV::ElectricResist);
  INFO("firebolt " << fire << " (fogo " << fb.first << " + outros " << fb.second
                   << ") ice spike " << frost << " (gelo " << is.first
                   << ") lightning " << shock << " (choque " << lb.first
                   << " + outros " << lb.second << ")");
  REQUIRE(fire == Catch::Approx(fb.first + fb.second));
  REQUIRE(frost == Catch::Approx(is.first + is.second));
  REQUIRE(shock == Catch::Approx(lb.first + lb.second));
  REQUIRE(fb.first > 0);
  REQUIRE(is.first > 0);
  REQUIRE(lb.first > 0);

  // Effects without fire/frost/shock resist are never scaled.
  espm::MGEF::DATA none{};
  SrpPerkCombat::Factors all;
  all.value.fill(3.f);
  REQUIRE(SrpPerkCombat::Spell(all, none) == 1.f);
  none.resistValue = AV::PoisonResist;
  REQUIRE(SrpPerkCombat::Spell(all, none) == 1.f);

  PerkGuard g(p);
  Perks(a, { kAugFlames });
  REQUIRE(base(kFirebolt) == Catch::Approx(fb.first * 1.25 + fb.second));
  REQUIRE(base(kIceSpike) == frost);
  REQUIRE(base(kLightningBolt) == shock);
  Perks(a, { kAugFlames60, kAugFlames });
  REQUIRE(base(kFirebolt) == Catch::Approx(fb.first * 1.5 + fb.second));
  Perks(a, { kAugFrost });
  REQUIRE(base(kIceSpike) == Catch::Approx(is.first * 1.25 + is.second));
  REQUIRE(base(kFirebolt) == fire);
  Perks(a, { kAugShock60 });
  REQUIRE(base(kLightningBolt) == Catch::Approx(lb.first * 1.5 + lb.second));
  // Target perks never scale the caster's spell.
  Perks(a, {});
  Perks(t, { kAugFlames60, kAugFrost, kAugShock60 });
  REQUIRE(base(kFirebolt) == fire);

  // Full server path (PartOne): magic resist / level terms unchanged.
  Perks(t, {});
  const float partOneBefore = p.CalculateDamage(a, t, Cast(a, t, kFirebolt));
  Perks(a, { kAugFlames });
  REQUIRE(p.CalculateDamage(a, t, Cast(a, t, kFirebolt)) ==
          Catch::Approx(partOneBefore * (fb.first * 1.25 + fb.second) /
                        (fb.first + fb.second)));

  // With E2 (perk-gated effects skipped) the perk scales what is left.
  BalanceOff off{ p };
  p.worldState.ConfigureSrpCombatBalance(E2Config());
  const auto fbE2 = Split(p, kFirebolt, AV::FireResist, true);
  INFO("firebolt E2: fogo " << fbE2.first << " + outros " << fbE2.second);
  Perks(a, {});
  REQUIRE(base(kFirebolt) == Catch::Approx(fbE2.first + fbE2.second));
  Perks(a, { kAugFlames });
  REQUIRE(base(kFirebolt) == Catch::Approx(fbE2.first * 1.25 + fbE2.second));
}

TEST_CASE("Perks off: numbers identical to the current native", "[srp-perks]")
{
  auto& p = World();
  auto& a = Player(p, 10);
  auto& t = Player(p, 10);
  Wear(t, { kSteelCuirass, kLeatherCuirass, kFarmClothes });
  const auto snapshot = [&] {
    std::vector<float> v;
    for (auto w : { kSteelSword, kSteelGreatsword, kHuntingBow, kUnarmed })
      v.push_back(p.CalculateDamage(a, t, Hit(a, t, w)));
    for (auto s : { kFirebolt, kIceSpike, kLightningBolt })
      v.push_back(p.CalculateDamage(a, t, Cast(a, t, s)));
    return v;
  };
  const auto baseline = snapshot(); // no key, no ledger
  Perks(a, { kArmsman80, kBarbarian40, kOverdraw60, kAugFlames60, kAugFrost,
             kAugShock60 });
  Perks(t, { kJuggernaut80, kAgile20 });
  REQUIRE(snapshot() == baseline); // ledgers present, key absent
  p.worldState.ConfigureSrpPerkCombat(false);
  REQUIRE(snapshot() == baseline); // key false
  {
    PerkGuard g(p);
    REQUIRE(snapshot() != baseline);
    // Key on but ledgers removed / foreign: bit-identical to the baseline.
    a.SetPropertyValueDump(SrpActorModifiers::kPerkAuthorityProperty, "null",
                           false, false);
    auto foreign = LedgerJson(t, { kJuggernaut80, kAgile20 });
    foreign["characterId"] = "outro";
    SetLedger(t, foreign);
    REQUIRE(snapshot() == baseline);
  }
  REQUIRE(snapshot() == baseline);
}

TEST_CASE("Perks PvP with E2: attacker weapon perk and defender armor perk",
          "[srp-perks]")
{
  auto& p = World();
  auto& a = Player(p, 10);
  auto& t = Player(p, 10);
  Wear(t, { kSteelCuirass });
  BalanceOff off{ p };
  p.worldState.ConfigureSrpCombatBalance(E2Config());
  const float before = p.CalculateDamage(a, t, Hit(a, t, kSteelSword));
  // Nv 10 vs Nv 10: level factor 1, weapon bonus 1 + 0.05 x 9 = 1.45.
  REQUIRE(before == Catch::Approx(8 * (1 - 31.f / 181) * 1.45));
  PerkGuard g(p);
  Perks(a, { kArmsman20 });
  Perks(t, { kJuggernaut80 });
  const float after = p.CalculateDamage(a, t, Hit(a, t, kSteelSword));
  INFO("PvP espada de aco antes " << before << " depois " << after);
  REQUIRE(after == Catch::Approx(8 * 1.4 * (1 - 62.f / 212) * 1.45));
  // Power attack still x2 on top.
  auto power = Hit(a, t, kSteelSword);
  power.isPowerAttack = true;
  REQUIRE(p.CalculateDamage(a, t, power) == Catch::Approx(after * 2));
}

namespace {
constexpr uint32_t kCowRef = 0x10ebaf;
constexpr Networking::UserId kPerkUser = 23;

void PerkStorage(PartOne& w)
{
  const auto path = std::filesystem::temp_directory_path() /
    ("srp-perks-" + std::to_string(getpid()));
  using Save =
    Viet::AsyncSaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>;
  w.worldState.AttachSaveStorage(std::make_shared<Save>(
    std::make_shared<FileDatabase>(
      path.string(), std::make_shared<spdlog::logger>("perks"), true)));
}
void PerkSaved(PartOne& w, MpActor& actor)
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
nlohmann::json PerkShape(const std::string& base, const std::string& race)
{
  return { { "baseDesc", base },
           { "raceDesc", race },
           { "policy", "SERVER_MESH_PROXY_V1" },
           { "representation", "havok-triangles" },
           { "asset", "cow-proxy.nif" },
           { "localTransform", { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 } },
           { "vertices",
             { { -40, -40, 0 }, { 40, -40, 0 }, { 40, 40, 128 }, { -40, 40, 128 } } },
           { "triangles", { { 0, 1, 2 }, { 0, 2, 3 } } } };
}
}

TEST_CASE("Perks count on original impact (player sword vs original cow)",
          "[srp-perks][srp-original-impact]")
{
  auto& w = World();
  PerkStorage(w);
  w.worldState.npcEnabled = true;
  auto& cow = w.worldState.GetFormAt<MpActor>(kCowRef);
  w.worldState.npcEnabled = false;
  SrpOriginalReference::Adopt(
    cow, { { "speciesId", "cow" }, { "policyRevision", "impact-1" } });
  PerkSaved(w, cow);
  cow.ApplySrpOriginalStats();
  PerkSaved(w, cow);
  {
    auto cf = cow.GetChangeForm();
    auto fields = cf.dynamicFields.GetAsJson();
    fields.erase(SrpOriginalImpact::kProperty);
    fields.erase(SrpOriginalImpact::kIdentityProperty);
    cf.dynamicFields = DynamicFields::FromJson(fields);
    cow.ApplyChangeForm(cf);
  }
  PerkSaved(w, cow);

  w.serverState.Connect(kPerkUser, "test-guid-perks");
  NiPoint3 pos = cow.GetPos();
  pos.y -= 50.0f;
  const uint32_t cellId =
    cow.GetCellOrWorld().ToFormId(w.worldState.espmFiles);
  const uint32_t playerId = 0xff0f2fff;
  w.CreateActor(playerId, pos, 0, cellId, 9393);
  auto& player = w.worldState.GetFormAt<MpActor>(playerId);
  w.serverState.actorsMap.Set(kPerkUser, &player);
  player.SetPropertyValueDump("srpActiveCharacterId", "\"pk-PC\"", false,
                              false);
  nlohmann::json proj = {
    { "schemaVersion", 2 }, { "rulesVersion", "SRP-PROGRESSION-A1" },
    { "revision", 1 },      { "profileId", "9393" },
    { "characterId", "pk-PC" }, { "level", 10 },
    { "attributes",
      { { "vigor", 0 },
        { "strength", 0 },
        { "dexterity", 0 },
        { "intelligence", 0 },
        { "willpower", 0 },
        { "constitution", 0 } } }
  };
  player.SetPropertyValueDump("srpProgression", proj.dump(), false, false);
  player.ApplySrpActorStats(proj);
  // Steel sword in the right hand (inventory + equipment).
  Inventory inv;
  Inventory::Entry sword(kSteelSword, 1);
  inv.entries.push_back(sword);
  player.SetInventory(inv);
  Equipment eq;
  sword.SetWorn(Inventory::Worn::Right);
  eq.inv.entries.push_back(sword);
  player.SetEquipment(eq);
  SetLedger(player,
            { { "schemaVersion", 1 },
              { "authority", "SRP-PERKS-V1" },
              { "complete", true },
              { "profileId", "9393" },
              { "characterId", "pk-PC" },
              { "revision", 1 },
              { "perks", nlohmann::json::array({ kArmsman00 }) } });
  PerkSaved(w, player);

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
        { PerkShape(FormDesc::FromFormId(cow.GetBaseId(), files).ToString(),
                    FormDesc::FromFormId(cow.GetRaceId(), files).ToString()),
          PerkShape(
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

  HitData plain;
  plain.aggressor = playerId;
  plain.target = kCowRef;
  plain.source = kSteelSword;
  const float withoutPerks = w.CalculateDamage(player, cow, plain);

  PerkGuard g(w);
  auto begun = SrpOriginalImpact::Begin(w, kPerkUser, kCowRef, "req-perk-1");
  const auto& intent = begun.at("entry").at("intent");
  REQUIRE(intent.at("weapon").at("source").get<uint32_t>() == kSteelSword);
  const auto opId = begun.at("operationId").get<std::string>();
  PerkSaved(w, player);
  auto applied = SrpOriginalImpact::Apply(w, kPerkUser, opId);
  REQUIRE(applied.at("state") == "TARGET_SAVE_PENDING");
  const float damage = applied.at("targetReceipt").at("damage").get<float>();
  INFO("original: sem perk " << withoutPerks << " com Armsman 1/5 "
                             << damage);
  REQUIRE(damage == Catch::Approx(withoutPerks * 1.2));
  PerkSaved(w, cow);
  w.worldState.InstallSrpCollisionScene(nullptr);
}
