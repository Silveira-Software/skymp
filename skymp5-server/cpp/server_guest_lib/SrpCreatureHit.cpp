#include "SrpCreatureHit.h"
#include "HitData.h"
#include "MpActor.h"
#include "PartOne.h"
#include "SrpCombatBalance.h"
#include "WorldState.h"
#include "libespm/espm.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace {
constexpr uint32_t kUnarmed = 0x1f4;

MpActor* FindHitActor(PartOne& partOne, uint32_t formId)
{
  const auto& form = partOne.worldState.LookupFormByIdNoLoad(formId);
  return form ? form->AsActor() : nullptr;
}

SrpCreatureHitResult Skip(const char* why)
{
  SrpCreatureHitResult r;
  r.mode = std::string("skip:") + why;
  return r;
}
}

SrpCreatureHitResult SrpCreatureHit(PartOne& partOne, uint32_t aggressorId,
                                    uint32_t targetId, bool powerAttack,
                                    float fallbackFraction)
{
  if (!std::isfinite(fallbackFraction) || fallbackFraction < 0.f ||
      fallbackFraction > 1.f)
    throw std::runtime_error("srpCreatureHit: fraction must be 0..1");
  auto* aggressor = FindHitActor(partOne, aggressorId);
  auto* target = FindHitActor(partOne, targetId);
  if (!aggressor)
    return Skip("no_aggressor");
  if (!target)
    return Skip("no_target");
  if (aggressor == target)
    return Skip("self");
  if (aggressor->IsDead())
    return Skip("aggressor_dead");
  if (target->IsDead())
    return Skip("target_dead");

  SrpCreatureHitResult r;
  auto values = target->GetChangeForm().actorValues;
  r.before = std::clamp(values.healthPercentage, 0.f, 1.f);
  r.maxHealth = target->GetMaximumValues().health;
  if (!std::isfinite(r.maxHealth) || r.maxHealth <= 0.f)
    return Skip("no_max_health");

  const SrpCombatBalance* balance = partOne.worldState.GetSrpCombatBalance();
  const SrpCombatBalance::Creature* entry =
    balance ? balance->TableEntry(*aggressor) : nullptr;
  if (entry) {
    // Mesma conta do golpe que passa pelo servidor (PartOne::CalculateDamage):
    // dano base x armadura do alvo (A/(A+k), inclui Vigor/Constituicao) x
    // forte x fator de nivel. O bicho da tabela morde com o dano da tabela,
    // mesmo quando nao e "do servidor" (original do esm, varredura).
    HitData hit;
    hit.aggressor = aggressorId;
    hit.target = targetId;
    hit.source = kUnarmed;
    hit.isPowerAttack = powerAttack;
    float damage = partOne.CalculateDamage(*aggressor, *target, hit);
    if (!balance->ServerCreature(*aggressor)) {
      // a formula usou o desarmado da raca; troca pelo dano da tabela
      // (a conta e linear no dano base)
      const float unarmed = espm::GetData<espm::RACE>(
                              aggressor->GetRaceId(), &partOne.worldState)
                              .unarmedDamage;
      damage = unarmed > 0.f ? damage * (entry->damage / unarmed)
                             : entry->damage * balance->ArmorPenalty(0.f) *
          balance->LevelFactor(*aggressor, *target);
    }
    r.mode = "rule";
    r.damage = std::max(0.f, std::isfinite(damage) ? damage : 0.f);
  } else {
    // Sem a regra (ou agressor sem nivel na tabela): igual ao gamemode antigo.
    r.mode = "fraction";
    r.damage = fallbackFraction * r.maxHealth;
  }

  r.after = std::max(0.f, r.before - r.damage / r.maxHealth);
  values.healthPercentage = r.after;
  target->NetSetPercentages(values, aggressor,
                            std::vector<espm::ActorValue>{
                              espm::ActorValue::Health });
  r.applied = true;
  return r;
}
