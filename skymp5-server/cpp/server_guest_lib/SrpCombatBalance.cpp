#include "SrpCombatBalance.h"

#include "FormDesc.h"
#include "MpActor.h"
#include "SrpActorStats.h"
#include "WorldState.h"
#include <algorithm>
#include <cmath>
#include <spdlog/spdlog.h>
#include <stdexcept>

namespace {
using Json = nlohmann::json;

[[noreturn]] void Fail(const std::string& what)
{
  throw std::runtime_error("SRP_COMBAT_BALANCE_" + what);
}

const Json& JsonObject(const Json& parent, const char* key)
{
  if (!parent.contains(key) || !parent.at(key).is_object())
    Fail(std::string("INVALID_") + key);
  return parent.at(key);
}

float JsonNumber(const Json& parent, const char* key, float minimum,
             float maximum)
{
  if (!parent.contains(key) || !parent.at(key).is_number())
    Fail(std::string("INVALID_") + key);
  const float value = parent.at(key).get<float>();
  if (!std::isfinite(value) || value < minimum || value > maximum)
    Fail(std::string("INVALID_") + key);
  return value;
}

bool JsonBool(const Json& parent, const char* key)
{
  if (!parent.contains(key) || !parent.at(key).is_boolean())
    Fail(std::string("INVALID_") + key);
  return parent.at(key).get<bool>();
}

void OnlyKeys(const Json& object, std::initializer_list<const char*> keys,
              const char* where)
{
  for (const auto& [key, _] : object.items()) {
    if (std::none_of(keys.begin(), keys.end(),
                     [&](const char* k) { return key == k; }))
      Fail(std::string("UNKNOWN_KEY_") + where + "_" + key);
  }
}
}

std::shared_ptr<SrpCombatBalance> SrpCombatBalance::Parse(
  const Json& config, const WorldState& world)
{
  if (!config.is_object() || !config.contains("schemaVersion") ||
      config.at("schemaVersion") != 1)
    Fail("INVALID_SCHEMA");
  OnlyKeys(config,
           { "schemaVersion", "enabled", "armor", "levelFactor", "player",
             "powerAttack", "originals", "spell", "creatureSources",
             "creatures" },
           "root");
  if (!JsonBool(config, "enabled"))
    return nullptr;

  auto out = std::make_shared<SrpCombatBalance>();

  const auto& armor = JsonObject(config, "armor");
  OnlyKeys(armor, { "k", "cap" }, "armor");
  out->armorK = JsonNumber(armor, "k", 1, 10000);
  out->armorCap = JsonNumber(armor, "cap", 0, .95f);

  const auto& level = JsonObject(config, "levelFactor");
  OnlyKeys(level, { "perLevel", "min", "max", "pvp" }, "levelFactor");
  out->levelPerLevel = JsonNumber(level, "perLevel", 0, .5f);
  out->levelMin = JsonNumber(level, "min", .01f, 1);
  out->levelMax = JsonNumber(level, "max", 1, 10);
  out->levelFactorPvp = JsonBool(level, "pvp");

  const auto& player = JsonObject(config, "player");
  OnlyKeys(player, { "healthPerLevel", "weaponPerLevel", "weaponPerLevelPvp" },
           "player");
  out->healthPerLevel = JsonNumber(player, "healthPerLevel", 0, 100);
  out->weaponPerLevel = JsonNumber(player, "weaponPerLevel", 0, 1);
  out->weaponPerLevelPvp = JsonBool(player, "weaponPerLevelPvp");

  const auto& power = JsonObject(config, "powerAttack");
  OnlyKeys(power, { "player", "creature" }, "powerAttack");
  out->playerPowerAttack = JsonNumber(power, "player", 1, 10);
  out->creaturePowerAttack = JsonNumber(power, "creature", 1, 10);

  const auto& originals = JsonObject(config, "originals");
  OnlyKeys(originals, { "powerSneak", "healthFromTable" }, "originals");
  out->originalPowerSneak = JsonBool(originals, "powerSneak");
  out->originalHealthFromTable = JsonBool(originals, "healthFromTable");

  const auto& spell = JsonObject(config, "spell");
  OnlyKeys(spell,
           { "skipConditionalEffects", "concentrationPulse", "maxPulseSeconds",
             "firstPulseSeconds" },
           "spell");
  out->spellSkipConditionalEffects = JsonBool(spell, "skipConditionalEffects");
  out->spellConcentrationPulse = JsonBool(spell, "concentrationPulse");
  out->concentrationMaxPulseSeconds =
    JsonNumber(spell, "maxPulseSeconds", .05f, 5);
  out->concentrationFirstPulseSeconds =
    JsonNumber(spell, "firstPulseSeconds", .01f, 5);

  if (!config.contains("creatureSources") ||
      !config.at("creatureSources").is_array() ||
      config.at("creatureSources").size() > 16)
    Fail("INVALID_creatureSources");
  for (const auto& source : config.at("creatureSources")) {
    if (!source.is_string() || source.get<std::string>().empty())
      Fail("INVALID_creatureSources");
    out->creatureSources.push_back(source.get<std::string>());
  }

  if (!config.contains("creatures") || !config.at("creatures").is_array() ||
      config.at("creatures").size() > 20000)
    Fail("INVALID_creatures");
  for (const auto& row : config.at("creatures")) {
    if (!row.is_object())
      Fail("INVALID_creatures");
    OnlyKeys(row, { "base", "level", "health", "damage" }, "creature");
    if (!row.contains("base") || !row.at("base").is_string() ||
        !row.contains("level") || !row.at("level").is_number_integer() ||
        row.at("level").get<int64_t>() < 1 ||
        row.at("level").get<int64_t>() > 200)
      Fail("INVALID_creature");
    Creature creature;
    creature.level = uint16_t(row.at("level").get<int64_t>());
    creature.health = JsonNumber(row, "health", 1, 100000);
    creature.damage = JsonNumber(row, "damage", 0, 10000);

    const auto desc = row.at("base").get<std::string>();
    uint32_t base = 0;
    try {
      base = FormDesc::FromString(desc).ToFormId(world.espmFiles);
    } catch (...) {
      base = 0;
    }
    const auto lookup =
      base > 7 && world.HasEspm() ? world.GetEspm().GetBrowser().LookupById(base)
                                  : espm::LookupResult{};
    if (!lookup.rec || lookup.rec->GetType() != "NPC_") {
      ++out->skippedBases;
      continue;
    }
    if (!out->creatures.emplace(base, creature).second)
      Fail("DUPLICATE_BASE");
  }
  return out;
}

const SrpCombatBalance* SrpCombatBalance::Get(const MpActor& actor)
{
  const auto* world = actor.GetParent();
  return world ? world->GetSrpCombatBalance() : nullptr;
}

bool SrpCombatBalance::IsPlayer(const MpActor& actor)
{
  return actor.IsCreatedAsPlayer();
}

std::optional<uint32_t> SrpCombatBalance::PlayerLevel(
  const MpActor& actor) const
{
  if (!IsPlayer(actor))
    return std::nullopt;
  const auto stats = SrpActorStats::Read(actor);
  if (!stats.enabled || stats.characterId.empty() || stats.level < 1)
    return std::nullopt;
  return std::min<uint32_t>(stats.level, 200);
}

const SrpCombatBalance::Creature* SrpCombatBalance::TableEntry(
  const MpActor& actor) const
{
  if (IsPlayer(actor))
    return nullptr;
  const auto entry = creatures.find(actor.GetBaseId());
  if (entry != creatures.end())
    return &entry->second;
  // Leveled spawns: the template chain names the NPC_ the stats come from.
  if (const auto* world = actor.GetParent()) {
    for (const auto& desc : actor.GetTemplateChain()) {
      uint32_t id = 0;
      try {
        id = desc.ToFormId(world->espmFiles);
      } catch (...) {
        continue;
      }
      const auto found = creatures.find(id);
      if (found != creatures.end())
        return &found->second;
    }
  }
  return nullptr;
}

const SrpCombatBalance::Creature* SrpCombatBalance::ServerCreature(
  const MpActor& actor) const
{
  if (actor.GetFormId() < 0xff000000 || IsPlayer(actor) ||
      actor.GetProfileId() >= 0)
    return nullptr;
  const auto& fields = actor.GetDynamicFields().GetAsJson();
  if (fields.contains("srpMountOwner") ||
      fields.contains("srpActiveCharacterId") ||
      fields.contains("private.srpOriginalReferenceV1"))
    return nullptr;
  const auto source = fields.find("srpSpawnSource");
  if (source == fields.end() || !source->is_string())
    return nullptr;
  const auto value = source->get<std::string>();
  if (std::find(creatureSources.begin(), creatureSources.end(), value) ==
      creatureSources.end())
    return nullptr;
  return TableEntry(actor);
}

std::optional<uint32_t> SrpCombatBalance::CombatLevel(
  const MpActor& actor) const
{
  if (IsPlayer(actor))
    return PlayerLevel(actor);
  if (const auto* entry = TableEntry(actor))
    return entry->level;
  return std::nullopt;
}

float SrpCombatBalance::ArmorPenalty(float armorRating) const
{
  const float a = std::max(0.f, armorRating);
  return 1.f - std::min(armorCap, a / (a + armorK));
}

float SrpCombatBalance::LevelFactor(const MpActor& aggressor,
                                    const MpActor& target) const
{
  if (!levelFactorPvp && IsPlayer(aggressor) && IsPlayer(target))
    return 1.f;
  const auto a = CombatLevel(aggressor), t = CombatLevel(target);
  if (!a || !t)
    return 1.f;
  const float diff = float(int64_t(*a) - int64_t(*t));
  return std::clamp(1.f + levelPerLevel * diff, levelMin, levelMax);
}

float SrpCombatBalance::AttackerScale(const MpActor& aggressor,
                                      const MpActor& target) const
{
  if (!IsPlayer(aggressor) || (!weaponPerLevelPvp && IsPlayer(target)))
    return 1.f;
  const auto level = PlayerLevel(aggressor);
  return level ? 1.f + weaponPerLevel * float(*level - 1) : 1.f;
}

float SrpCombatBalance::PowerAttackMultiplier(const MpActor& aggressor) const
{
  return IsPlayer(aggressor) ? playerPowerAttack : creaturePowerAttack;
}

float SrpCombatBalance::PlayerHealthBonus(const MpActor& actor) const
{
  const auto level = PlayerLevel(actor);
  return level ? healthPerLevel * float(*level - 1) : 0.f;
}

float SrpCombatBalance::ConcentrationPulse(uint32_t caster, uint32_t target,
                                           uint32_t spell,
                                           Clock::time_point now) const
{
  if (lastPulse.size() > 4096) {
    for (auto it = lastPulse.begin(); it != lastPulse.end();) {
      it = now - it->second > std::chrono::seconds(30) ? lastPulse.erase(it)
                                                        : std::next(it);
    }
  }
  const PulseKey key{ caster, target, spell };
  const auto previous = lastPulse.find(key);
  float pulse = concentrationFirstPulseSeconds;
  if (previous != lastPulse.end() && now >= previous->second) {
    const float dt =
      std::chrono::duration<float>(now - previous->second).count();
    if (dt <= 2.f * concentrationMaxPulseSeconds)
      pulse = std::min(dt, concentrationMaxPulseSeconds);
  }
  lastPulse[key] = now;
  return pulse;
}

nlohmann::json SrpCombatBalance::Inspect() const
{
  return { { "enabled", true },
           { "armorK", armorK },
           { "armorCap", armorCap },
           { "levelPerLevel", levelPerLevel },
           { "levelFactorPvp", levelFactorPvp },
           { "healthPerLevel", healthPerLevel },
           { "weaponPerLevel", weaponPerLevel },
           { "creatures", creatures.size() },
           { "skippedBases", skippedBases } };
}

void WorldState::ConfigureSrpCombatBalance(const nlohmann::json& config)
{
  srpCombatBalance = SrpCombatBalance::Parse(config, *this);
  if (srpCombatBalance) {
    spdlog::info("{}: {}", SrpCombatBalance::kSettingsKey,
                 srpCombatBalance->Inspect().dump());
    if (srpCombatBalance->skippedBases)
      spdlog::warn("{}: {} bases ignoradas (nao sao NPC_ carregado)",
                   SrpCombatBalance::kSettingsKey,
                   srpCombatBalance->skippedBases);
  } else {
    spdlog::info("{}: desligado", SrpCombatBalance::kSettingsKey);
  }
}
