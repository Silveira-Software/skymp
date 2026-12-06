#include "ScampServer.h"
#include "SrpActorModifiers.h"
#include "SrpOriginalReference.h"
#include "SrpOriginalLifecycle.h"
#include "SrpOriginalEncounter.h"
#include "SrpCollisionLoader.h"
#include "SrpOriginalImpact.h"
#include "SrpServerAi.h"
#include "SrpCreatureHit.h"

#include "AtomicActorSpawnV16.h"
#include "Bot.h"
#include "ConditionsEvaluator.h"
#include "FormCallbacks.h"
#include "FormDesc.h"
#include "GamemodeApi.h"
#include "MpChangeForms.h"
#include "NapiHelper.h"
#include "NetworkingCombined.h"
#include "PacketHistoryWrapper.h"
#include "PapyrusUtils.h"
#include "ScampServerListener.h"
#include "condition_functions/ConditionFunctionFactory.h"
#include "formulas/DamageMultConditionalFormula.h"
#include "formulas/DamageMultFormula.h"
#include "formulas/SweetPieDamageFormula.h"
#include "formulas/SweetPieSpellDamageFormula.h"
#include "formulas/TES5DamageFormula.h"
#include "gamemode_events/DeathEvent.h"
#include "libespm/IterateFields.h"
#include "papyrus-vm/Utils.h"
#include "property_bindings/PropertyBindingFactory.h"
#include "script_storages/ScriptStorageFactory.h"
#include <algorithm>
#include <antigo/Context.h>
#include <antigo/ExecutionData.h>
#include <antigo/ResolvedContext.h>
#include <cassert>
#include <cctype>
#include <database_drivers/DatabaseFactory.h>
#include <memory>
#include <napi.h>
#include <prometheus/core.h>
#include <save_storages/SaveStorageFactory.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <sstream>

enum class CallType
{
  Method,
  Global
};

namespace {

constexpr size_t kMockServerIdx = 1;

std::shared_ptr<spdlog::logger>& GetLogger()
{
  static auto g_logger = spdlog::stdout_color_mt("console");
  return g_logger;
}

std::string GetPropertyAlphabet()
{
  std::string alphabet;
  for (char c = 'a'; c <= 'z'; c++) {
    alphabet += c;
  }
  for (char c = 'A'; c <= 'Z'; c++) {
    alphabet += c;
  }
  for (char c = '0'; c <= '9'; c++) {
    alphabet += c;
  }
  alphabet += '_';
  return alphabet;
}

bool StartsWith(const std::string& str, const char* prefix)
{
  return str.compare(0, strlen(prefix), prefix) == 0;
}

}

Napi::FunctionReference ScampServer::constructor;

Napi::Object ScampServer::Init(Napi::Env env, Napi::Object exports)
{
  Napi::Function func = DefineClass(
    env, "ScampServer",
    { InstanceMethod("_setSelf", &ScampServer::_SetSelf),
      InstanceMethod("attachSaveStorage", &ScampServer::AttachSaveStorage),
      InstanceMethod("tick", &ScampServer::Tick),
      InstanceMethod("on", &ScampServer::On),
      InstanceMethod("createActor", &ScampServer::CreateActor),
      InstanceMethod("setUserActor", &ScampServer::SetUserActor),
      InstanceMethod("getUserActor", &ScampServer::GetUserActor),
      InstanceMethod("getUserGuid", &ScampServer::GetUserGuid),
      InstanceMethod("isConnected", &ScampServer::IsConnected),
      InstanceMethod("getActorPos", &ScampServer::GetActorPos),
      InstanceMethod("getActorCellOrWorld", &ScampServer::GetActorCellOrWorld),
      InstanceMethod("getActorName", &ScampServer::GetActorName),
      InstanceMethod("destroyActor", &ScampServer::DestroyActor),
      InstanceMethod("setRaceMenuOpen", &ScampServer::SetRaceMenuOpen),
      InstanceMethod("getActorsByProfileId",
                     &ScampServer::GetActorsByProfileId),
      InstanceMethod("setEnabled", &ScampServer::SetEnabled),
      InstanceMethod("createBot", &ScampServer::CreateBot),
      InstanceMethod("getUserByActor", &ScampServer::GetUserByActor),
      InstanceMethod("getUserIp", &ScampServer::GetUserIp),
      InstanceMethod("kick", &ScampServer::Kick),

      InstanceMethod("getLocalizedString", &ScampServer::GetLocalizedString),
      InstanceMethod("getServerSettings", &ScampServer::GetServerSettings),
      InstanceMethod("clear", &ScampServer::Clear),
      InstanceMethod("makeProperty", &ScampServer::MakeProperty),
      InstanceMethod("makeEventSource", &ScampServer::MakeEventSource),
      InstanceMethod("get", &ScampServer::Get),
      InstanceMethod("set", &ScampServer::Set),
      InstanceMethod("place", &ScampServer::Place),
      InstanceMethod("placeActorAtV16", &ScampServer::PlaceActorAtV16),
      InstanceMethod("lookupEspmRecordById",
                     &ScampServer::LookupEspmRecordById),
      InstanceMethod("getEspmLoadOrder", &ScampServer::GetEspmLoadOrder),
      InstanceMethod("getNeighborsByPosition",
                     &ScampServer::GetNeighborsByPosition),
      InstanceMethod("getAllForms", &ScampServer::GetAllForms),
      InstanceMethod("getLoadedActors", &ScampServer::GetLoadedActors),
      InstanceMethod("inspectSrpNpcAdmission",
                     &ScampServer::InspectSrpNpcAdmission),
      InstanceMethod("srpServerDrive", &ScampServer::SrpServerDriveNapi),
      InstanceMethod("srpServerMove", &ScampServer::SrpServerMoveNapi),
      InstanceMethod("srpServerAnim", &ScampServer::SrpServerAnimNapi),
      InstanceMethod("srpNavZ", &ScampServer::SrpNavZNapi),
      InstanceMethod("srpNavPath", &ScampServer::SrpNavPathNapi),
      InstanceMethod("srpNavStats", &ScampServer::SrpNavStatsNapi),
      InstanceMethod("srpNavConfig", &ScampServer::SrpNavConfigNapi),
      InstanceMethod("srpNoClientHost", &ScampServer::SrpNoClientHostNapi),
      InstanceMethod("srpCreatureHit", &ScampServer::SrpCreatureHitNapi),
      InstanceMethod("srpNavInfo", &ScampServer::SrpNavInfoNapi),
      InstanceMethod("srpNavBlock", &ScampServer::SrpNavBlockNapi),
      InstanceMethod("srpNavUnblock", &ScampServer::SrpNavUnblockNapi),
      InstanceMethod("srpNavDoor", &ScampServer::SrpNavDoorNapi),
      InstanceMethod("srpNavBudget", &ScampServer::SrpNavBudgetNapi),
      InstanceMethod("getDescFromId", &ScampServer::GetDescFromId),
      InstanceMethod("getIdFromDesc", &ScampServer::GetIdFromDesc),
      InstanceMethod("castSrpSpell", &ScampServer::CastSrpSpell),
      InstanceMethod("inspectSrpSpell", &ScampServer::InspectSrpSpell),
      InstanceMethod("inspectSrpCast", &ScampServer::InspectSrpCast),
      InstanceMethod("adoptSrpOriginalActor",
                     &ScampServer::AdoptSrpOriginalActor),
      InstanceMethod("inspectSrpOriginalActor",
                     &ScampServer::InspectSrpOriginalActor),
      InstanceMethod("captureSrpOriginalEncounter",
                     &ScampServer::CaptureSrpOriginalEncounter),
      InstanceMethod("applySrpOriginalStats",
                     &ScampServer::ApplySrpOriginalStats),
      InstanceMethod("beginSrpOriginalImpact",
                     &ScampServer::BeginSrpOriginalImpact),
      InstanceMethod("applySrpOriginalImpact",
                     &ScampServer::ApplySrpOriginalImpact),
      InstanceMethod("cancelSrpOriginalImpact",
                     &ScampServer::CancelSrpOriginalImpact),
      InstanceMethod("inspectSrpOriginalImpact",
                     &ScampServer::InspectSrpOriginalImpact),
      InstanceMethod("runChangeFormTransaction",
                     &ScampServer::RunChangeFormTransaction),
      InstanceMethod("getChangeFormGeneration",
                     &ScampServer::GetChangeFormGeneration),
      InstanceMethod("isChangeFormSaved", &ScampServer::IsChangeFormSaved),
      InstanceMethod("callPapyrusFunction", &ScampServer::CallPapyrusFunction),
      InstanceMethod("registerPapyrusFunction",
                     &ScampServer::RegisterPapyrusFunction),
      InstanceMethod("sendCustomPacket", &ScampServer::SendCustomPacket),
      InstanceMethod("setPacketHistoryRecording",
                     &ScampServer::SetPacketHistoryRecording),
      InstanceMethod("getPacketHistory", &ScampServer::GetPacketHistory),
      InstanceMethod("clearPacketHistory", &ScampServer::ClearPacketHistory),
      InstanceMethod("requestPacketHistoryPlayback",
                     &ScampServer::RequestPacketHistoryPlayback),
      InstanceMethod("findFormsByPropertyValue",
                     &ScampServer::FindFormsByPropertyValue),
      InstanceMethod("getPrometheusMetrics",
                     &ScampServer::GetPrometheusMetrics),
      InstanceMethod("_sp3ListClasses", &ScampServer::SP3ListClasses),
      InstanceMethod("_sp3GetBaseClass", &ScampServer::SP3GetBaseClass),
      InstanceMethod("_sp3ListStaticFunctions",
                     &ScampServer::SP3ListStaticFunctions),
      InstanceMethod("_sp3ListMethods", &ScampServer::SP3ListMethods),
      InstanceMethod("_sp3GetFunctionImplementation",
                     &ScampServer::SP3GetFunctionImplementation),
      InstanceMethod("_sp3DynamicCast", &ScampServer::SP3DynamicCast) });
  constructor = Napi::Persistent(func);
  constructor.SuppressDestruct();
  exports.Set("ScampServer", func);

  exports.Set("writeLogs", Napi::Function::New(env, WriteLogs));
  return exports;
}

Napi::Value ScampServer::WriteLogs(const Napi::CallbackInfo& info)
{
  try {
    Napi::String logLevel = info[0].As<Napi::String>();
    Napi::String message = info[1].As<Napi::String>();

    auto messageStr = static_cast<std::string>(message);
    while (!messageStr.empty() && messageStr.back() == '\n') {
      messageStr.pop_back();
    }

    if (static_cast<std::string>(logLevel) == "info") {
      GetLogger()->info(messageStr);
    } else if (static_cast<std::string>(logLevel) == "error") {
      GetLogger()->error(messageStr);
    }
  } catch (std::exception& e) {
    // No sense to rethrow, NodeJS will unlikely be able to print this
    // exception
    GetLogger()->error("ScampServer::WriteLogs - {}", e.what());
  }
  return info.Env().Undefined();
}

ScampServer::ScampServer(const Napi::CallbackInfo& info)
  : ObjectWrap(info)
  , tickEnv(info.Env())
{
  try {
    promRegistry = std::make_shared<prometheus::Registry>();
    partOne = std::make_shared<PartOne>();
    listener = std::make_shared<ScampServerListener>(*this);
    partOne->AddListener(listener);

    std::string serverSettingsJson =
      static_cast<std::string>(info[0].As<Napi::String>());

    serverMock = std::make_shared<Networking::MockServer>();

    std::string dataDir;

    const auto& logger = GetLogger();
    partOne->AttachLogger(logger);

    auto serverSettings = nlohmann::json::parse(serverSettingsJson);

    // TODO: rework parsing with archives?
    std::string listenHost;
    if (auto it = serverSettings.find("listenHost");
        it != serverSettings.end()) {
      listenHost = it.value().get<std::string>();
    }
    uint32_t listenPort = serverSettings.at("port").get<uint32_t>();
    uint32_t maxPlayers = serverSettings.at("maxPlayers").get<uint32_t>();

    if (serverSettings.find("weaponStaminaModifiers") !=
        serverSettings.end()) {
      if (serverSettings.at("weaponStaminaModifiers").is_object()) {
        auto modifiers = serverSettings.at("weaponStaminaModifiers")
                           .get<std::unordered_map<std::string, float>>();
        if (modifiers.empty()) {
          logger->info("\"weaponStaminaModifiers field is empty. Using "
                       "default values for stamina managment instead.\"");
        } else {
          logger->info(
            "Using keywords based stamina forfeits for players attacks");
        }
        partOne->animationSystem.SetWeaponStaminaModifiers(
          std::move(modifiers));
      }
    } else {
      logger->info("\"weaponStaminaModifiers field is missing. Using "
                   "default values for stamina managment instead.\"");
    }

    if (serverSettings["logLevel"].is_string()) {
      const auto level = spdlog::level::from_str(serverSettings["logLevel"]);
      logger->set_level(level);
      spdlog::set_level(level);
      logger->info("set log level to {}",
                   spdlog::level::to_string_view(logger->level()));
    }

    if (serverSettings.find("npcEnabled") != serverSettings.end()) {
      bool enabled = serverSettings.at("npcEnabled").get<bool>();
      partOne->worldState.npcEnabled = enabled;
      if (enabled) {
        spdlog::info("NPCs are enabled");
      } else {
        spdlog::info("NPCs are disabled");
      }
    } else {
      spdlog::info(
        "npcEnabled option is not found in the server configuration file. "
        "Disabling NPCs by default");
    }

    if (serverSettings.find("npcSettings") != serverSettings.end()) {
      if (serverSettings.at("npcSettings").is_object()) {
        std::unordered_map<std::string, WorldState::NpcSettingsEntry>
          npcSettings;
        if (serverSettings.find("default") != serverSettings.end()) {
          partOne->worldState.defaultSetting.spawnInInterior =
            serverSettings.at("spawnInInterior").get<bool>();
          partOne->worldState.defaultSetting.spawnInExterior =
            serverSettings.at("spawnInExterior").get<bool>();
          partOne->worldState.defaultSetting.overriden = true;
        }
        for (const auto& field : serverSettings["npcSettings"].items()) {
          WorldState::NpcSettingsEntry entry;
          if (field.value().find("spawnInInterior") != field.value().end()) {
            entry.spawnInInterior =
              field.value().at("spawnInInterior").get<bool>();
          }
          if (field.value().find("spawnInExterior") != field.value().end()) {
            entry.spawnInExterior =
              field.value().at("spawnInExterior").get<bool>();
          }
          npcSettings[field.key()] = entry;
        }
        partOne->worldState.SetNpcSettings(std::move(npcSettings));
        spdlog::info("NPCs' settings have been loaded susccessfully");
      }
    } else {
      std::stringstream msg;
      msg << "\"npcSettings\" weren't found in the server configuration "
             "file.";
      msg << (partOne->worldState.npcEnabled
                ? "Allowing all npc by default"
                : "NPCs are disabled due to \"npcEnabled\": ")
          << std::boolalpha << partOne->worldState.npcEnabled;
      spdlog::info(msg.str());
    }

    if (serverSettings.find("enableConsoleCommandsForAll") !=
        serverSettings.end()) {
      if (serverSettings.at("enableConsoleCommandsForAll").is_boolean()) {
        bool enableConsoleCommandsForAll =
          serverSettings["enableConsoleCommandsForAll"].get<bool>();
        spdlog::info("enableConsoleCommandsForAll is explicitly set to {}",
                     enableConsoleCommandsForAll);
        partOne->worldState.SetEnableConsoleCommandsForAllSetting(
          enableConsoleCommandsForAll);
      } else {
        spdlog::error("Unexpected value of enableConsoleCommandsForAll "
                      "setting, should be true or false");
      }
    }

    partOne->worldState.isPapyrusHotReloadEnabled =
      serverSettings.count("isPapyrusHotReloadEnabled") != 0 &&
      serverSettings.at("isPapyrusHotReloadEnabled").get<bool>();
    logger->info("Hot reload is {} for Papyrus",
                 partOne->worldState.isPapyrusHotReloadEnabled ? "enabled"
                                                               : "disabled");

    if (serverSettings["dataDir"] != nullptr) {
      dataDir = serverSettings["dataDir"];
    } else {
      throw std::runtime_error("missing 'dataDir' in server-settings.json");
    }
    logger->info("Using data dir '{}'", dataDir);

    std::vector<std::filesystem::path> pluginPaths = {
      std::filesystem::path(dataDir) / "Skyrim.esm",
      std::filesystem::path(dataDir) / "Update.esm",
      std::filesystem::path(dataDir) / "Dawnguard.esm",
      std::filesystem::path(dataDir) / "HearthFires.esm",
      std::filesystem::path(dataDir) / "Dragonborn.esm"
    };
    if (serverSettings["loadOrder"].is_array()) {
      pluginPaths.clear();
      for (size_t i = 0; i < serverSettings["loadOrder"].size(); ++i) {
        std::filesystem::path loadOrderElement =
          static_cast<std::string>(serverSettings["loadOrder"][i]);
        if (loadOrderElement.is_absolute()) {
          pluginPaths.push_back(loadOrderElement);
        } else {
          pluginPaths.push_back(dataDir / loadOrderElement);
        }
      }
    }

    if (serverSettings["lang"] != nullptr) {
      logger->info("Run localization provider");
      defaultLanguage = serverSettings["lang"];
      localizationProviders[defaultLanguage] =
        std::make_shared<LocalizationProvider>(serverSettings["dataDir"],
                                               defaultLanguage);
    }

    auto espm = new espm::Loader(pluginPaths);
    std::string password = serverSettings.contains("password")
      ? std::string(kNetworkingPasswordPrefix) +
        static_cast<std::string>(serverSettings["password"])
      : std::string(kNetworkingPasswordPrefix);
    auto realServer =
      Networking::CreateServer(listenHost.c_str(), listenPort, maxPlayers,
                               password.data(), promRegistry);

    static_assert(kMockServerIdx == 1);
    server = Networking::CreateCombinedServer({ realServer, serverMock });

    partOne->SetSendTarget(server.get());

    const auto conditionFunctionMap =
      ConditionFunctionFactory::CreateConditionFunctions();
    partOne->worldState.conditionFunctionMap = conditionFunctionMap;

    auto sweetPieDamageFormulaSettings =
      serverSettings["sweetPieDamageFormulaSettings"];

    auto sweetPieSpellDamageFormulaSettings =
      serverSettings["sweetPieSpellDamageFormulaSettings"];

    auto damageMultFormulaSettings =
      serverSettings["damageMultFormulaSettings"];

    auto damageMultConditionalFormulaSettings =
      serverSettings["damageMultConditionalFormulaSettings"];

    auto conditionsEvaluatorSettings =
      serverSettings["conditionsEvaluatorSettings"];

    std::unique_ptr<IDamageFormula> formula;
    formula = std::make_unique<TES5DamageFormula>();
    formula = std::make_unique<DamageMultFormula>(std::move(formula),
                                                  damageMultFormulaSettings);
    formula = std::make_unique<SweetPieDamageFormula>(
      std::move(formula), sweetPieDamageFormulaSettings);
    formula = std::make_unique<SweetPieSpellDamageFormula>(
      std::move(formula), sweetPieSpellDamageFormulaSettings);
    formula = std::make_unique<DamageMultConditionalFormula>(
      std::move(formula), damageMultConditionalFormulaSettings,
      conditionsEvaluatorSettings,
      std::make_shared<ConditionFunctionMap>(conditionFunctionMap));
    partOne->SetDamageFormula(std::move(formula));

    partOne->worldState.AttachScriptStorage(
      ScriptStorageFactory::Create(serverSettings));

    partOne->AttachEspm(espm);
    if(serverSettings.contains("srpNpcAdmissionV1"))
      partOne->worldState.ConfigureSrpNpcAdmission(serverSettings.at("srpNpcAdmissionV1"));
    if (serverSettings.contains("srpNpcLiveUnloadV1"))
      partOne->worldState.ConfigureSrpNpcLiveUnload(serverSettings.at("srpNpcLiveUnloadV1"));
    if (serverSettings.contains("srpNoClientHostV1"))
      partOne->worldState.ConfigureSrpNoClientHost(serverSettings.at("srpNoClientHostV1"));
    if (serverSettings.contains("srpExteriorOriginalsV1"))
      partOne->worldState.ConfigureSrpExteriorOriginals(serverSettings.at("srpExteriorOriginalsV1"));
    if (serverSettings.contains("srpCombatBalanceV1"))
      partOne->worldState.ConfigureSrpCombatBalance(serverSettings.at("srpCombatBalanceV1"));
    if (serverSettings.contains("srpPerkCombatV1"))
      partOne->worldState.ConfigureSrpPerkCombat(serverSettings.at("srpPerkCombatV1"));
    if (serverSettings.contains("srpCollisionV1") && serverSettings.at("srpCollisionV1").value("enabled", false)) {
      partOne->worldState.InstallSrpCollisionScene(
        SrpCollision::LoadServerScene(serverSettings.at("srpCollisionV1"), pluginPaths).scene,
        serverSettings.at("srpCollisionV1"));
    }
    partOne->animationSystem.Init(&partOne->worldState);

    if (conditionsEvaluatorSettings.is_object()) {
      partOne->worldState.conditionsEvaluatorSettings =
        ConditionsEvaluatorSettings::FromJson(conditionsEvaluatorSettings);
    }

    this->serverSettings = serverSettings;
    this->logger = logger;

    auto reloot = serverSettings["reloot"];
    for (auto it = reloot.begin(); it != reloot.end(); ++it) {
      std::string recordType = it.key();
      auto timeMs = static_cast<uint64_t>(it.value());
      auto time = std::chrono::milliseconds(1) * timeMs;
      partOne->worldState.SetRelootTime(recordType, time);
      logger->info("'{}' will be relooted every {} ms", recordType, timeMs);
    }

    auto it = serverSettings.find("forbiddenReloot");
    if (it != serverSettings.end() && (*it).is_array()) {
      partOne->worldState.SetForbiddenRelootTypes(
        (*it).get<std::set<std::string>>());
    }

    if (auto it = serverSettings.find("serverKey");
        it != serverSettings.end()) {
      auto serverKey = it.value();
      partOne->SetPrivateKey(serverKey["alias"].get<std::string>(),
                             serverKey["private"].get<std::string>());
    }

    if (auto it = serverSettings.find("enableGamemodeDataUpdatesBroadcast");
        it != serverSettings.end()) {
      bool enableBroadcast = it.value().get<bool>();
      partOne->EnableGamemodeDataUpdatesBroadcast(enableBroadcast);
    }

    auto res =
      NapiHelper::RunScript(Env(),
                            "let require = global.require || "
                            "global.process.mainModule.constructor._load; let "
                            "Emitter = require('events'); new Emitter");

    emitter = Napi::Persistent(res.As<Napi::Object>());
    emit = Napi::Persistent(emitter.Value().Get("emit").As<Napi::Function>());
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
}

Napi::Value ScampServer::_SetSelf(const Napi::CallbackInfo& info)
{
  try {
    auto self = info[0].As<Napi::Object>();
    auto persistent = Napi::Persistent(self);
    this->self = std::move(persistent);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::AttachSaveStorage(const Napi::CallbackInfo& info)
{
  try {
    auto db = DatabaseFactory::Create(serverSettings, logger);
    auto saveStorage =
      Viet::SaveStorageFactory::Create<MpChangeForm, FormDesc>(db, logger);
    partOne->AttachSaveStorage(saveStorage);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::Tick(const Napi::CallbackInfo& info)
{
  ANTIGO_CONTEXT_INIT(ctx);

  try {
    tickEnv = info.Env();

    bool tickFinished = false;
    while (!tickFinished) {
      try {
        server->Tick(PartOne::HandlePacket, partOne.get());
        tickFinished = true;
      } catch (const std::exception& e) {
        logger->error("{}", e.what());
        while (antigo::HasExceptionWitness()) {
          auto w = antigo::PopExceptionWitness();
          logger->error(w.ToString());
        }
      }
    }

    partOne->Tick();
  } catch (const std::exception& e) {
    std::string msg = e.what();
    while (antigo::HasExceptionWitness()) {
      auto w = antigo::PopExceptionWitness();
      msg += '\n';
      msg += w.ToString();
    }
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }

  while (antigo::HasExceptionWitnessOrphan()) {
    auto w = antigo::PopExceptionWitnessOrphan();
    logger->error(w.ToString());
  }

  return info.Env().Undefined();
}

Napi::Value ScampServer::On(const Napi::CallbackInfo& info)
{
  auto on = emitter.Get("on").As<Napi::Function>();
  on.Call(emitter.Value(), { info[0], info[1] });
  return info.Env().Undefined();
}

Napi::Value ScampServer::CreateActor(const Napi::CallbackInfo& info)
{
  try {
    auto formId = NapiHelper::ExtractUInt32(info[0], "formId");
    auto pos = NapiHelper::ExtractNiPoint3(info[1], "pos");
    auto angleZ = NapiHelper::ExtractFloat(info[2], "angleZ");
    auto cellOrWorld = NapiHelper::ExtractUInt32(info[3], "cellOrWorld");

    int32_t userProfileId = -1;
    if (info[4].IsNumber()) {
      userProfileId = info[4].As<Napi::Number>().Int32Value();
    }

    uint32_t res =
      partOne->CreateActor(formId, pos, angleZ, cellOrWorld, userProfileId);
    return Napi::Number::New(info.Env(), res);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
}

Napi::Value ScampServer::SetUserActor(const Napi::CallbackInfo& info)
{
  auto userId = info[0].As<Napi::Number>().Uint32Value();
  auto actorFormId = info[1].As<Napi::Number>().Uint32Value();
  try {
    partOne->SetUserActor(userId, actorFormId);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetUserActor(const Napi::CallbackInfo& info)
{
  auto userId = info[0].As<Napi::Number>().Uint32Value();
  try {
    return Napi::Number::New(info.Env(), partOne->GetUserActor(userId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetUserGuid(const Napi::CallbackInfo& info)
{
  auto userId = info[0].As<Napi::Number>().Uint32Value();
  try {
    return Napi::String::New(info.Env(), partOne->GetUserGuid(userId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::IsConnected(const Napi::CallbackInfo& info)
{
  auto userId = info[0].As<Napi::Number>().Uint32Value();
  try {
    return Napi::Boolean::New(info.Env(), partOne->IsConnected(userId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetActorName(const Napi::CallbackInfo& info)
{
  auto actorId = info[0].As<Napi::Number>().Uint32Value();
  try {
    return Napi::String::New(info.Env(), partOne->GetActorName(actorId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetActorPos(const Napi::CallbackInfo& info)
{
  auto actorId = info[0].As<Napi::Number>().Uint32Value();
  try {
    auto pos = partOne->GetActorPos(actorId);
    auto res = Napi::Array::New(info.Env(), 3);
    for (uint32_t i = 0; i < 3; ++i)
      res.Set(i, Napi::Number::New(info.Env(), pos[i]));
    return res;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetActorCellOrWorld(const Napi::CallbackInfo& info)
{
  auto actorId = info[0].As<Napi::Number>().Uint32Value();
  try {
    return Napi::Number::New(info.Env(),
                             partOne->GetActorCellOrWorld(actorId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::DestroyActor(const Napi::CallbackInfo& info)
{
  auto actorFormId = info[0].As<Napi::Number>().Uint32Value();
  try {
    partOne->DestroyActor(actorFormId);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::SetRaceMenuOpen(const Napi::CallbackInfo& info)
{
  auto formId = info[0].As<Napi::Number>().Uint32Value();
  auto open = info[1].As<Napi::Boolean>().operator bool();
  try {
    partOne->SetRaceMenuOpen(formId, open);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetActorsByProfileId(const Napi::CallbackInfo& info)
{
  auto profileId = info[0].As<Napi::Number>().Int32Value();
  try {
    auto& actors = partOne->GetActorsByProfileId(profileId);

    auto result = Napi::Array::New(info.Env(), actors.size());
    uint32_t counter = 0;
    for (auto& ac : actors) {
      result.Set(counter, ac);
      ++counter;
    }
    return result;

  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
}

Napi::Value ScampServer::SetEnabled(const Napi::CallbackInfo& info)
{
  auto actorFormId = info[0].As<Napi::Number>().Uint32Value();
  auto enabled = static_cast<bool>(info[1].As<Napi::Boolean>());
  try {
    partOne->SetEnabled(actorFormId, enabled);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::SendCustomPacket(const Napi::CallbackInfo& info)
{
  auto userId = info[0].As<Napi::Number>().Uint32Value();
  auto string = info[1].As<Napi::String>().operator std::string();
  try {
    partOne->SendCustomPacket(userId, string);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::CreateBot(const Napi::CallbackInfo& info)
{
  if (!this->serverMock) {
    throw Napi::Error::New(info.Env(), "Bad serverMock");
  }
  auto serverCombined =
    std::dynamic_pointer_cast<Networking::ServerCombined>(this->server);
  if (!serverCombined) {
    throw Napi::Error::New(
      info.Env(),
      "Expected server to be instance of Networking::ServerCombined");
  }

  auto pair = this->serverMock->CreateClient();
  auto bot = std::make_shared<Bot>(pair.first);

  auto jBot = Napi::Object::New(info.Env());

  jBot.Set(
    "getUserId",
    Napi::Function::New(
      info.Env(), [bot, pair, serverCombined](const Napi::CallbackInfo& info) {
        try {
          Networking::UserId realUserId = pair.second;
          return Napi::Number::New(
            info.Env(),
            serverCombined->GetCombinedUserId(kMockServerIdx, realUserId));
        } catch (std::exception& e) {
          throw Napi::Error::New(info.Env(), std::string(e.what()));
        }
      }));

  jBot.Set(
    "destroy",
    Napi::Function::New(info.Env(), [bot](const Napi::CallbackInfo& info) {
      try {
        bot->Destroy();
        return info.Env().Undefined();
      } catch (std::exception& e) {
        throw Napi::Error::New(info.Env(), std::string(e.what()));
      }
    }));
  jBot.Set(
    "send",
    Napi::Function::New(info.Env(), [bot](const Napi::CallbackInfo& info) {
      try {
        auto argument = info[0];
        if (argument.IsTypedArray()) {
          auto arr = argument.As<Napi::Uint8Array>();
          size_t n = arr.ByteLength();
          char* data = reinterpret_cast<char*>(arr.Data());
          std::string s(data, n);
          bot->Send(s);
        } else {
          auto standardJson =
            info.Env().Global().Get("JSON").As<Napi::Object>();
          auto stringify = standardJson.Get("stringify").As<Napi::Function>();
          std::string s;
          s += Networking::MinPacketId;
          s += static_cast<std::string>(
            stringify.Call({ info[0] }).As<Napi::String>());
          bot->Send(s);
        }

        // Memory leak fix
        // TODO: Provide tick API
        bot->Tick();

        return info.Env().Undefined();
      } catch (std::exception& e) {
        throw Napi::Error::New(info.Env(), std::string(e.what()));
      }
    }));

  return jBot;
}

Napi::Value ScampServer::GetUserByActor(const Napi::CallbackInfo& info)
{
  auto formId = info[0].As<Napi::Number>().Uint32Value();
  try {
    return Napi::Number::New(info.Env(), partOne->GetUserByActor(formId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetUserIp(const Napi::CallbackInfo& info)
{
  try {
    auto userId = info[0].As<Napi::Number>().Uint32Value();
    return Napi::String::New(info.Env(), server->GetIp(userId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::Kick(const Napi::CallbackInfo& info)
{
  try {
    auto userId = info[0].As<Napi::Number>().Uint32Value();
    server->CloseConnection(userId);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetLocalizedString(const Napi::CallbackInfo& info)
{
  try {
    auto translatedString = info.Env().Undefined();

    auto globalRecordId = NapiHelper::ExtractUInt32(info[0], "globalRecordId");

    std::string language = defaultLanguage;
    if (info.Length() >= 2 && info[1].IsString()) {
      language = info[1].As<Napi::String>().Utf8Value();
    }

    if (language.empty()) {
      return translatedString;
    }

    auto it = localizationProviders.find(language);
    if (it == localizationProviders.end()) {
      if (serverSettings["dataDir"].is_null()) {
        return translatedString;
      }
      auto provider = std::make_shared<LocalizationProvider>(
        serverSettings["dataDir"], language);

      if (provider->IsEmpty()) {
        if (!cachedAvailableLanguages) {
          cachedAvailableLanguages =
            LocalizationProvider::GetAvailableLanguages(
              serverSettings["dataDir"]);
        }
        std::string availableStr;
        for (auto& lang : *cachedAvailableLanguages) {
          if (!availableStr.empty()) {
            availableStr += ", ";
          }
          availableStr += lang;
        }
        spdlog::warn(
          "getLocalizedString: language '{}' has no strings loaded. "
          "Available languages on disk: [{}]. "
          "Falling back to default language '{}'.",
          language, availableStr, defaultLanguage);
        language = defaultLanguage;
        it = localizationProviders.find(language);
        if (it == localizationProviders.end()) {
          return translatedString;
        }
      } else {
        localizationProviders[language] = provider;
        it = localizationProviders.find(language);
      }
    }

    auto& localizationProvider = it->second;

    auto lookupRes =
      partOne->GetEspm().GetBrowser().LookupById(globalRecordId);

    if (!lookupRes.rec) {
      return translatedString;
    }

    auto& cache = partOne->worldState.GetEspmCache();

    espm::IterateFields_(
      lookupRes.rec,
      [&](const char* type, uint32_t size, const char* data) {
        if (std::string(type, 4) != "FULL" || size != 4) {
          return;
        }

        auto stringId = *reinterpret_cast<const uint32_t*>(data);
        if (!serverSettings["loadOrder"].is_array()) {
          return;
        }

        for (size_t i = 0; i < serverSettings["loadOrder"].size(); ++i) {
          if (i != lookupRes.fileIdx) {
            continue;
          }

          std::filesystem::path loadOrderElement =
            static_cast<std::string>(serverSettings["loadOrder"][i]);

          auto fileNameFull = loadOrderElement.filename().string();
          auto fileNameWithoutExt =
            fileNameFull.substr(0, fileNameFull.find_last_of("."));

          std::transform(fileNameWithoutExt.begin(), fileNameWithoutExt.end(),
                         fileNameWithoutExt.begin(),
                         [](unsigned char c) { return std::tolower(c); });

          translatedString = Napi::String::New(
            info.Env(),
            localizationProvider->Get(fileNameWithoutExt, stringId));
        }
      },
      cache);

    return translatedString;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetServerSettings(const Napi::CallbackInfo& info)
{
  try {
    if (parsedServerSettings.IsEmpty()) {
      parsedServerSettings =
        Napi::Persistent(NapiHelper::ParseJson(info.Env(), serverSettings));
    }
    return parsedServerSettings.Value();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::Clear(const Napi::CallbackInfo& info)
{
  try {
    gamemodeApiState = GamemodeApi::State();
    partOne->NotifyGamemodeApiStateChanged(gamemodeApiState);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::MakeProperty(const Napi::CallbackInfo& info)
{
  try {
    static const auto kAlphabet = GetPropertyAlphabet();
    static const std::pair<size_t, size_t> kMinMaxSize = { 1, 128 };
    auto isUnique = [this](const std::string& s) {
      return gamemodeApiState.createdProperties.count(s) == 0;
    };
    auto propertyName = NapiHelper::ExtractString(
      info[0], "propertyName", kAlphabet, kMinMaxSize, isUnique);

    GamemodeApi::PropertyInfo propertyInfo;

    auto options = NapiHelper::ExtractObject(info[1], "options");

    std::vector<std::pair<std::string, bool*>> booleans{
      { "isVisibleByOwner", &propertyInfo.isVisibleByOwner },
      { "isVisibleByNeighbors", &propertyInfo.isVisibleByNeighbors }
    };
    for (auto [optionName, ptr] : booleans) {
      std::string argName = "options." + optionName;
      auto v = NapiHelper::ExtractBoolean(options.Get(optionName.data()),
                                          argName.data());
      *ptr = static_cast<bool>(v);
    }

    std::vector<std::pair<std::string, std::string*>> strings{
      { "updateNeighbor", &propertyInfo.updateNeighbor },
      { "updateOwner", &propertyInfo.updateOwner }
    };
    for (auto [optionName, ptr] : strings) {
      std::string argName = "options." + optionName;
      static const std::pair<size_t, size_t> kMinMaxSize = { 0, 100 * 1024 };
      auto v =
        NapiHelper::ExtractString(options.Get(optionName.data()),
                                  argName.data(), std::nullopt, kMinMaxSize);
      *ptr = static_cast<std::string>(v);
    }

    gamemodeApiState.createdProperties[propertyName] = propertyInfo;
    partOne->NotifyGamemodeApiStateChanged(gamemodeApiState);

    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::MakeEventSource(const Napi::CallbackInfo& info)
{
  try {
    static const auto kAlphabet = GetPropertyAlphabet();
    static const std::pair<size_t, size_t> kMinMaxSizeEventName = { 1, 128 };
    auto isUnique = [this](const std::string& s) {
      return gamemodeApiState.createdEventSources.count(s) == 0;
    };
    auto eventName = NapiHelper::ExtractString(info[0], "eventName", kAlphabet,
                                               kMinMaxSizeEventName);

    static const std::pair<size_t, size_t> kMinMaxSizeFunctionBody = {
      0, 100 * 1024
    };
    auto functionBody = NapiHelper::ExtractString(
      info[1], "functionBody", std::nullopt, kMinMaxSizeFunctionBody);
    gamemodeApiState.createdEventSources[eventName] = { functionBody };
    partOne->NotifyGamemodeApiStateChanged(gamemodeApiState);
    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::Get(const Napi::CallbackInfo& info)
{
  ANTIGO_CONTEXT_INIT(ctx);

  try {
    auto formId = NapiHelper::ExtractUInt32(info[0], "formId");
    auto propertyName = NapiHelper::ExtractString(info[1], "propertyName");

    ctx.AddUnsigned(formId);
    ctx.AddLambdaWithOwned([propertyName]() { return propertyName; });

    static auto g_standardPropertyBindings =
      PropertyBindingFactory().CreateStandardPropertyBindings();

    auto it = g_standardPropertyBindings.find(propertyName);
    if (it != g_standardPropertyBindings.end()) {
      auto res = it->second->Get(info.Env(), *this, formId);
      if (spdlog::should_log(spdlog::level::trace)) {
        spdlog::trace("ScampServer::Get {:x} - {}={} (native property)",
                      formId, propertyName,
                      static_cast<std::string>(res.ToString()));
      }
      return res;
    } else {
      auto res = PropertyBindingFactory()
                   .CreateCustomPropertyBinding(propertyName)
                   ->Get(info.Env(), *this, formId);
      if (spdlog::should_log(spdlog::level::trace)) {
        spdlog::trace("ScampServer::Get {:x} - {}={} (custom property)",
                      formId, propertyName,
                      static_cast<std::string>(res.ToString()));
      }
      return res;
    }

  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::Set(const Napi::CallbackInfo& info)
{
  try {
    auto formId = NapiHelper::ExtractUInt32(info[0], "formId");
    auto propertyName = NapiHelper::ExtractString(info[1], "propertyName");
    auto value = info[2];

    static auto g_standardPropertyBindings =
      PropertyBindingFactory().CreateStandardPropertyBindings();

    auto it = g_standardPropertyBindings.find(propertyName);
    if (it != g_standardPropertyBindings.end()) {
      if (spdlog::should_log(spdlog::level::trace)) {
        spdlog::trace("ScampServer::Set {:x} - {}={} (native property)",
                      formId, propertyName,
                      static_cast<std::string>(value.ToString()));
      }
      it->second->Set(info.Env(), *this, formId, value);
    } else {
      if (spdlog::should_log(spdlog::level::trace)) {
        spdlog::trace("ScampServer::Set {:x} - {}={} (custom property)",
                      formId, propertyName,
                      static_cast<std::string>(value.ToString()));
      }
      PropertyBindingFactory()
        .CreateCustomPropertyBinding(propertyName)
        ->Set(info.Env(), *this, formId, value);
    }

    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::PlaceActorAtV16(const Napi::CallbackInfo& info)
{
  try {
    const auto baseId = NapiHelper::ExtractUInt32(info[0], "baseId");
    const auto world = FormDesc::FromString(
      NapiHelper::ExtractString(info[1], "worldOrCellDesc"));
    const auto pos = NapiHelper::ExtractNiPoint3(info[2], "position");
    const auto rot = NapiHelper::ExtractNiPoint3(info[3], "rotation");
    const auto id = PlaceActorAtV16Native(*partOne, baseId,
      world.ToFormId(partOne->worldState.espmFiles), pos, rot);
    return Napi::Number::New(info.Env(), id);
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::Place(const Napi::CallbackInfo& info)
{
  try {
    auto globalRecordId = NapiHelper::ExtractUInt32(info[0], "globalRecordId");
    auto akFormToPlace =
      partOne->GetEspm().GetBrowser().LookupById(globalRecordId);
    if (!akFormToPlace.rec) {
      std::stringstream ss;
      ss << std::hex << "Bad record Id " << globalRecordId;
      throw std::runtime_error(ss.str());
    }

    std::string type = akFormToPlace.rec->GetType().ToString();

    LocationalData locationalData = { { 0, 0, 0 },
                                      { 0, 0, 0 },
                                      FormDesc::Tamriel() };
    FormCallbacks callbacks = partOne->CreateFormCallbacks();

    std::unique_ptr<MpObjectReference> newRefr;
    if (akFormToPlace.rec->GetType() == "NPC_") {
      auto actor = new MpActor(locationalData, callbacks, globalRecordId);
      newRefr.reset(actor);
    } else {
      newRefr.reset(new MpObjectReference(locationalData, callbacks,
                                          globalRecordId, type));
    }

    auto worldState = &partOne->worldState;
    auto newRefrId = worldState->GenerateFormId();
    worldState->AddForm(std::move(newRefr), newRefrId);

    auto& refr = worldState->GetFormAt<MpObjectReference>(newRefrId);
    refr.ForceSubscriptionsUpdate();

    return Napi::Number::New(info.Env(), refr.GetFormId());
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::LookupEspmRecordById(const Napi::CallbackInfo& info)
{
  try {
    auto globalRecordId = NapiHelper::ExtractUInt32(info[0], "globalRecordId");

    auto espmLookupResult = Napi::Object::New(info.Env());

    auto lookupRes =
      partOne->GetEspm().GetBrowser().LookupById(globalRecordId);
    if (lookupRes.rec) {
      auto& cache = partOne->worldState.GetEspmCache();

      std::vector<Napi::Value> fields;
      espm::IterateFields_(
        lookupRes.rec,
        [&](const char* type, uint32_t size, const char* data) {
          auto uint8arr = Napi::Uint8Array::New(info.Env(), size);
          // A zero-length N-API array may have a null data pointer.
          if (size != 0) {
            memcpy(uint8arr.Data(), data, size);
          }

          auto field = Napi::Object::New(info.Env());
          field.Set("type",
                    Napi::String::New(info.Env(), std::string(type, 4)));
          field.Set("data", uint8arr);
          fields.push_back(field);
        },
        cache);
      auto fieldsArray = Napi::Array::New(info.Env(), fields.size());
      for (size_t i = 0; i < fields.size(); i++) {
        fieldsArray.Set(i, fields[i]);
      }

      auto id = Napi::Number::New(info.Env(), lookupRes.rec->GetId());
      auto edid =
        Napi::String::New(info.Env(), lookupRes.rec->GetEditorId(cache));
      auto type =
        Napi::String::New(info.Env(), lookupRes.rec->GetType().ToString());
      auto flags = Napi::Number::New(info.Env(), lookupRes.rec->GetFlags());

      auto record = Napi::Object::New(info.Env());
      record.Set("id", id);
      record.Set("editorId", edid);
      record.Set("type", type);
      record.Set("flags", flags);
      record.Set("fields", fieldsArray);
      espmLookupResult.Set("record", record);

      espmLookupResult.Set("fileIndex",
                           Napi::Number::New(info.Env(), lookupRes.fileIdx));

      espmLookupResult.Set(
        "toGlobalRecordId",
        Napi::Function::New(
          info.Env(), [lookupRes](const Napi::CallbackInfo& info) {
            auto localRecordId =
              NapiHelper::ExtractUInt32(info[0], "localRecordId");
            uint32_t res = lookupRes.ToGlobalId(localRecordId);
            return Napi::Number::New(info.Env(), res);
          }));
    }

    return espmLookupResult;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetNeighborsByPosition(const Napi::CallbackInfo& info)
{
  try {
    auto cellOrWorldDesc = FormDesc::FromString(
      NapiHelper::ExtractString(info[0], "cellOrWorldDesc"));
    auto pos = NapiHelper::ExtractNiPoint3(info[1], "pos");

    auto cellX = static_cast<int32_t>(pos[0] / 4096);
    auto cellY = static_cast<int32_t>(pos[1] / 4096);
    auto& refs = partOne->worldState.GetNeighborsByPosition(
      cellOrWorldDesc.ToFormId(partOne->worldState.espmFiles), cellX, cellY);

    Napi::Array arr = Napi::Array::New(info.Env(), refs.size());
    for (auto ref : refs) {
      arr.Set(arr.Length(), Napi::Number::New(info.Env(), ref->GetFormId()));
    }
    return arr;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetLoadedActors(const Napi::CallbackInfo& info)
{
  try {
    const auto ids = partOne->worldState.GetLoadedActors(
      NapiHelper::ExtractUInt32(info[0], "modIndex"));
    auto out = Napi::Uint32Array::New(info.Env(), ids.size());
    for (size_t i = 0; i < ids.size(); ++i)
      out[i] = ids[i];
    return out;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}
// SRP 04/12: IA do servidor (protótipo). mp.srpServerDrive(id, on),
// mp.srpServerMove(id, {pos, rot, direction?, speed?, runMode?, isInJumpState?,
// isWeapDrawn?, healthPercentage?, lookAt?}), mp.srpServerAnim(id, name).
Napi::Value ScampServer::SrpServerDriveNapi(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    const bool on = NapiHelper::ExtractBoolean(info[1], "on");
    return Napi::Boolean::New(info.Env(), ::SrpServerDrive(*partOne, id, on));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SrpServerMoveNapi(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    if (!info[1].IsObject())
      throw std::runtime_error("srpServerMove: data must be an object");
    const auto o = info[1].As<Napi::Object>();
    SrpServerMoveData d;
    const auto pos = NapiHelper::ExtractNiPoint3(o.Get("pos"), "pos");
    const auto rot = NapiHelper::ExtractNiPoint3(o.Get("rot"), "rot");
    for (int i = 0; i < 3; ++i) {
      d.pos[i] = pos[i];
      d.rot[i] = rot[i];
    }
    for (int i = 0; i < 3; ++i)
      if (!std::isfinite(d.pos[i]) || !std::isfinite(d.rot[i]))
        throw std::runtime_error("srpServerMove: pos/rot must be finite");
    auto num = [&](const char* k, float def) {
      const auto v = o.Get(k);
      if (!v.IsNumber())
        return def;
      const float f = v.As<Napi::Number>().FloatValue();
      return std::isfinite(f) ? f : def;
    };
    d.direction = num("direction", 0.f);
    d.speed = num("speed", 0.f);
    if (o.Get("runMode").IsString()) {
      d.runMode = o.Get("runMode").As<Napi::String>().Utf8Value();
      if (d.runMode != "Standing" && d.runMode != "Walking" &&
          d.runMode != "Running" && d.runMode != "Sprinting")
        throw std::runtime_error("srpServerMove: bad runMode");
    }
    d.isInJumpState = o.Get("isInJumpState").ToBoolean().Value();
    d.isWeapDrawn = o.Get("isWeapDrawn").ToBoolean().Value();
    if (o.Get("healthPercentage").IsNumber())
      d.healthPercentage = std::clamp(num("healthPercentage", 1.f), 0.f, 1.f);
    if (o.Get("lookAt").IsArray()) {
      const auto l = NapiHelper::ExtractNiPoint3(o.Get("lookAt"), "lookAt");
      d.lookAt = std::array<float, 3>{ l[0], l[1], l[2] };
    }
    return Napi::Number::New(info.Env(), ::SrpServerMove(*partOne, id, d));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SrpServerAnimNapi(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    const auto name = NapiHelper::ExtractString(info[1], "animEventName");
    if (name.empty() || name.size() > 64)
      throw std::runtime_error("srpServerAnim: bad animEventName");
    return Napi::Number::New(info.Env(), ::SrpServerAnim(*partOne, id, name));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// SRP 05/12: navmesh do Skyrim no servidor (IA do servidor, fase 1).
// mp.srpNavZ(world, x, y, zHint, maxDz?) -> número | null
// mp.srpNavPath(world, from, to, maxExpand?) -> {points, complete, goalOnMesh,
//   expanded} | null (início fora de qualquer navmesh)
// mp.srpNavStats(warm?) -> números (warm = monta o índice agora)
// world: formId ou "3c:Skyrim.esm" (o arquivo sem diferenciar maiúsculas).
namespace {
constexpr uint32_t kSrpNavMaxTriangles = 800000;
}

SrpNavMesh& ScampServer::GetSrpNav()
{
  if (!srpNav) {
    if (!partOne->HasEspm())
      throw std::runtime_error("srpNav: espm not loaded");
    srpNav = std::make_unique<SrpNavMesh>(&partOne->GetEspm().GetBrowser(),
                                          kSrpNavMaxTriangles);
  }
  SrpNavRefreshAnchors();
  return *srpNav;
}

// SRP 05/12 (fase 2-base): células perto de jogador conectado ou de bicho
// guiado pelo servidor (srpServerDriven) nunca são descarregadas.
void ScampServer::SrpNavRefreshAnchors()
{
  const auto now = std::chrono::steady_clock::now();
  if (srpNavAnchorsValid && now - srpNavAnchorsAt < std::chrono::seconds(1))
    return;
  srpNavAnchorsValid = true;
  srpNavAnchorsAt = now;
  std::vector<SrpNavAnchor> anchors;
  const auto& files = partOne->worldState.espmFiles;
  auto add = [&](const MpObjectReference& ref) {
    try {
      const auto& p = ref.GetPos();
      anchors.push_back({ ref.GetCellOrWorld().ToFormId(files), p.x, p.y });
    } catch (const std::exception&) {
    }
  };
  auto& ss = partOne->serverState;
  for (Networking::UserId id = 0;
       id <= ss.maxConnectedId && id < ss.userInfo.size(); ++id) {
    if (!ss.IsConnected(id))
      continue;
    if (auto* actor = ss.ActorByUser(id))
      add(*actor);
  }
  for (uint32_t formId : partOne->worldState.srpServerDriven) {
    const auto& form = partOne->worldState.LookupFormByIdNoLoad(formId);
    if (auto* ref = form ? form->AsObjectReference() : nullptr)
      add(*ref);
  }
  srpNav->SetAnchors(anchors);
}

uint32_t ScampServer::SrpNavWorldId(const Napi::Value& v)
{
  if (v.IsNumber())
    return v.As<Napi::Number>().Uint32Value();
  if (!v.IsString())
    throw std::runtime_error("srpNav: world must be a formId or a desc");
  const std::string s = v.As<Napi::String>().Utf8Value();
  const auto colon = s.find(':');
  if (colon == std::string::npos || colon == 0)
    throw std::runtime_error("srpNav: bad world desc");
  const uint32_t shortId =
    static_cast<uint32_t>(std::stoul(s.substr(0, colon), nullptr, 16));
  auto lower = [](std::string x) {
    for (auto& ch : x)
      ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return x;
  };
  const std::string file = lower(s.substr(colon + 1));
  const auto files = partOne->GetEspm().GetFileNames();
  for (const auto& f : files)
    if (lower(f) == file)
      return FormDesc(shortId, f).ToFormId(files);
  throw std::runtime_error("srpNav: world file not loaded");
}

Napi::Value ScampServer::SrpNavZNapi(const Napi::CallbackInfo& info)
{
  try {
    const uint32_t world = SrpNavWorldId(info[0]);
    const float x = NapiHelper::ExtractFloat(info[1], "x");
    const float y = NapiHelper::ExtractFloat(info[2], "y");
    const float zHint = NapiHelper::ExtractFloat(info[3], "zHint");
    float maxDz = 512.f;
    if (info.Length() > 4 && info[4].IsNumber())
      maxDz = std::clamp(info[4].As<Napi::Number>().FloatValue(), 1.f, 1e6f);
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(zHint))
      throw std::runtime_error("srpNavZ: x/y/zHint must be finite");
    const auto r = GetSrpNav().NavZ(world, x, y, zHint, maxDz);
    if (!r)
      return info.Env().Null();
    return Napi::Number::New(info.Env(), r->z);
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SrpNavPathNapi(const Napi::CallbackInfo& info)
{
  try {
    const uint32_t world = SrpNavWorldId(info[0]);
    const auto f = NapiHelper::ExtractNiPoint3(info[1], "from");
    const auto t = NapiHelper::ExtractNiPoint3(info[2], "to");
    uint32_t maxExpand = 3000;
    if (info.Length() > 3 && info[3].IsNumber())
      maxExpand = std::clamp<uint32_t>(
        info[3].As<Napi::Number>().Uint32Value(), 1u, 20000u);
    const std::array<float, 3> from{ f[0], f[1], f[2] },
      to{ t[0], t[1], t[2] };
    for (int i = 0; i < 3; ++i)
      if (!std::isfinite(from[i]) || !std::isfinite(to[i]))
        throw std::runtime_error("srpNavPath: from/to must be finite");
    bool avoidWater = false;
    if (info.Length() > 4 && info[4].IsObject()) {
      const auto opt = info[4].As<Napi::Object>().Get("avoidWater");
      avoidWater = opt.IsBoolean() && opt.As<Napi::Boolean>().Value();
    }
    const auto r =
      GetSrpNav().FindPath(world, from, to, maxExpand, avoidWater);
    if (!r.found && !r.budgetLimited)
      return info.Env().Null();
    auto out = Napi::Object::New(info.Env());
    auto pts = Napi::Array::New(info.Env(), r.points.size());
    for (size_t i = 0; i < r.points.size(); ++i) {
      auto p = Napi::Array::New(info.Env(), 3);
      for (uint32_t k = 0; k < 3; ++k)
        p[k] = Napi::Number::New(info.Env(), r.points[i][k]);
      pts[static_cast<uint32_t>(i)] = p;
    }
    out.Set("points", pts);
    out.Set("complete", Napi::Boolean::New(info.Env(), r.complete));
    out.Set("goalOnMesh", Napi::Boolean::New(info.Env(), r.goalOnMesh));
    out.Set("expanded", Napi::Number::New(info.Env(), r.expanded));
    out.Set("budgetLimited", Napi::Boolean::New(info.Env(), r.budgetLimited));
    out.Set("goalBlocked", Napi::Boolean::New(info.Env(), r.goalBlocked));
    out.Set("goalWater", Napi::Boolean::New(info.Env(), r.goalWater));
    return out;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SrpNavStatsNapi(const Napi::CallbackInfo& info)
{
  try {
    auto& nav = GetSrpNav();
    if (info.Length() > 0 && info[0].ToBoolean().Value())
      nav.EnsureIndex();
    const auto s = nav.GetStats();
    auto o = Napi::Object::New(info.Env());
    auto n = [&](const char* k, double v) {
      o.Set(k, Napi::Number::New(info.Env(), v));
    };
    o.Set("indexed", Napi::Boolean::New(info.Env(), s.indexed));
    n("indexedMeshes", s.indexedMeshes);
    n("indexedCells", s.indexedCells);
    n("indexMs", s.indexMs);
    n("loadedCells", s.loadedCells);
    n("loadedMeshes", s.loadedMeshes);
    n("triangles", s.triangles);
    n("vertices", s.vertices);
    n("bytes", static_cast<double>(s.bytes));
    n("loadMs", s.loadMs);
    n("budgetHits", s.budgetHits);
    n("badMeshes", s.badMeshes);
    n("maxTriangles", s.maxTriangles);
    n("zCalls", static_cast<double>(s.zCalls));
    n("pathCalls", static_cast<double>(s.pathCalls));
    n("pathExpanded", static_cast<double>(s.pathExpanded));
    n("maxBytes", static_cast<double>(s.maxBytes));
    n("loadedCellsTotal", static_cast<double>(s.loadedCellsTotal));
    n("unloadedCells", static_cast<double>(s.unloadedCells));
    n("unloadedTriangles", static_cast<double>(s.unloadedTriangles));
    n("unloadPasses", s.unloadPasses);
    n("unloadMs", s.unloadMs);
    n("protectedCells", s.protectedCells);
    n("anchors", s.anchors);
    n("blocks", s.blocks);
    n("blockedTriangles", s.blockedTriangles);
    n("closedDoors", s.closedDoors);
    n("doorTriangles", s.doorTriangles);
    return o;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// SRP 05/12: mp.srpNavInfo(world, x, y, zHint, maxDz?) -> {z, water, flags,
// tri} ou null. Igual ao srpNavZ, mais as flags do triângulo.
Napi::Value ScampServer::SrpNavInfoNapi(const Napi::CallbackInfo& info)
{
  try {
    const uint32_t world = SrpNavWorldId(info[0]);
    const float x = NapiHelper::ExtractFloat(info[1], "x");
    const float y = NapiHelper::ExtractFloat(info[2], "y");
    const float zHint = NapiHelper::ExtractFloat(info[3], "zHint");
    float maxDz = 512.f;
    if (info.Length() > 4 && info[4].IsNumber())
      maxDz = std::clamp(info[4].As<Napi::Number>().FloatValue(), 1.f, 1e6f);
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(zHint))
      throw std::runtime_error("srpNavInfo: x/y/zHint must be finite");
    const auto r = GetSrpNav().NavZ(world, x, y, zHint, maxDz);
    if (!r)
      return info.Env().Null();
    auto out = Napi::Object::New(info.Env());
    out.Set("z", Napi::Number::New(info.Env(), r->z));
    out.Set("water", Napi::Boolean::New(info.Env(), r->water));
    out.Set("flags", Napi::Number::New(info.Env(), r->flags));
    out.Set("tri", Napi::Number::New(info.Env(), r->tri));
    return out;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// SRP 05/12: trava "nada no PC do jogador".
// mp.srpNoClientHost({creatures: "off"|"animal"|"all", npcs: bool}?) ->
// {creatures, npcs, refused, revoked, configs, racesCached, lockedWithPcHost,
//  waiting: [ids que um PC pediu e o servidor ainda não guia], waitingCount}
Napi::Value ScampServer::SrpNoClientHostNapi(const Napi::CallbackInfo& info)
{
  try {
    auto& ws = partOne->worldState;
    if (info.Length() > 0 && info[0].IsObject()) {
      const auto o = info[0].As<Napi::Object>();
      const auto cur = ws.InspectSrpNoClientHost();
      nlohmann::json c = { { "schemaVersion", 1 },
                           { "creatures", cur.at("creatures") },
                           { "npcs", cur.at("npcs") } };
      if (o.Has("creatures")) {
        if (!o.Get("creatures").IsString())
          throw std::runtime_error("SRP_NO_CLIENT_HOST_CONFIG_INVALID");
        c["creatures"] = o.Get("creatures").As<Napi::String>().Utf8Value();
      }
      if (o.Has("npcs")) {
        if (!o.Get("npcs").IsBoolean())
          throw std::runtime_error("SRP_NO_CLIENT_HOST_CONFIG_INVALID");
        c["npcs"] = o.Get("npcs").As<Napi::Boolean>().Value();
      }
      ws.ConfigureSrpNoClientHost(c);
    }
    return NapiHelper::ParseJson(info.Env(),
                                 ws.InspectSrpNoClientHost().dump());
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// SRP 06/12: golpe da IA do servidor pela regra do combate.
// mp.srpCreatureHit(agressor, alvo, {power?: bool, fraction?: 0..1}) ->
//   {applied, mode: "rule"|"fraction"|"skip:<motivo>", damage, maxHealth,
//    before, after}. fraction = a fracao fixa de antes (sem a regra ou
//   agressor fora da tabela). O agressor fica como autor do golpe.
Napi::Value ScampServer::SrpCreatureHitNapi(const Napi::CallbackInfo& info)
{
  try {
    const auto aggressor = NapiHelper::ExtractUInt32(info[0], "aggressor");
    const auto target = NapiHelper::ExtractUInt32(info[1], "target");
    bool power = false;
    float fraction = 0.f;
    if (info.Length() > 2 && info[2].IsObject()) {
      const auto o = info[2].As<Napi::Object>();
      power = o.Get("power").ToBoolean().Value();
      if (o.Get("fraction").IsNumber())
        fraction = o.Get("fraction").As<Napi::Number>().FloatValue();
    }
    const auto r =
      ::SrpCreatureHit(*partOne, aggressor, target, power, fraction);
    nlohmann::json j = { { "applied", r.applied },   { "mode", r.mode },
                         { "damage", r.damage },     { "maxHealth", r.maxHealth },
                         { "before", r.before },     { "after", r.after } };
    return NapiHelper::ParseJson(info.Env(), j.dump());
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// SRP 05/12 (fase 2-base): navmesh para bicho do servidor no mapa todo.
// mp.srpNavConfig({maxTriangles, maxBytes, keepRadiusCells, highWater,
//   lowWater}?) -> os limites em uso
// mp.srpNavBlock(world, [minX,minY,minZ], [maxX,maxY,maxZ]) -> id
// mp.srpNavUnblock(id) -> boolean
// mp.srpNavDoor(doorRefId, fechada) -> triângulos carregados que mudaram
// mp.srpNavBudget({expandPerSec, msPerSec, burstSec, enforce}?) -> balde
Napi::Value ScampServer::SrpNavConfigNapi(const Napi::CallbackInfo& info)
{
  try {
    auto& nav = GetSrpNav();
    if (info.Length() > 0 && info[0].IsObject()) {
      const auto o = info[0].As<Napi::Object>();
      auto l = nav.GetLimits();
      auto num = [&](const char* k, double& out) {
        const auto v = o.Get(k);
        if (v.IsNumber() && std::isfinite(v.As<Napi::Number>().DoubleValue()))
          out = v.As<Napi::Number>().DoubleValue();
      };
      double maxTri = l.maxTriangles, maxBytes = double(l.maxBytes),
             keep = l.keepRadiusCells, hi = l.highWater, lo = l.lowWater;
      num("maxTriangles", maxTri);
      num("maxBytes", maxBytes);
      num("keepRadiusCells", keep);
      num("highWater", hi);
      num("lowWater", lo);
      l.maxTriangles = uint32_t(std::clamp(maxTri, 1000.0, 20000000.0));
      l.maxBytes = uint64_t(std::clamp(maxBytes, 1e6, 4e9));
      l.keepRadiusCells = int(std::clamp(keep, 0.0, 8.0));
      l.highWater = float(hi);
      l.lowWater = float(lo);
      nav.SetLimits(l);
    }
    const auto l = nav.GetLimits();
    auto out = Napi::Object::New(info.Env());
    out.Set("maxTriangles", Napi::Number::New(info.Env(), l.maxTriangles));
    out.Set("maxBytes",
            Napi::Number::New(info.Env(), static_cast<double>(l.maxBytes)));
    out.Set("keepRadiusCells",
            Napi::Number::New(info.Env(), l.keepRadiusCells));
    out.Set("highWater", Napi::Number::New(info.Env(), l.highWater));
    out.Set("lowWater", Napi::Number::New(info.Env(), l.lowWater));
    return out;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SrpNavBlockNapi(const Napi::CallbackInfo& info)
{
  try {
    const uint32_t world = SrpNavWorldId(info[0]);
    const auto a = NapiHelper::ExtractNiPoint3(info[1], "min");
    const auto b = NapiHelper::ExtractNiPoint3(info[2], "max");
    const std::array<float, 3> mn{ a[0], a[1], a[2] }, mx{ b[0], b[1], b[2] };
    for (int i = 0; i < 3; ++i)
      if (!std::isfinite(mn[i]) || !std::isfinite(mx[i]))
        throw std::runtime_error("srpNavBlock: min/max must be finite");
    return Napi::Number::New(info.Env(), GetSrpNav().Block(world, mn, mx));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SrpNavUnblockNapi(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "id");
    return Napi::Boolean::New(info.Env(), GetSrpNav().Unblock(id));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SrpNavDoorNapi(const Napi::CallbackInfo& info)
{
  try {
    const auto ref = NapiHelper::ExtractUInt32(info[0], "doorRefId");
    const bool closed = NapiHelper::ExtractBoolean(info[1], "closed");
    return Napi::Number::New(info.Env(),
                             GetSrpNav().SetDoorClosed(ref, closed));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SrpNavBudgetNapi(const Napi::CallbackInfo& info)
{
  try {
    auto& nav = GetSrpNav();
    if (info.Length() > 0 && info[0].IsObject()) {
      const auto o = info[0].As<Napi::Object>();
      auto c = nav.GetBudget().cfg;
      auto num = [&](const char* k, double& out) {
        const auto v = o.Get(k);
        if (v.IsNumber() && std::isfinite(v.As<Napi::Number>().DoubleValue()))
          out = v.As<Napi::Number>().DoubleValue();
      };
      num("expandPerSec", c.expandPerSec);
      num("msPerSec", c.msPerSec);
      num("burstSec", c.burstSec);
      const auto e = o.Get("enforce");
      if (e.IsBoolean())
        c.enforce = e.As<Napi::Boolean>().Value();
      nav.SetBudget(c);
    }
    const auto b = nav.GetBudget();
    auto out = Napi::Object::New(info.Env());
    auto n = [&](const char* k, double v) {
      out.Set(k, Napi::Number::New(info.Env(), v));
    };
    n("expandPerSec", b.cfg.expandPerSec);
    n("msPerSec", b.cfg.msPerSec);
    n("burstSec", b.cfg.burstSec);
    out.Set("enforce", Napi::Boolean::New(info.Env(), b.cfg.enforce));
    n("leftExpand", b.leftExpand);
    n("leftMs", b.leftMs);
    n("usedExpandTotal", static_cast<double>(b.usedExpandTotal));
    n("usedMsTotal", b.usedMsTotal);
    n("limitedPaths", static_cast<double>(b.limitedPaths));
    n("deniedPaths", static_cast<double>(b.deniedPaths));
    return out;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::InspectSrpNpcAdmission(const Napi::CallbackInfo& info)
{
  return NapiHelper::ParseJson(
    info.Env(), partOne->worldState.InspectSrpNpcAdmission().dump());
}
Napi::Value ScampServer::GetAllForms(const Napi::CallbackInfo& info)
{
  try {
    uint32_t modIndex = NapiHelper::ExtractUInt32(info[0], "modIndex");

    std::shared_ptr<std::vector<uint32_t>> forms =
      partOne->worldState.GetAllForms(modIndex);

    if (!forms) {
      static const auto kEmptyVector =
        std::make_shared<std::vector<uint32_t>>();
      forms = kEmptyVector;
    }

    size_t bufferSizeBytes = forms->size() * sizeof(uint32_t);
    void* data = const_cast<uint32_t*>(forms->data());

    Napi::ArrayBuffer arrayBuffer = Napi::ArrayBuffer::New(
      info.Env(), data, bufferSizeBytes,
      [forms](Napi::Env /*env*/, void* /*externalData*/) mutable {
        forms.reset();
      });

    size_t elementCount = forms->size();
    Napi::TypedArray typedArray =
      Napi::Uint32Array::New(info.Env(), elementCount, arrayBuffer, 0);

    return typedArray;

  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetEspmLoadOrder(const Napi::CallbackInfo& info)
{
  try {
    auto fileNames = partOne->GetEspm().GetFileNames();
    auto arr = Napi::Array::New(info.Env(), fileNames.size());
    for (int i = 0; i < static_cast<int>(fileNames.size()); ++i) {
      arr.Set(i, Napi::String::New(info.Env(), fileNames[i]));
    }
    return arr;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetDescFromId(const Napi::CallbackInfo& info)
{
  try {
    auto formId = NapiHelper::ExtractUInt32(info[0], "formId");
    auto espmFileNames = partOne->GetEspm().GetFileNames();
    auto formDesc = FormDesc::FromFormId(formId, espmFileNames);

    return Napi::String::New(info.Env(), formDesc.ToString());
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetIdFromDesc(const Napi::CallbackInfo& info)
{
  try {
    auto formDescStr = NapiHelper::ExtractString(info[0], "formDesc");
    auto formDesc = FormDesc::FromString(formDescStr);
    auto espmFileNames = partOne->GetEspm().GetFileNames();

    return Napi::Number::New(info.Env(), formDesc.ToFormId(espmFileNames));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetChangeFormGeneration(
  const Napi::CallbackInfo& info)
{
  try {
    auto formId = NapiHelper::ExtractUInt32(info[0], "formId");
    auto gen = partOne->worldState.GetChangeFormGeneration(formId);
    return Napi::Number::New(info.Env(), static_cast<double>(gen));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::IsChangeFormSaved(const Napi::CallbackInfo& info)
{
  try {
    auto formId = NapiHelper::ExtractUInt32(info[0], "formId");
    auto gen = info[1].As<Napi::Number>().Int64Value();
    if (gen <= 0) {
      return Napi::Boolean::New(info.Env(), false);
    }
    return Napi::Boolean::New(
      info.Env(),
      partOne->worldState.IsChangeFormSaved(formId, static_cast<uint64_t>(gen)));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

namespace {
VarValue CallPapyrusFunctionImpl(const std::shared_ptr<PartOne>& partOne,
                                 CallType callType,
                                 const std::string& className,
                                 const std::string& functionName,
                                 const VarValue& self,
                                 std::vector<VarValue>& args)
{
  bool treatNumberAsInt = false; // TODO?

  VarValue res;

  auto& vm = partOne->worldState.GetPapyrusVm();
  if (callType == CallType::Method) {
    if (self.GetType() == VarValue::Type::kType_Object) {
      res = vm.CallMethod(static_cast<IGameObject*>(self), functionName.data(),
                          args);
    } else {
      throw std::runtime_error(
        "Can't call Papyrus method on non-object self '" + self.ToString() +
        "'");
    }
  } else if (callType == CallType::Global) {
    res = vm.CallStatic(className, functionName, args);
  } else {
    throw std::runtime_error(
      "Unknown call type, expected one of ['method', 'global']");
  }

  return res;
}
}

Napi::Value ScampServer::CallPapyrusFunction(const Napi::CallbackInfo& info)
{
  // This function throws exceptions in case of bad input
  // But it also catches exceptions from the Papyrus VM functions
  // This is because
  // 1) they're rare and unexpected, and we don't want to crash the sever
  // 2) in Papyrus (not JS) we catch them all. so it's consistent
  // 3) we plan replacing all exceptions with logs in Papyrus VM functions
  try {
    auto callType = NapiHelper::ExtractString(info[0], "callType");
    auto className = NapiHelper::ExtractString(info[1], "className");
    auto functionName = NapiHelper::ExtractString(info[2], "functionName");
    auto self = PapyrusUtils::GetPapyrusValueFromJsValue(info[3], false,
                                                         partOne->worldState);

    auto arr = NapiHelper::ExtractArray(info[4], "args");
    auto arrSize = arr.Length();

    bool treatNumberAsInt = false; // TODO?

    std::vector<VarValue> args;
    args.resize(arrSize);
    for (int i = 0; i < arrSize; ++i) {
      args[i] = PapyrusUtils::GetPapyrusValueFromJsValue(
        arr.Get(i), treatNumberAsInt, partOne->worldState);
    }

    CallType callTypeEnum;

    if (callType == "method") {
      callTypeEnum = CallType::Method;
    } else if (callType == "global") {
      callTypeEnum = CallType::Global;
    } else {
      throw std::runtime_error("Unknown call type '" + callType +
                               "', expected one of ['method', 'global']");
    }

    auto res = CallPapyrusFunctionImpl(partOne, callTypeEnum, className,
                                       functionName, self, args);

    return PapyrusUtils::GetJsValueFromPapyrusValue(
      info.Env(), res, partOne->worldState.espmFiles);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::RegisterPapyrusFunction(
  const Napi::CallbackInfo& info)
{
  try {
    auto callType = NapiHelper::ExtractString(info[0], "callType");
    auto className = NapiHelper::ExtractString(info[1], "className");
    auto functionName = NapiHelper::ExtractString(info[2], "functionName");
    auto f = NapiHelper::ExtractFunction(info[3], "f");

    std::shared_ptr<Napi::Reference<Napi::Function>> functionRef(
      new Napi::Reference<Napi::Function>(
        Napi::Persistent<Napi::Function>(f)));

    auto& vm = partOne->worldState.GetPapyrusVm();

    auto* wst = &partOne->worldState;

    FunctionType fType;

    if (callType == "method") {
      fType = FunctionType::Method;
    } else if (callType == "global") {
      fType = FunctionType::GlobalFunction;
    } else {
      throw std::runtime_error("Unknown callType " + callType);
    }

    vm.RegisterFunction(
      className, functionName, fType,
      [functionRef, wst, env = info.Env()](const VarValue& self,
                                           const std::vector<VarValue>& args) {
        Napi::Value jsSelf =
          PapyrusUtils::GetJsValueFromPapyrusValue(env, self, wst->espmFiles);

        auto jsArgs = Napi::Array::New(env, args.size());
        for (int i = 0; i < static_cast<int>(args.size()); ++i) {
          jsArgs.Set(i,
                     PapyrusUtils::GetJsValueFromPapyrusValue(env, args[i],
                                                              wst->espmFiles));
        }

        auto jsResult = functionRef->Value().Call({ jsSelf, jsArgs });

        bool treatResultAsInt = false; // TODO?

        return PapyrusUtils::GetPapyrusValueFromJsValue(
          jsResult, treatResultAsInt, *wst);
      });

    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SetPacketHistoryRecording(
  const Napi::CallbackInfo& info)
{
  try {
    auto userId = NapiHelper::ExtractUInt32(info[0], "userId");
    bool isRecording = NapiHelper::ExtractBoolean(info[1], "isRecording");
    partOne->SetPacketHistoryRecording(userId, isRecording);
    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetPacketHistory(const Napi::CallbackInfo& info)
{
  try {
    auto userId = NapiHelper::ExtractUInt32(info[0], "userId");
    auto history = partOne->GetPacketHistory(userId);
    return PacketHistoryWrapper::ToNapiValue(history, info.Env());
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::ClearPacketHistory(const Napi::CallbackInfo& info)
{
  try {
    auto userId = NapiHelper::ExtractUInt32(info[0], "userId");
    partOne->ClearPacketHistory(userId);
    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::RequestPacketHistoryPlayback(
  const Napi::CallbackInfo& info)
{
  try {
    auto userId = NapiHelper::ExtractUInt32(info[0], "userId");
    auto packetHistory = NapiHelper::ExtractObject(info[1], "packetHistory");

    PacketHistory history = PacketHistoryWrapper::FromNapiValue(packetHistory);

    partOne->RequestPacketHistoryPlayback(userId, history);
    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::FindFormsByPropertyValue(
  const Napi::CallbackInfo& info)
{
  try {
    auto propertyName = NapiHelper::ExtractString(info[0], "propertyName");
    auto propertyValue = info[1];

    if (!StartsWith(propertyName,
                    MpObjectReference::GetPropertyPrefixPrivateIndexed())) {
      spdlog::error("FindFormsByPropertyValue - Attempt to search for "
                    "non-indexed property '{}'",
                    propertyName);
    }

    auto propertyValueStringified =
      NapiHelper::Stringify(info.Env(), propertyValue);

    auto mapKey = partOne->worldState.MakePrivateIndexedPropertyMapKey(
      propertyName, propertyValueStringified);

    auto& formIds =
      partOne->worldState.GetActorsByPrivateIndexedProperty(mapKey);
    auto result = Napi::Array::New(info.Env(), formIds.size());
    uint32_t i = 0;
    for (auto formId : formIds) {
      result.Set(i, Napi::Number::New(info.Env(), formId));
      ++i;
    }
    return result;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetPrometheusMetrics(const Napi::CallbackInfo& info)
{
  try {
    return Napi::String::New(info.Env(), promRegistry->serialize());
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SP3ListClasses(const Napi::CallbackInfo& info)
{
  try {
    auto classNames = partOne->worldState.GetPapyrusVm().ListClasses();

    auto result = Napi::Array::New(info.Env(), 0);

    for (auto& className : classNames) {
      result.Set(result.Length(),
                 Napi::String::New(info.Env(), className.data()));
    }

    return result;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SP3GetBaseClass(const Napi::CallbackInfo& info)
{
  try {
    auto className = NapiHelper::ExtractString(info[0], "className");
    CIString baseClass =
      partOne->worldState.GetPapyrusVm().GetBaseClass(className.data());
    return Napi::String::New(info.Env(), baseClass.data());
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SP3ListStaticFunctions(const Napi::CallbackInfo& info)
{
  try {
    auto className = NapiHelper::ExtractString(info[0], "className");
    auto staticFunctions =
      partOne->worldState.GetPapyrusVm().ListStaticFunctions(className.data());
    auto result = Napi::Array::New(info.Env(), staticFunctions.size());
    size_t i = 0;
    for (auto& staticFunction : staticFunctions) {
      result.Set(i, Napi::String::New(info.Env(), staticFunction.data()));
      ++i;
    }
    return result;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SP3ListMethods(const Napi::CallbackInfo& info)
{
  try {
    auto className = NapiHelper::ExtractString(info[0], "className");
    auto methods =
      partOne->worldState.GetPapyrusVm().ListMethods(className.data());
    auto result = Napi::Array::New(info.Env(), methods.size());
    size_t i = 0;
    for (auto& method : methods) {
      result.Set(i, Napi::String::New(info.Env(), method.data()));
      ++i;
    }
    return result;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SP3GetFunctionImplementation(
  const Napi::CallbackInfo& info)
{
  try {
    auto className = NapiHelper::ExtractString(info[1], "className");
    auto functionName = NapiHelper::ExtractString(info[2], "functionName");

    NativeFunction functionImplementationStatic, functionImplementationMethod;

    constexpr bool kIsStaticTrue = true;
    functionImplementationStatic =
      partOne->worldState.GetPapyrusVm().GetFunctionImplementation(
        className.data(), functionName.data(), kIsStaticTrue);

    constexpr bool kIsStaticFalse = false;
    functionImplementationMethod =
      partOne->worldState.GetPapyrusVm().GetFunctionImplementation(
        className.data(), functionName.data(), kIsStaticFalse);

    if (!functionImplementationStatic && !functionImplementationMethod) {
      return info.Env().Undefined();
    }

    auto function = [className, functionName, functionImplementationStatic,
                     functionImplementationMethod,
                     this](const Napi::CallbackInfo& info) -> Napi::Value {
      try {
        Napi::Value jsThis = info.This();

        // Hack to detect that this arg refers to class not to an object, so
        // it's a static call
        if (jsThis.IsObject()) {
          if (jsThis.As<Napi::Object>().Get("desc").IsUndefined()) {
            jsThis = info.Env().Undefined();
          }
        }

        std::vector<VarValue> args;

        for (size_t i = 0; i < info.Length(); ++i) {
          auto arg = PapyrusUtils::GetPapyrusValueFromJsValue(
            info[i], false, partOne->worldState);
          args.push_back(arg);
        }

        VarValue self = jsThis.IsUndefined()
          ? VarValue::None()
          : PapyrusUtils::GetPapyrusValueFromJsValue(jsThis, false,
                                                     partOne->worldState);

        CallType callType =
          jsThis.IsUndefined() ? CallType::Global : CallType::Method;

        VarValue res = CallPapyrusFunctionImpl(partOne, callType, className,
                                               functionName, self, args);

        auto jsRes = PapyrusUtils::GetJsValueFromPapyrusValue(
          info.Env(), res, partOne->worldState.espmFiles);

        if (jsRes.IsObject()) {

          PexScript::Lazy pexScriptLazy =
            partOne->worldState.GetPapyrusVm().GetPexByName(className.data());

          if (pexScriptLazy.fn) {
            std::shared_ptr<PexScript> pexScript = pexScriptLazy.fn();

            if (pexScript) {
              auto& obj = pexScript->objectTable.at(0);
              auto& states = obj.states;
              auto& autoStateName = obj.autoStateName;
              auto stateIt = std::find_if(states.begin(), states.end(),
                                          [&](const auto& state) {
                                            return state.name == autoStateName;
                                          });
              if (stateIt != states.end()) {
                auto& state = *stateIt;
                auto& functions = state.functions;
                auto functionIt = std::find_if(
                  functions.begin(), functions.end(),
                  [&](const auto& function) {
                    return Utils::stricmp(function.name.data(),
                                          functionName.data()) == 0;
                  });
                if (functionIt != functions.end()) {
                  auto& function = functionIt->function;
                  jsRes.As<Napi::Object>().Set("_sp3ObjectType",
                                               function.returnType);
                }
              }
            }
          }
        }

        return jsRes;
      } catch (std::exception& e) {
        throw Napi::Error::New(info.Env(), std::string(e.what()));
      }
    };

    return Napi::Function::New(info.Env(), function);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SP3DynamicCast(const Napi::CallbackInfo& info)
{
  try {
    auto object = PapyrusUtils::GetPapyrusValueFromJsValue(
      info[0], false, partOne->worldState);
    auto className = NapiHelper::ExtractString(info[1], "className");

    bool result =
      partOne->worldState.GetPapyrusVm().DynamicCast(object, className.data());

    return Napi::Boolean::New(info.Env(), result);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

bool ScampServer::IsGameModeInsideDeathEventHandler(
  uint32_t dyingFormId, float* outHealthPercentageBeforeDeath,
  float* outMagickaPercentageBeforeDeath,
  float* outStaminaPercentageBeforeDeath) const
{
  auto& stack = partOne->worldState.currentGameModeEventsStack;
  auto it = std::find_if(
    stack.begin(), stack.end(), [dyingFormId](GameModeEvent* event) {
      auto deathEvent = dynamic_cast<DeathEvent*>(event);
      return deathEvent && deathEvent->GetDyingActorId() == dyingFormId;
    });

  if (it == stack.end()) {
    return false;
  }

  auto deathEvent = dynamic_cast<DeathEvent*>(*it);

  if (outHealthPercentageBeforeDeath) {
    *outHealthPercentageBeforeDeath =
      deathEvent->GetHealthPercentageBeforeDeath();
  }

  if (outMagickaPercentageBeforeDeath) {
    *outMagickaPercentageBeforeDeath =
      deathEvent->GetMagickaPercentageBeforeDeath();
  }

  if (outStaminaPercentageBeforeDeath) {
    *outStaminaPercentageBeforeDeath =
      deathEvent->GetStaminaPercentageBeforeDeath();
  }

  return true;
}

Napi::Value ScampServer::RunChangeFormTransaction(const Napi::CallbackInfo& info)
{
  auto env = info.Env();
  try {
    const auto formId = NapiHelper::ExtractUInt32(info[0], "formId");
    if (!info[1].IsFunction()) throw std::runtime_error("transaction_callback_required");
    auto& actor = partOne->worldState.GetFormAt<MpActor>(formId);
    const bool accepted = actor.RunChangeFormTransaction([&] {
      auto value = info[1].As<Napi::Function>().Call({});
      if (env.IsExceptionPending()) return false;
      return value.IsBoolean() && value.As<Napi::Boolean>().Value();
    });
    return Napi::Boolean::New(env, accepted);
  } catch (const std::exception& e) {
    Napi::Error::New(env, e.what()).ThrowAsJavaScriptException();
    return env.Undefined();
  }
}


Napi::Value ScampServer::CastSrpSpell(const Napi::CallbackInfo& info)
{
 const auto env=info.Env();try{
  const auto user=NapiHelper::ExtractUInt32(info[0],"userId");const auto spell=NapiHelper::ExtractUInt32(info[1],"spell");
  if(user>=65535)throw std::runtime_error("SRP_SPELL_USER_INVALID");
  auto* caster=partOne->serverState.ActorByUser(user);if(!caster)throw std::runtime_error("SRP_SPELL_USER_NOT_ATTACHED");
  const auto opId=info[2].As<Napi::String>().Utf8Value(),character=info[3].As<Napi::String>().Utf8Value();
  const auto fields=caster->GetDynamicFields().GetAsJson();
  if(character.empty()||fields.value("srpActiveCharacterId",std::string())!=character)throw std::runtime_error("SRP_SPELL_CHARACTER_MISMATCH");
  const bool query=info.Length()>4&&info[4].IsBoolean()&&info[4].As<Napi::Boolean>().Value();
  auto receipt=SrpActorModifiers::SpellReceipt(*caster,opId);
  if(!query&&receipt.is_null())throw std::runtime_error("SRP_SPELL_ENGINE_AND_FINAL_COST_AUTHORITY_UNAVAILABLE");
  if(!query&&!receipt.is_null())receipt["duplicate"]=true;
  if(!receipt.is_null()&&receipt.at("source")!=FormDesc::FromFormId(spell,partOne->worldState.espmFiles).ToString())throw std::runtime_error("SRP_SPELL_OPERATION_EQUIVOCATION");
  const auto generation=partOne->worldState.GetChangeFormGeneration(caster->GetFormId());
  return NapiHelper::ParseJson(env,nlohmann::json{{"receipt",receipt},{"generation",generation},{"saved",partOne->worldState.IsChangeFormSaved(caster->GetFormId(),generation)}}.dump());
 }catch(const std::exception& e){Napi::Error::New(env,e.what()).ThrowAsJavaScriptException();return env.Undefined();}
}

Napi::Value ScampServer::InspectSrpSpell(const Napi::CallbackInfo& info)
{
 const auto env=info.Env();try{
  const auto user=NapiHelper::ExtractUInt32(info[0],"userId"),spell=NapiHelper::ExtractUInt32(info[1],"spell");
  if(user>=65535)throw std::runtime_error("SRP_SPELL_USER_INVALID");
  auto* actor=partOne->serverState.ActorByUser(user);if(!actor)throw std::runtime_error("SRP_SPELL_USER_NOT_ATTACHED");
  const auto character=info[2].As<Napi::String>().Utf8Value();
  if(character.empty()||actor->GetDynamicFields().GetAsJson().value("srpActiveCharacterId",std::string())!=character)throw std::runtime_error("SRP_SPELL_CHARACTER_MISMATCH");
  const bool dual=info.Length()>3&&info[3].IsBoolean()&&info[3].As<Napi::Boolean>().Value();
  return NapiHelper::ParseJson(env,SrpActorModifiers::SpellAuthority(*actor,spell,dual).dump());
 }catch(const std::exception& e){Napi::Error::New(env,e.what()).ThrowAsJavaScriptException();return env.Undefined();}
}

Napi::Value ScampServer::InspectSrpCast(const Napi::CallbackInfo& info)
{
 const auto env=info.Env();try{
  const auto user=NapiHelper::ExtractUInt32(info[0],"userId"),spell=NapiHelper::ExtractUInt32(info[1],"spell"),targetId=NapiHelper::ExtractUInt32(info[3],"target");
  if(user>=65535)throw std::runtime_error("SRP_SPELL_USER_INVALID");
  auto* caster=partOne->serverState.ActorByUser(user);if(!caster)throw std::runtime_error("SRP_SPELL_USER_NOT_ATTACHED");
  const auto character=info[2].As<Napi::String>().Utf8Value();
  if(character.empty()||caster->GetDynamicFields().GetAsJson().value("srpActiveCharacterId",std::string())!=character)throw std::runtime_error("SRP_SPELL_CHARACTER_MISMATCH");
  auto form=partOne->worldState.LookupFormByIdNoLoad(targetId);auto* target=form?form->AsActor():nullptr;
  const bool dual=info.Length()>4&&info[4].IsBoolean()&&info[4].As<Napi::Boolean>().Value();
  auto report=SrpActorModifiers::CastPreflight(*caster,spell,target,dual);
  report["authenticatedUser"]=user;report["targetConnected"]=target&&partOne->serverState.UserByActor(target)!=Networking::InvalidUserId;
  return NapiHelper::ParseJson(env,report.dump());
 }catch(const std::exception& e){Napi::Error::New(env,e.what()).ThrowAsJavaScriptException();return env.Undefined();}
}

Napi::Value ScampServer::AdoptSrpOriginalActor(const Napi::CallbackInfo& info)
{
  const auto env = info.Env();
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "reference");
    auto form = partOne->worldState.LookupFormByIdNoLoad(id);
    auto* actor = form ? form->AsActor() : nullptr;
    if (!actor) throw std::runtime_error("SRP_ORIGINAL_LOADED_ACTOR_REQUIRED");
    if (partOne->serverState.UserByActor(actor) != Networking::InvalidUserId)
      throw std::runtime_error("SRP_ORIGINAL_PLAYER_FORBIDDEN");
    const auto policy = nlohmann::json::parse(NapiHelper::Stringify(env, info[1]));
    return NapiHelper::ParseJson(env, SrpOriginalReference::Adopt(*actor, policy).dump());
  } catch (const std::exception& e) {
    Napi::Error::New(env, e.what()).ThrowAsJavaScriptException();
    return env.Undefined();
  }
}

Napi::Value ScampServer::InspectSrpOriginalActor(const Napi::CallbackInfo& info)
{
  const auto env=info.Env();
  try{
    const auto id=NapiHelper::ExtractUInt32(info[0],"reference");
    auto form=partOne->worldState.LookupFormByIdNoLoad(id);
    auto* actor=form?form->AsActor():nullptr;
    if(!actor)throw std::runtime_error("SRP_ORIGINAL_LOADED_ACTOR_REQUIRED");
    return NapiHelper::ParseJson(env,SrpOriginalLifecycle::Inspect(*actor).dump());
  }catch(const std::exception& e){
    Napi::Error::New(env,e.what()).ThrowAsJavaScriptException();return env.Undefined();
  }
}

Napi::Value ScampServer::ApplySrpOriginalStats(const Napi::CallbackInfo& info)
{
  const auto env=info.Env();
  try {
    if(info.Length()!=1)throw std::runtime_error("SRP_ORIGINAL_STATS_NATIVE_INPUT_ONLY");
    const auto id=NapiHelper::ExtractUInt32(info[0],"reference");
    const auto form=partOne->worldState.LookupFormByIdNoLoad(id);
    auto* actor=form?form->AsActor():nullptr;
    if(!actor)throw std::runtime_error("SRP_ORIGINAL_LOADED_ACTOR_REQUIRED");
    if(partOne->serverState.UserByActor(actor)!=Networking::InvalidUserId)
      throw std::runtime_error("SRP_ORIGINAL_PLAYER_FORBIDDEN");
    return NapiHelper::ParseJson(env,actor->ApplySrpOriginalStats().dump());
  } catch(const std::exception& error) {
    Napi::Error::New(env,error.what()).ThrowAsJavaScriptException();return env.Undefined();
  }
}

Napi::Value ScampServer::CaptureSrpOriginalEncounter(const Napi::CallbackInfo& info)
{
  const auto env=info.Env();
  try{
    if(info.Length()!=2)throw std::runtime_error("SRP_ENCOUNTER_NATIVE_INPUT_ONLY");
    const auto id=NapiHelper::ExtractUInt32(info[0],"originalReference");
    const auto entrantId=NapiHelper::ExtractUInt32(info[1],"entrantActor");
    const auto form=partOne->worldState.LookupFormByIdNoLoad(id);
    const auto pcForm=partOne->worldState.LookupFormByIdNoLoad(entrantId);
    auto* actor=form?form->AsActor():nullptr;auto* entrant=pcForm?pcForm->AsActor():nullptr;
    if(!actor||!entrant)throw std::runtime_error("SRP_ENCOUNTER_LOADED_ACTORS_REQUIRED");
    if(partOne->serverState.UserByActor(actor)!=Networking::InvalidUserId ||
      partOne->serverState.UserByActor(entrant)==Networking::InvalidUserId || entrant->GetProfileId()<=0)
      throw std::runtime_error("SRP_ENCOUNTER_AUTHENTICATED_ENTRANT_REQUIRED");
    return NapiHelper::ParseJson(env,SrpOriginalEncounter::Capture(*actor,*entrant).dump());
  }catch(const std::exception& e){
    Napi::Error::New(env,e.what()).ThrowAsJavaScriptException();return env.Undefined();
  }
}

Napi::Value ScampServer::BeginSrpOriginalImpact(const Napi::CallbackInfo& info)
{
  const auto env = info.Env();
  try {
    if (info.Length() != 3) throw std::runtime_error("SRP_IMPACT_NATIVE_INPUT_ONLY");
    const auto userId = NapiHelper::ExtractUInt32(info[0], "userId");
    const auto targetId = NapiHelper::ExtractUInt32(info[1], "target");
    const auto requestId = NapiHelper::ExtractString(info[2], "requestId");
    return NapiHelper::ParseJson(env, SrpOriginalImpact::Begin(*partOne, userId, targetId, requestId).dump());
  } catch (const std::exception& e) {
    Napi::Error::New(env, e.what()).ThrowAsJavaScriptException(); return env.Undefined();
  }
}

Napi::Value ScampServer::ApplySrpOriginalImpact(const Napi::CallbackInfo& info)
{
  const auto env = info.Env();
  try {
    if (info.Length() != 2) throw std::runtime_error("SRP_IMPACT_NATIVE_INPUT_ONLY");
    const auto userId = NapiHelper::ExtractUInt32(info[0], "userId");
    const auto operationId = NapiHelper::ExtractString(info[1], "operationId");
    return NapiHelper::ParseJson(env, SrpOriginalImpact::Apply(*partOne, userId, operationId).dump());
  } catch (const std::exception& e) {
    Napi::Error::New(env, e.what()).ThrowAsJavaScriptException(); return env.Undefined();
  }
}

Napi::Value ScampServer::CancelSrpOriginalImpact(const Napi::CallbackInfo& info)
{
  const auto env = info.Env();
  try {
    if (info.Length() != 2) throw std::runtime_error("SRP_IMPACT_NATIVE_INPUT_ONLY");
    const auto userId = NapiHelper::ExtractUInt32(info[0], "userId");
    const auto operationId = NapiHelper::ExtractString(info[1], "operationId");
    return NapiHelper::ParseJson(env, SrpOriginalImpact::Cancel(*partOne, userId, operationId).dump());
  } catch (const std::exception& e) {
    Napi::Error::New(env, e.what()).ThrowAsJavaScriptException(); return env.Undefined();
  }
}

Napi::Value ScampServer::InspectSrpOriginalImpact(const Napi::CallbackInfo& info)
{
  const auto env = info.Env();
  try {
    if (info.Length() != 1) throw std::runtime_error("SRP_IMPACT_NATIVE_INPUT_ONLY");
    const auto actorId = NapiHelper::ExtractUInt32(info[0], "actor");
    const auto form = partOne->worldState.LookupFormByIdNoLoad(actorId);
    auto* actor = form ? form->AsActor() : nullptr;
    if (!actor) throw std::runtime_error("SRP_IMPACT_ACTOR_NOT_LOADED");
    return NapiHelper::ParseJson(env, SrpOriginalImpact::Inspect(*actor).dump());
  } catch (const std::exception& e) {
    Napi::Error::New(env, e.what()).ThrowAsJavaScriptException(); return env.Undefined();
  }
}
