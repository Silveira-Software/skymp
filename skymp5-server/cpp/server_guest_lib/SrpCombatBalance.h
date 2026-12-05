#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class MpActor;
class WorldState;

// SRP E2 (04/12/2026): combat balance, server-settings key srpCombatBalanceV1.
// Absent key (or "enabled": false) = every rule below is off and the previous
// formulas run byte-for-byte as before. Rules (DIAG-COMBATE 6.1 + section 8):
//  - armor: reduction = A / (A + k), capped (k 150, cap 75%);
//  - level: damage x (1 + perLevel x (attacker level - target level)),
//    clamped to [min, max]; unknown level on either side = x1;
//  - player: health + healthPerLevel x (level - 1); weapon and spell damage
//    x (1 + weaponPerLevel x (level - 1)). Player level = the enabled SRP
//    progression projection (private.srpActorStatsV1); none = no bonus;
//  - power attack: x player / x creature; originals honour power and sneak;
//  - spells: perk-gated (CTDA) effects are not summed; concentration spells
//    deal magnitude per second of the pulse between two hits;
//  - server creatures (0xff, allowed srpSpawnSource): level, health and
//    per-hit damage from the porte table. Other non-player actors whose base
//    is in the table use its level for the level factor only.
struct SrpCombatBalance
{
  static constexpr const char* kSettingsKey = "srpCombatBalanceV1";

  struct Creature
  {
    uint16_t level = 1;
    float health = 1.f;
    float damage = 0.f;
  };

  float armorK = 150.f;
  float armorCap = .75f;
  float levelPerLevel = .03f;
  float levelMin = .5f;
  float levelMax = 2.f;
  bool levelFactorPvp = true;
  float healthPerLevel = 8.f;
  float weaponPerLevel = .05f;
  bool weaponPerLevelPvp = true;
  float playerPowerAttack = 2.f;
  float creaturePowerAttack = 1.5f;
  bool originalPowerSneak = true;
  bool originalHealthFromTable = false;
  bool spellSkipConditionalEffects = true;
  bool spellConcentrationPulse = true;
  float concentrationMaxPulseSeconds = 1.f;
  float concentrationFirstPulseSeconds = .5f;
  std::vector<std::string> creatureSources;
  std::unordered_map<uint32_t, Creature> creatures;
  size_t skippedBases = 0;

  // Throws SRP_COMBAT_BALANCE_* on a malformed document. A base that does not
  // resolve to an NPC_ of the loaded plugins is skipped and counted.
  static std::shared_ptr<SrpCombatBalance> Parse(const nlohmann::json& config,
                                                 const WorldState& world);
  static const SrpCombatBalance* Get(const MpActor& actor);

  static bool IsPlayer(const MpActor& actor);
  std::optional<uint32_t> PlayerLevel(const MpActor& actor) const;
  const Creature* TableEntry(const MpActor& actor) const;
  const Creature* ServerCreature(const MpActor& actor) const;
  std::optional<uint32_t> CombatLevel(const MpActor& actor) const;

  float ArmorPenalty(float armorRating) const;
  float LevelFactor(const MpActor& aggressor, const MpActor& target) const;
  float AttackerScale(const MpActor& aggressor, const MpActor& target) const;
  float PowerAttackMultiplier(const MpActor& aggressor) const;
  float PlayerHealthBonus(const MpActor& actor) const;

  using Clock = std::chrono::steady_clock;
  // Seconds of concentration this hit stands for. Consecutive hits of the same
  // caster/target/spell count the real time between them (at most the max
  // pulse), so the per-second magnitude is paid once per second however often
  // the client reports a hit. A first hit, or one after a long gap, counts the
  // first pulse.
  float ConcentrationPulse(uint32_t caster, uint32_t target, uint32_t spell,
                           Clock::time_point now) const;

  nlohmann::json Inspect() const;

private:
  struct PulseKey
  {
    uint32_t caster, target, spell;
    bool operator==(const PulseKey& o) const
    {
      return caster == o.caster && target == o.target && spell == o.spell;
    }
  };
  struct PulseKeyHash
  {
    size_t operator()(const PulseKey& k) const
    {
      return (size_t(k.caster) * 1000003u) ^ (size_t(k.target) * 9176u) ^
        size_t(k.spell);
    }
  };
  mutable std::unordered_map<PulseKey, Clock::time_point, PulseKeyHash>
    lastPulse;
};
