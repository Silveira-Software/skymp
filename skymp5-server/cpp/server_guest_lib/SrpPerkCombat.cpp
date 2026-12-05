#include "SrpPerkCombat.h"

#include "FormDesc.h"
#include "MpActor.h"
#include "SrpActorModifiers.h"
#include "WorldState.h"
#include <algorithm>
#include <spdlog/spdlog.h>
#include <stdexcept>

const std::vector<SrpPerkCombat::Rank>& SrpPerkCombat::Table()
{
  using C = Category;
  // perks-combate-fase2.json (Skyrim.esm PERK entry points, float values).
  static const std::vector<Rank> kTable = {
    { 0x0BABE4, "Armsman00", C::OneHanded, 1.2f },
    { 0x079343, "Armsman20", C::OneHanded, 1.4f },
    { 0x079342, "Armsman40", C::OneHanded, 1.6f },
    { 0x079344, "Armsman60", C::OneHanded, 1.8f },
    { 0x079345, "Armsman80", C::OneHanded, 2.f },
    { 0x0BABE8, "Barbarian00", C::TwoHanded, 1.2f },
    { 0x079346, "Barbarian20", C::TwoHanded, 1.4f },
    { 0x079347, "Barbarian40", C::TwoHanded, 1.6f },
    { 0x079348, "Barbarian60", C::TwoHanded, 1.8f },
    { 0x079349, "Barbarian80", C::TwoHanded, 2.f },
    { 0x0BABED, "Overdraw00", C::Archery, 1.2f },
    { 0x07934A, "Overdraw20", C::Archery, 1.4f },
    { 0x07934B, "Overdraw40", C::Archery, 1.6f },
    { 0x07934D, "Overdraw60", C::Archery, 1.8f },
    { 0x079354, "Overdraw80", C::Archery, 2.f },
    { 0x0BCD2A, "Juggernaut00", C::HeavyArmor, 1.2f },
    { 0x07935E, "Juggernaut20", C::HeavyArmor, 1.4f },
    { 0x079361, "Juggernaut40", C::HeavyArmor, 1.6f },
    { 0x079362, "Juggernaut60", C::HeavyArmor, 1.8f },
    { 0x079374, "Juggernaut80", C::HeavyArmor, 2.f },
    { 0x0BE123, "AgileDefender00", C::LightArmor, 1.2f },
    { 0x079376, "AgileDefender20", C::LightArmor, 1.4f },
    { 0x079389, "AgileDefender40", C::LightArmor, 1.6f },
    { 0x079391, "AgileDefender60", C::LightArmor, 1.8f },
    { 0x079392, "AgileDefender80", C::LightArmor, 2.f },
    { 0x0581E7, "AugmentedFlames", C::Fire, 1.25f },
    { 0x10FCF8, "AugmentedFlames60", C::Fire, 1.5f },
    { 0x0581EA, "AugmentedFrost", C::Frost, 1.25f },
    { 0x10FCF9, "AugmentedFrost60", C::Frost, 1.5f },
    { 0x058200, "AugmentedShock", C::Shock, 1.25f },
    { 0x10FCFA, "AugmentedShock60", C::Shock, 1.5f },
  };
  return kTable;
}

const char* SrpPerkCombat::CategoryName(Category category)
{
  switch (category) {
    case Category::OneHanded:
      return "oneHandedDamage";
    case Category::TwoHanded:
      return "twoHandedDamage";
    case Category::Archery:
      return "archeryDamage";
    case Category::HeavyArmor:
      return "heavyArmorRating";
    case Category::LightArmor:
      return "lightArmorRating";
    case Category::Fire:
      return "fireDamage";
    case Category::Frost:
      return "frostDamage";
    case Category::Shock:
      return "shockDamage";
    default:
      return "?";
  }
}

std::shared_ptr<SrpPerkCombat> SrpPerkCombat::Parse(
  const nlohmann::json& config, const WorldState& world)
{
  if (!config.is_boolean())
    throw std::runtime_error("SRP_PERK_COMBAT_INVALID");
  if (!config.get<bool>())
    return nullptr;
  auto out = std::make_shared<SrpPerkCombat>();
  for (const auto& rank : Table()) {
    uint32_t id = 0;
    try {
      id = FormDesc(rank.skyrimFormId, "Skyrim.esm").ToFormId(world.espmFiles);
    } catch (...) {
      ++out->skippedPerks;
      continue;
    }
    if (world.HasEspm()) {
      const auto lookup =
        world.GetEspm().GetBrowser().LookupById(id);
      if (!lookup.rec || lookup.rec->GetType().ToString() != "PERK") {
        ++out->skippedPerks;
        continue;
      }
    }
    out->perks.emplace(id, std::make_pair(rank.category, rank.multiplier));
  }
  return out;
}

SrpPerkCombat::Factors SrpPerkCombat::Read(const MpActor& actor) const
{
  Factors out;
  auto* world = actor.GetParent();
  if (!world || !world->HasEspm())
    return out;
  std::optional<std::set<uint32_t>> owned;
  try {
    owned = SrpActorModifiers::ReadPerkLedger(actor, world);
  } catch (...) {
    return out;
  }
  if (!owned)
    return out;
  for (const auto id : *owned) {
    const auto found = perks.find(id);
    if (found == perks.end())
      continue;
    auto& value = out.value[size_t(found->second.first)];
    value = std::max(value, found->second.second);
  }
  return out;
}

float SrpPerkCombat::Weapon(const Factors& factors, uint32_t source,
                            WorldState* world)
{
  if (!world || source == 0 || source == 0x1f4)
    return 1.f;
  const auto lookup = world->GetEspm().GetBrowser().LookupById(source);
  if (!lookup.rec || lookup.rec->GetType() != espm::WEAP::kType)
    return 1.f;
  const auto weapon = espm::GetData<espm::WEAP>(source, world);
  if (!weapon.weapDNAM)
    return 1.f;
  using A = espm::WEAP::AnimType;
  switch (weapon.weapDNAM->animType) {
    case A::OneHandSword:
    case A::OneHandDagger:
    case A::OneHandAxe:
    case A::OneHandMace:
      return factors[Category::OneHanded];
    case A::TwoHandSword:
    case A::TwoHandAxe:
      return factors[Category::TwoHanded];
    case A::Bow:
    case A::Crossbow:
      return factors[Category::Archery];
    default:
      return 1.f;
  }
}

float SrpPerkCombat::Armor(const Factors& factors,
                           const espm::ARMO::Data& armor)
{
  switch (armor.armorType) {
    case 0:
      return factors[Category::LightArmor];
    case 1:
      return factors[Category::HeavyArmor];
    default:
      return 1.f;
  }
}

float SrpPerkCombat::Spell(const Factors& factors,
                           const espm::MGEF::DATA& effect)
{
  switch (effect.resistValue) {
    case espm::ActorValue::FireResist:
      return factors[Category::Fire];
    case espm::ActorValue::FrostResist:
      return factors[Category::Frost];
    case espm::ActorValue::ElectricResist:
      return factors[Category::Shock];
    default:
      return 1.f;
  }
}

nlohmann::json SrpPerkCombat::Inspect() const
{
  return { { "enabled", true },
           { "perks", perks.size() },
           { "skippedPerks", skippedPerks } };
}

void WorldState::ConfigureSrpPerkCombat(const nlohmann::json& config)
{
  srpPerkCombat = SrpPerkCombat::Parse(config, *this);
  if (srpPerkCombat) {
    spdlog::info("{}: {}", SrpPerkCombat::kSettingsKey,
                 srpPerkCombat->Inspect().dump());
    if (srpPerkCombat->skippedPerks)
      spdlog::warn("{}: {} perks ignorados (Skyrim.esm sem o PERK)",
                   SrpPerkCombat::kSettingsKey, srpPerkCombat->skippedPerks);
  } else {
    spdlog::info("{}: desligado", SrpPerkCombat::kSettingsKey);
  }
}
