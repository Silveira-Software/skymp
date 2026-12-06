#pragma once
#include "ConditionsEvaluator.h" // ConditionsEvaluatorSettings
#include "FormIndex.h"
#include "Grid.h"
#include "GridElement.h"
#include "MpChangeForms.h"
#include "MpForm.h"
#include "MpObjectReference.h"
#include "NiPoint3.h"
#include "SrpCollision.h"
#include "SrpOriginalImpact.h"
#include "PartOneListener.h"
#include "condition_functions/ConditionFunctionMap.h"
#include "libespm/Loader.h"
#include "papyrus-vm/VirtualMachine.h"
#include "script_objects/MpFormGameObject.h"
#include <MakeID.h>
#include <Timer.h>
#include <algorithm>
#include <chrono>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <spdlog/spdlog.h>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#ifdef AddForm
#  undef AddForm
#endif

class MpActor;
struct SrpCombatBalance;
struct SrpPerkCombat;
class FormCallbacks;
class MpChangeForm;
namespace Viet {
template <typename T, typename FormDescType, typename FilterType>
class ISaveStorage;
}
class IScriptStorage;
class GameModeEvent;

class WorldState
{
  friend class MpObjectReference;
  friend class MpActor;

public:
  using FormCallbacksFactory = std::function<FormCallbacks()>;

  struct NpcSettingsEntry
  {
    bool spawnInInterior = false;
    bool spawnInExterior = false;
    bool overriden = false;
  };

public:
  WorldState();
  WorldState(const WorldState&) = delete;
  WorldState& operator=(const WorldState&) = delete;

  void Clear();

  const std::chrono::steady_clock::time_point& GetStartPoint() const;

  void AttachEspm(espm::Loader* espm,
                  const FormCallbacksFactory& formCallbacksFactory);
  void AttachSaveStorage(
    std::shared_ptr<
      Viet::ISaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>>
      saveStorage);
  void AttachScriptStorage(std::shared_ptr<IScriptStorage> scriptStorage);

  void AddForm(std::unique_ptr<MpForm> form, uint32_t formId,
               bool skipChecks = false,
               const MpChangeForm* optionalChangeFormToApply = nullptr);

  void LoadChangeForm(const MpChangeForm& changeForm,
                      const FormCallbacks& callbacks);

  bool IsFormLoadingInProgress() const;

  void Tick();

  void RequestReloot(MpObjectReference& ref,
                     std::chrono::system_clock::duration time);

  void RequestSave(MpObjectReference& ref);

  // SRP experimental: generation of the last RequestSave of this form (0 if
  // none) and whether the database driver already stored that copy.
  uint64_t GetChangeFormGeneration(uint32_t formId) const;
  bool IsChangeFormSaved(uint32_t formId, uint64_t generation) const;
  // Read existing original metadata, including cold database images, without
  // loading an actor. ACK bookkeeping is reconstructed from persisted images.
  std::vector<nlohmann::json> GetSrpOriginalEncounterImages();
  void RetainOriginalForUnload(MpObjectReference& actor);
  void ConfigureSrpNpcAdmission(const nlohmann::json& config);
  nlohmann::json InspectSrpNpcAdmission() const;
  bool IsSrpOriginalControlled(uint32_t formId);
  void CheckSrpNpcMovement(uint32_t formId,const FormDesc& location,const NiPoint3& pos);
  std::vector<uint32_t> GetLoadedActors(uint32_t modIndex) const;
  void ReleaseSrpNpcAdmission(uint32_t formId);
  void RetainSrpNpcTombstone(const MpChangeForm& image);
  bool FinalizeSrpNpcRetirement(uint32_t formId);
  void TickSrpNpcRetirements();
  void ConfigureSrpNpcLiveUnload(const nlohmann::json& config);
  // SRP 30/11: explicit list of exterior original ACHRs the server loads even
  // when the plugin keeps spawnInExterior=false (srpExteriorOriginalsV1).
  void ConfigureSrpExteriorOriginals(const nlohmann::json& config);
  // SRP E2 (04/12): srpCombatBalanceV1. Null = old combat formulas unchanged.
  void ConfigureSrpCombatBalance(const nlohmann::json& config);
  const SrpCombatBalance* GetSrpCombatBalance() const noexcept
  {
    return srpCombatBalance.get();
  }
  std::shared_ptr<const SrpCombatBalance> srpCombatBalance;
  // SRP perks Fase 2 (04/12): srpPerkCombatV1. Null = perks do not touch damage.
  void ConfigureSrpPerkCombat(const nlohmann::json& config);
  const SrpPerkCombat* GetSrpPerkCombat() const noexcept
  {
    return srpPerkCombat.get();
  }
  std::shared_ptr<const SrpPerkCombat> srpPerkCombat;
  bool IsSrpExteriorOriginal(uint32_t formId) const;
  std::optional<float> SrpExteriorOriginalRespawnSeconds(uint32_t formId) const;
  bool SrpNpcDeathToListeners() const;
  void TickSrpNpcLiveUnload();
  bool CanSrpNpcHost(const MpObjectReference& remote, const MpActor& host) const;
  // SRP 05/12 S3: srpNpcLiveUnloadV1.hostHandoff (absent/false = old rules).
  // When the host of an eligible NPC leaves or walks away, the server picks
  // the nearest listener that may host it and hands the NPC over at once,
  // instead of telling everyone "no host" (the gap where every PC ran its own
  // AI). Mounts (srpMountOwner), server-driven actors and NPCs outside the
  // FAUNA/HUNTING_NATIVE/WORLD/original sources keep the old behaviour.
  bool SrpNpcHostHandoffEnabled() const noexcept;
  // SRP 05/12: srpNoClientHostV1, the lock "nothing on the player's PC".
  // A covered actor never gets a PC host: TRYHOST, the S3 handoff and
  // movement from a PC are refused, and every client sees it as hosted by
  // the server (it only moves when the gamemode drives it).
  // {schemaVersion:1, creatures, npcs}, two separate keys:
  //   creatures: "off" | "animal" (race with ActorTypeAnimal, without
  //     ActorTypeNPC) | "all" (every race without ActorTypeNPC);
  //   npcs: true = every race with ActorTypeNPC (humans, elves...).
  // Never covered: players, mounts (srpMountOwner set or srpSpawnSource
  // "MOUNT") and actors with the dynamic field srpHostExempt=true.
  // Absent = old rules. May be changed live: PC hosts of covered actors are
  // revoked at once. Inspect lists "waiting": locked actors a PC asked to
  // host that the server does not drive yet (the gamemode adopts them).
  void ConfigureSrpNoClientHost(const nlohmann::json& config);
  nlohmann::json InspectSrpNoClientHost() const;
  bool IsSrpNoClientHost(const MpObjectReference& remote) const;
  void NoteSrpNoClientHostRefused(uint32_t formId) const;
  bool IsSrpNpcHandoffEligible(const MpObjectReference& remote) const;
  bool IsSrpNpcHosterValid(uint32_t npcId) const;
  MpActor* PickSrpNpcSuccessor(const MpObjectReference& remote,
                               uint32_t excludeHoster) const;
  void TransferSrpNpcHost(uint32_t npcId, MpActor& successor,
                          const char* reason);
  bool IsSrpNpcSuspending(uint32_t formId) const;
  void NotifySrpNpcConnection(uint32_t userId, bool connected);
  void InstallSrpCollisionScene(std::shared_ptr<const SrpCollision::Scene> scene,
                                const nlohmann::json& config = {});
  std::shared_ptr<const SrpCollision::Scene> GetSrpCollisionScene() const;
  std::optional<SrpOriginalImpact::Frame> CaptureSrpOriginalImpactFrame(
    const MpActor& attacker, const MpActor& target);

  bool HasEspmFile(std::string_view filename) const noexcept;

  template <typename T>
  Viet::Promise<Viet::Void> SetTimer(T&& duration,
                                     uint32_t* outTimerId = nullptr)
  {
    return timerRegular.SetTimer(std::forward<T>(duration), outTimerId);
  }

  template <typename T>
  Viet::Promise<Viet::Void> SetEffectTimer(T&& duration,
                                           uint32_t* outTimerId = nullptr)
  {
    return timerEffects.SetTimer(std::forward<T>(duration), outTimerId);
  }

  bool RemoveTimer(uint32_t timerId);
  Viet::Promise<Viet::Void> SetTimer(
    std::reference_wrapper<const std::chrono::system_clock::time_point>
      wrapper);
  Viet::Promise<Viet::Void> SetEffectTimer(
    std::reference_wrapper<const std::chrono::system_clock::time_point>
      wrapper);
  bool RemoveEffectTimer(uint32_t timerId);

  // Loads a requested form, likely resulting in whole chunk
  // loading if not yet loaded
  const std::shared_ptr<MpForm>& LookupFormById(
    uint32_t formId, std::stringstream* optionalOutTrace = nullptr);

  // No loading
  MpForm* LookupFormByIdx(int idx);

  // No loading version of LookupFormById
  const std::shared_ptr<MpForm>& LookupFormByIdNoLoad(uint32_t formId);

  void SendPapyrusEvent(MpForm* form, const char* eventName,
                        const VarValue* arguments, size_t argumentsCount);

  const std::set<MpObjectReference*>& GetNeighborsByPosition(
    uint32_t cellOrWorld, int16_t cellX, int16_t cellY);

  std::shared_ptr<std::vector<uint32_t>> GetAllForms(uint32_t modIndex);

  // See LookupFormById comment
  template <class F>
  F& GetFormAt(uint32_t formId)
  {
    const std::shared_ptr<MpForm>& form = LookupFormById(formId);
    if (!form) {
      throw std::runtime_error(
        fmt::format("Form with id {:#x} doesn't exist", formId));
    }

    F* typedForm = nullptr;

    if constexpr (std::is_same_v<F, MpActor>) {
      typedForm = form->AsActor();
    } else if constexpr (std::is_same_v<F, MpObjectReference>) {
      typedForm = form->AsObjectReference();
    } else {
      typedForm = dynamic_cast<F*>(form.get());
    }

    if (!typedForm) {
      if constexpr (std::is_same_v<F, MpActor>) {
        if (auto ref = std::dynamic_pointer_cast<MpObjectReference>(form)) {
          auto pos = ref->GetPos();
          spdlog::warn(
            "Specified Form is ObjectReference, but we tried to treat it as "
            "Actor, likely because of a client bug. formId={:#x}, "
            "baseId={:#x}, pos is {:.2f} {:.2f} {:.2f} at {}",
            formId, ref->GetBaseId(), pos.x, pos.y, pos.z,
            ref->GetCellOrWorld().ToString());
        }
      }
      throw std::runtime_error(
        fmt::format("Form with id {:#x} is not {} (actually it is {})", formId,
                    F::Type(), MpForm::GetFormType(&*form)));
    }

    return *typedForm;
  };

  template <class FormType = MpForm>
  void DestroyForm(uint32_t formId,
                   std::shared_ptr<FormType>* outDestroyedForm = nullptr)
  {
    auto it = forms.find(formId);
    if (it == forms.end()) {
      throw std::runtime_error(
        static_cast<const std::stringstream&>(std::stringstream()
                                              << "Form with id " << std::hex
                                              << formId << " doesn't exist")
          .str());
    }

    auto& form = it->second;
    if (!dynamic_cast<FormType*>(form.get())) {
      std::stringstream s;
      s << "Expected form " << std::hex << formId << " to be "
        << MpForm::GetFormType<FormType>() << ", but got "
        << MpForm::GetFormType(form.get());
      throw std::runtime_error(s.str());
    }

    if (outDestroyedForm)
      *outDestroyedForm = std::dynamic_pointer_cast<FormType>(it->second);

    if (IsSrpNpcSuspending(formId))
      throw std::runtime_error("SRP_NPC_UNLOAD_REQUIRES_DURABLE_COMPLETION");

    // The retirement path already ran BeforeDestroy while retaining the actor
    // and its index until the resulting generation reached durable storage.
    if (!FinalizeSrpNpcRetirement(formId))
      it->second->BeforeDestroy();

    if (auto formIndex = dynamic_cast<FormIndex*>(form.get())) {
      if (formIdxManager && !ReleaseSrpNpcIndex(formIndex->idx))
        throw std::runtime_error("DestroyID failed");
    }

    forms.erase(it);
    ReleaseSrpNpcAdmission(formId);
  };

  espm::Loader& GetEspm() const;
  bool HasEspm() const;
  espm::CompressedFieldsCache& GetEspmCache();
  IScriptStorage* GetScriptStorage() const;
  VirtualMachine& GetPapyrusVm();
  const std::set<uint32_t>& GetActorsByProfileId(int32_t profileId) const;
  const std::set<uint32_t>& GetActorsByPrivateIndexedProperty(
    const std::string& privateIndexedPropertyMapKey) const;
  std::string MakePrivateIndexedPropertyMapKey(
    const std::string& propertyName,
    const std::string& propertyValueStringified);
  uint32_t GenerateFormId();
  void SetRelootTime(const std::string& recordType,
                     std::chrono::system_clock::duration time);
  std::optional<std::chrono::system_clock::duration> GetRelootTime(
    const std::string& recordType) const;

  // Utility function to check if the provided baseId has the certain keyword
  bool HasKeyword(uint32_t baseId, const char* keyword);

  // Only for tests
  auto& GetGrids() { return grids; }

  void SetNpcSettings(
    std::unordered_map<std::string, NpcSettingsEntry>&& settings);
  void SetForbiddenRelootTypes(const std::set<std::string>& types);
  void SetEnableConsoleCommandsForAllSetting(bool enable);

public:
  std::vector<std::string> espmFiles;
  std::unordered_map<int32_t, std::set<uint32_t>> actorIdByProfileId;
  std::unordered_map<std::string, std::set<uint32_t>>
    actorIdByPrivateIndexedProperty;
  std::shared_ptr<spdlog::logger> logger;
  std::vector<std::shared_ptr<PartOneListener>> listeners;
  std::unordered_map<uint32_t, uint32_t> hosters;
  // SRP 04/12: atores guiados pelo servidor (SrpServerAi). Nenhum cliente hospeda.
  std::unordered_set<uint32_t> srpServerDriven;
  std::unordered_map<uint32_t, std::map<uint32_t, float>>
    activationChildsByActivationParent;
  std::vector<std::optional<std::chrono::system_clock::time_point>>
    lastMovUpdateByIdx;

  bool isPapyrusHotReloadEnabled = false;

  bool npcEnabled = false;
  std::unordered_map<std::string, NpcSettingsEntry> npcSettings;
  NpcSettingsEntry defaultSetting;
  bool enableConsoleCommandsForAll = false;

  bool disableVanillaScriptsInExterior = true;

  std::vector<uint32_t> bannedEspmCharacterRaceIds = {
    0x000e7713, 0x00012e82, 0x001052a3, 0x00088884, 0x0008883a, 0x00088846,
    0x00108272, 0x000a82b9, 0x0008883c, 0x00088794, 0x00088845, 0x0008883d,
    0x00088844, 0x00088840, 0x000a82ba,

    /* Playable races from ArgonianRace to WoodElfRace */
    0x00013740, 0x00013741, 0x00013742, 0x00013743, 0x00013744, 0x00013745,
    0x00013746, 0x00013747, 0x00013748, 0x00013749,

    /* Mannequin */
    0x0010760a
  };

  ConditionsEvaluatorSettings conditionsEvaluatorSettings;
  ConditionFunctionMap conditionFunctionMap;
  std::vector<GameModeEvent*> currentGameModeEventsStack;

private:
  bool ReleaseSrpNpcIndex(uint32_t idx);
  bool SrpNpcHasInterest(const MpActor& actor) const;
  // SRP 29/11: connected actors only. Built once per unload tick so interest
  // costs NPCs x players instead of NPCs x every loaded form.
  std::vector<const MpActor*> SrpNpcInterestObservers() const;
  bool SrpNpcHasInterest(const MpActor& actor,
                         const std::vector<const MpActor*>& observers) const;
  bool SrpNpcCanSuspend(const MpActor& actor);
  void ReleaseSrpNpcHost(uint32_t formId);
  std::string SrpNpcRegion(const FormDesc& location,const NiPoint3& pos) const;
  std::string SrpNpcSource(uint32_t formId,uint32_t baseId) const;
  bool AttachEspmRecord(const espm::CombineBrowser& br,
                        const espm::RecordHeader* record,
                        const espm::IdMapping& mapping,
                        std::stringstream* optionalOutTrace = nullptr);

  bool LoadForm(uint32_t formId,
                std::stringstream* optionalOutTrace = nullptr);
  void TickSaveStorage(const std::chrono::system_clock::time_point& now);
  void TickTimers(const std::chrono::system_clock::time_point& now);
  [[nodiscard]] bool NpcSourceFilesOverriden() const noexcept;
  [[nodiscard]] bool IsNpcAllowed(uint32_t refrId) const noexcept;
  [[nodiscard]] uint32_t GetFileIdx(uint32_t formId) const noexcept;
  [[nodiscard]] bool IsRelootForbidden(std::string type) const noexcept;

private:
  struct GridInfo
  {
    std::shared_ptr<GridImpl<MpObjectReference*>> grid =
      std::make_shared<GridImpl<MpObjectReference*>>();
    std::map<int16_t, std::map<int16_t, bool>> loadedChunks;
  };

  std::unordered_map<uint32_t, std::shared_ptr<MpForm>> forms;
  std::unordered_map<std::string, size_t> loadOrderMap;
  std::unordered_map<uint32_t, GridInfo> grids;
  std::unique_ptr<MakeID> formIdxManager;
  std::vector<MpObjectReference*> refrByIdxUnreliable;
  espm::Loader* espm = nullptr;
  FormCallbacksFactory formCallbacksFactory;
  std::unique_ptr<espm::CompressedFieldsCache> espmCache;

  struct Impl;
  std::shared_ptr<Impl> pImpl;
  Viet::Timer timerEffects, timerRegular;
  std::chrono::steady_clock::time_point worldStartTime;
};
