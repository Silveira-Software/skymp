#pragma once

#include "libespm/espm.h"
#include <array>
#include <cstdint>
#include <memory>
#include <nlohmann/json.hpp>
#include <unordered_map>
#include <utility>
#include <vector>

class MpActor;
class WorldState;

// SRP perks, Fase 2 (04/12/2026): combat perks count in the damage the server
// computes. Server-settings key srpPerkCombatV1 (top-level boolean). Absent or
// false = every factor below is x1 and the formulas run exactly as before.
//
// The perks an actor has come only from the gamemode ledger
// private.srpPerkAuthorityV1, validated exactly like the CTDA HasPerk (448)
// gate (SrpActorModifiers::ReadPerkLedger). No ledger, an invalid ledger or a
// ledger of another profile/character = no perks (x1).
//
// Per category the HIGHEST multiplier among the owned ranks wins (ranks do not
// stack: Armsman 2/5 = x1.4, never 1.2 x 1.4). Multipliers are the vanilla
// Skyrim.esm values (Producao/pericias-perks-20261204/dados/perks-combate-fase2.json).
//  - oneHanded / twoHanded / archery: attacker physical damage, by the WEAP
//    animation type of the hit source (unarmed / staff / other = x1);
//  - heavyArmor / lightArmor: BASE rating of each worn ARMO of the defender,
//    by its BOD2/BODT armor type (clothing = x1), before cap and reduction;
//  - fire / frost / shock: magnitude of the hostile Health effects of the
//    attacker's spell, by the MGEF resist value (Fire/Frost/ElectricResist).
struct SrpPerkCombat
{
  static constexpr const char* kSettingsKey = "srpPerkCombatV1";

  enum class Category : uint8_t
  {
    OneHanded,
    TwoHanded,
    Archery,
    HeavyArmor,
    LightArmor,
    Fire,
    Frost,
    Shock,
    Count
  };

  struct Rank
  {
    uint32_t skyrimFormId; // local id in Skyrim.esm
    const char* edid;
    Category category;
    float multiplier;
  };
  static const std::vector<Rank>& Table();
  static const char* CategoryName(Category category);

  struct Factors
  {
    Factors() { value.fill(1.f); }
    float operator[](Category c) const { return value[size_t(c)]; }
    std::array<float, size_t(Category::Count)> value;
  };

  // Global formId -> (category, multiplier), resolved at configure time.
  std::unordered_map<uint32_t, std::pair<Category, float>> perks;
  size_t skippedPerks = 0;

  // true = on; false = nullptr (off). Anything but a boolean throws
  // SRP_PERK_COMBAT_INVALID (closed config, like srpCombatBalanceV1).
  static std::shared_ptr<SrpPerkCombat> Parse(const nlohmann::json& config,
                                              const WorldState& world);

  // Best multiplier per category of the actor's valid ledger; all x1 when
  // the ledger is absent/invalid/foreign. Never throws.
  Factors Read(const MpActor& actor) const;

  // x1 for unarmed (0x1f4), non-WEAP sources and non-combat animation types.
  static float Weapon(const Factors& factors, uint32_t source,
                      WorldState* world);
  static float Armor(const Factors& factors, const espm::ARMO::Data& armor);
  static float Spell(const Factors& factors, const espm::MGEF::DATA& effect);

  nlohmann::json Inspect() const;
};
