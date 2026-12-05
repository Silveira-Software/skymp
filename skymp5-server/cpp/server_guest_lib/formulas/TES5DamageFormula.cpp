#include "TES5DamageFormula.h"

#include "HitData.h"
#include "MpActor.h"
#include "SrpActorStats.h"
#include "SrpActorModifiers.h"
#include "SrpCombatBalance.h"
#include "SrpPerkCombat.h"
#include "SpellCastData.h"
#include "WorldState.h"
#include "libespm/espm.h"

namespace internal {

bool IsUnarmedAttack(const uint32_t sourceFormId)
{
  return sourceFormId == 0x1f4;
}

class TES5DamageFormulaImpl
{
  using Effects = std::vector<espm::Effects::Effect>;

public:
  TES5DamageFormulaImpl(const MpActor& aggressor_, const MpActor& target_,
                        const HitData& hitData_);

  [[nodiscard]] float CalculateDamage() const;

private:
  const MpActor& aggressor;
  const MpActor& target;
  const HitData& hitData;
  WorldState* espmProvider;

private:
  [[nodiscard]] float GetBaseWeaponDamage() const;
  [[nodiscard]] float CalcWeaponRating() const;
  [[nodiscard]] float CalcArmorRatingComponent(
    const Inventory::Entry& opponentEquipmentEntry,
    const SrpPerkCombat::Factors* perks) const;
  [[nodiscard]] float CalcOpponentArmorRating() const;
  [[nodiscard]] float CalcMagicEffects(const Effects& effects) const;
  [[nodiscard]] float DetermineDamageFromSource(uint32_t source) const;
  [[nodiscard]] float CalcUnarmedDamage() const;
  [[nodiscard]] float CalcArmorDamagePenalty() const;
};

TES5DamageFormulaImpl::TES5DamageFormulaImpl(const MpActor& aggressor_,
                                             const MpActor& target_,
                                             const HitData& hitData_)
  : aggressor(aggressor_)
  , target(target_)
  , hitData(hitData_)
  , espmProvider(aggressor.GetParent())
{
}

float TES5DamageFormulaImpl::GetBaseWeaponDamage() const
{
  const auto weapData =
    espm::GetData<espm::WEAP>(hitData.source, espmProvider);
  if (!weapData.weapData) {
    throw std::runtime_error(
      fmt::format("no weapData for {:#x}", hitData.source));
  }
  return weapData.weapData->damage;
}

float TES5DamageFormulaImpl::CalcWeaponRating() const
{
  // TODO(#457): take other components into account
  return GetBaseWeaponDamage();
}

float TES5DamageFormulaImpl::CalcMagicEffects(const Effects& effects) const
{
  float armorRating = 0.f;
  for (const auto& effect : effects) {
    const auto actorValueType =
      espm::GetData<espm::MGEF>(effect.effectId, espmProvider).data.primaryAV;
    if (actorValueType == espm::ActorValue::DamageResist) {
      armorRating += effect.magnitude;
    }
  }
  return armorRating;
}

float TES5DamageFormulaImpl::CalcArmorRatingComponent(
  const Inventory::Entry& opponentEquipmentEntry,
  const SrpPerkCombat::Factors* perks) const
{
  if (opponentEquipmentEntry.GetWorn() != Inventory::Worn::None &&
      espm::GetRecordType(opponentEquipmentEntry.baseId, espmProvider) ==
        espm::ARMO::kType) {
    const auto armorData =
      espm::GetData<espm::ARMO>(opponentEquipmentEntry.baseId, espmProvider);
    // TODO(#458): take other components into account
    auto ac = static_cast<float>(armorData.baseRatingX100) / 100;
    // SRP perks Fase 2: Juggernaut / Agile Defender scale the base rating of
    // the piece (heavy / light; clothing x1). Enchantments are not scaled.
    if (perks)
      ac *= SrpPerkCombat::Armor(*perks, armorData);
    if (armorData.enchantmentFormId && !SrpActorModifiers::Managed(target)) {
      // TODO(#632) refactor this effect with actor effect system
      const auto enchantmentData =
        espm::GetData<espm::ENCH>(armorData.enchantmentFormId, espmProvider);
      ac += CalcMagicEffects(enchantmentData.effects);
    }

    return ac;
  }
  return 0;
}

float TES5DamageFormulaImpl::CalcOpponentArmorRating() const
{
  float combinedArmorRating = 0;
  const SrpPerkCombat* perkCombat =
    espmProvider ? espmProvider->GetSrpPerkCombat() : nullptr;
  const SrpPerkCombat::Factors perks =
    perkCombat ? perkCombat->Read(target) : SrpPerkCombat::Factors{};
  auto eq = target.GetEquipment();
  for (auto& entry : eq.inv.entries) {
    combinedArmorRating +=
      CalcArmorRatingComponent(entry, perkCombat ? &perks : nullptr);
  }
  return std::max(0.f,combinedArmorRating + SrpActorStats::Read(target).ArmorBonus()+SrpActorModifiers::Read(target).Sum(espm::ActorValue::DamageResist));
}

float TES5DamageFormulaImpl::CalcUnarmedDamage() const
{
  const uint32_t raceId = aggressor.GetRaceId();
  return espm::GetData<espm::RACE>(raceId, espmProvider).unarmedDamage;
}

float TES5DamageFormulaImpl::DetermineDamageFromSource(uint32_t source) const
{
  return IsUnarmedAttack(source) ? CalcUnarmedDamage() : CalcWeaponRating();
}

float TES5DamageFormulaImpl::CalcArmorDamagePenalty() const
{
  // TODO(#457): weapon rating is probably not only component of incomingDamage
  // Replace this with another issue reference upon investigation
  const float maxArmorRating =
    espm::GetData<espm::GMST>(espm::GMST::kFMaxArmorRating, espmProvider)
      .value;
  const float armorScalingFactor =
    espm::GetData<espm::GMST>(espm::GMST::kFArmorScalingFactor, espmProvider)
      .value;
  return 0.01f *
    (100.f -
     std::min<float>(CalcOpponentArmorRating() * armorScalingFactor,
                     maxArmorRating));
}

float TES5DamageFormulaImpl::CalculateDamage() const
{
  // SRP E2: with srpCombatBalanceV1 a server creature hits for its porte-table
  // damage and armor reduces by A / (A + k) (capped). Without it: unchanged.
  const SrpCombatBalance* balance =
    espmProvider ? espmProvider->GetSrpCombatBalance() : nullptr;
  const SrpCombatBalance::Creature* creature =
    balance ? balance->ServerCreature(aggressor) : nullptr;
  const float incomingDamage =
    creature ? creature->damage : DetermineDamageFromSource(hitData.source);

  // TODO(#461): add difficulty multiplier
  // TODO(#463): add sneak modifier
  float damage = incomingDamage *
    (balance ? balance->ArmorPenalty(CalcOpponentArmorRating())
             : CalcArmorDamagePenalty());

  if (hitData.isPowerAttack) {
    damage *= balance ? balance->PowerAttackMultiplier(aggressor) : 2.f;
  }

  if (hitData.isHitBlocked) {
    // TODO(#460): implement correct block formula
    damage *= 0.1f;
  }

  if (hitData.isSneakAttack) {
    // TODO(GM-613): get from GameSettings
    damage *= 1.3f;
  }

  return damage;
}

class TES5SpellDamageFormulaImpl
{
  using Effects = std::vector<espm::Effects::Effect>;

public:
  TES5SpellDamageFormulaImpl(const MpActor& aggressor_, const MpActor& target_,
                             const SpellCastData& spellCastData_);

  [[nodiscard]] float CalculateDamage() const;

private:
  const MpActor& aggressor;
  const MpActor& target;
  const SpellCastData& spellCastData;
  WorldState* espmProvider;

private:
  [[nodiscard]] float GetBaseSpellDamage() const;
};

TES5SpellDamageFormulaImpl::TES5SpellDamageFormulaImpl(
  const MpActor& aggressor_, const MpActor& target_,
  const SpellCastData& spellCastData_)
  : aggressor(aggressor_)
  , target(target_)
  , spellCastData(spellCastData_)
  , espmProvider(aggressor.GetParent())
{
}

float TES5SpellDamageFormulaImpl::GetBaseSpellDamage() const
{
  const auto spellData =
    espm::GetData<espm::SPEL>(spellCastData.spell, espmProvider);

  float damage = 0.f;
  // SRP E2: perk-gated effects (CTDA on the spell entry or on the MGEF, e.g.
  // Disintegrate 200 on Sparks) are not summed: the server does not evaluate their conditions.
  const SrpCombatBalance* balance =
    espmProvider ? espmProvider->GetSrpCombatBalance() : nullptr;
  const bool skipConditional =
    balance && balance->spellSkipConditionalEffects;
  // SRP perks Fase 2: Augmented Flames / Frost / Shock of the caster scale the
  // magnitude by the MGEF resist value. Off = magnitude summed as before.
  const SrpPerkCombat* perkCombat =
    espmProvider ? espmProvider->GetSrpPerkCombat() : nullptr;
  const SrpPerkCombat::Factors perks =
    perkCombat ? perkCombat->Read(aggressor) : SrpPerkCombat::Factors{};

  for (const auto& effect : spellData.effects) {

    if (!effect.effectItem || effect.effectFormId == 0) {
      continue;
    }
    auto magicEffect =
      espm::GetData<espm::MGEF>(effect.effectFormId, espmProvider);

    if (skipConditional && (effect.hasConditions || magicEffect.hasConditions)) {
      continue;
    }

    const bool needAddDamage =
      magicEffect.data.IsFlagSet(espm::MGEF::Flags::Hostile) ||
      magicEffect.data.IsFlagSet(espm::MGEF::Flags::Detrimental);

    if (needAddDamage &&
        magicEffect.data.primaryAV == espm::ActorValue::Health) {

      damage += perkCombat
        ? effect.effectItem->magnitude *
          SrpPerkCombat::Spell(perks, magicEffect.data)
        : effect.effectItem->magnitude;
    }
  }
  return damage;
}

float TES5SpellDamageFormulaImpl::CalculateDamage() const
{
  return GetBaseSpellDamage();
}

}

float TES5DamageFormula::CalculateDamage(const MpActor& aggressor,
                                         const MpActor& target,
                                         const HitData& hitData) const
{
  return internal::TES5DamageFormulaImpl(aggressor, target, hitData)
    .CalculateDamage();
}

float TES5DamageFormula::CalculateDamage(
  const MpActor& aggressor, const MpActor& target,
  const SpellCastData& spellCastData) const
{
  return internal::TES5SpellDamageFormulaImpl(aggressor, target, spellCastData)
    .CalculateDamage();
}
