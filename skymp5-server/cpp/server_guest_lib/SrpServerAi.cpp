#include "SrpServerAi.h"

#include "AnimationData.h"
#include "MpActor.h"
#include "PartOne.h"
#include "WorldState.h"
#include "../messages/UpdateAnimationMessage.h"
#include "../messages/UpdateMovementMessage.h"

#include <unordered_map>

namespace {
MpActor* FindActor(PartOne& partOne, uint32_t formId)
{
  const auto& form = partOne.worldState.LookupFormByIdNoLoad(formId);
  return form ? form->AsActor() : nullptr;
}

bool IsPlayer(PartOne& partOne, MpActor* actor)
{
  return partOne.serverState.UserByActor(actor) != Networking::InvalidUserId;
}

// Manda a cada ouvinte que é um jogador conectado (o mesmo alvo do
// ActionListener::SendToNeighbours). Retorna quantos receberam.
int SendToListeners(PartOne& partOne, MpActor& actor,
                    const IMessageBase& msg, bool reliable)
{
  int n = 0;
  // cópia: um envio não pode invalidar o laço
  const std::vector<MpActor*> listeners = actor.GetActorListeners();
  for (auto* listener : listeners) {
    if (!listener || listener == &actor)
      continue;
    if (partOne.serverState.UserByActor(listener) ==
        Networking::InvalidUserId)
      continue;
    listener->GetActorToSendTo().SendToUser(msg, reliable);
    ++n;
  }
  return n;
}

std::unordered_map<uint32_t, uint32_t>& AnimCounters()
{
  static std::unordered_map<uint32_t, uint32_t> counters;
  return counters;
}
}

bool SrpIsServerDriven(const PartOne& partOne, uint32_t formId)
{
  return partOne.worldState.srpServerDriven.count(formId) > 0;
}

bool SrpServerDrive(PartOne& partOne, uint32_t formId, bool on)
{
  auto& ws = partOne.worldState;
  auto* actor = FindActor(partOne, formId);
  if (!actor) {
    ws.srpServerDriven.erase(formId); // ator sumiu: nada fica pendurado
    AnimCounters().erase(formId);
    return false;
  }
  if (IsPlayer(partOne, actor))
    return false;
  if (!on) {
    if (ws.srpServerDriven.erase(formId)) {
      AnimCounters().erase(formId);
      // os clientes voltam a poder hospedar (ator coberto pela trava
      // continua "hospedado pelo servidor")
      actor->UpdateHoster(ws.IsSrpNoClientHost(*actor) ? kSrpServerHoster
                                                       : 0);
    }
    return true;
  }
  // Revoga o host atual antes de marcar: movimento velho dele é recusado
  // (SendToNeighbours exige estar em hosters).
  const auto h = ws.hosters.find(formId);
  if (h != ws.hosters.end()) {
    const uint32_t owner = h->second;
    ws.hosters.erase(h);
    if (auto* ownerActor = FindActor(partOne, owner)) {
      const auto uid = partOne.serverState.UserByActor(ownerActor);
      if (uid != Networking::InvalidUserId)
        partOne.SendHostStop(uid, *actor);
    }
  }
  ws.srpServerDriven.insert(formId);
  actor->UpdateHoster(kSrpServerHoster); // todos: "hospedado por outro"
  return true;
}

int SrpServerMove(PartOne& partOne, uint32_t formId,
                  const SrpServerMoveData& data)
{
  if (!SrpIsServerDriven(partOne, formId))
    return -1;
  auto* actor = FindActor(partOne, formId);
  if (!actor)
    return -1;

  actor->SetPos(NiPoint3{ data.pos[0], data.pos[1], data.pos[2] },
                SetPosMode::CalledByUpdateMovement);
  actor->SetAngle(NiPoint3{ data.rot[0], data.rot[1], data.rot[2] },
                  SetAngleMode::CalledByUpdateMovement);
  actor->SetAnimationVariableBool(
    AnimationVariableBool::kVariable_bInJumpState, data.isInJumpState);
  actor->SetAnimationVariableBool(
    AnimationVariableBool::kVariable__skymp_isWeapDrawn, data.isWeapDrawn);
  if (data.runMode != "Standing")
    actor->SetLastAnimEvent(std::nullopt);

  // SetPos pode disparar callbacks; confere de novo.
  actor = FindActor(partOne, formId);
  if (!actor)
    return -1;

  UpdateMovementMessage msg;
  msg.idx = actor->GetIdx();
  msg.data.worldOrCell =
    actor->GetCellOrWorld().ToFormId(partOne.worldState.espmFiles);
  msg.data.pos = data.pos;
  msg.data.rot = data.rot;
  msg.data.direction = data.direction;
  msg.data.speed = data.speed;
  msg.data.runMode = data.runMode;
  msg.data.isInJumpState = data.isInJumpState;
  msg.data.isWeapDrawn = data.isWeapDrawn;
  msg.data.isDead = actor->IsDead();
  msg.data.healthPercentage = data.healthPercentage.value_or(
    actor->GetChangeForm().actorValues.healthPercentage);
  msg.data.lookAt = data.lookAt;

  auto& last = partOne.worldState.lastMovUpdateByIdx;
  if (last.size() <= msg.idx)
    last.resize(static_cast<size_t>(msg.idx) + 1);
  last[msg.idx] = std::chrono::system_clock::now();

  return SendToListeners(partOne, *actor, msg, false);
}

int SrpServerAnim(PartOne& partOne, uint32_t formId,
                  const std::string& animEventName)
{
  if (!SrpIsServerDriven(partOne, formId) || animEventName.empty())
    return -1;
  auto* actor = FindActor(partOne, formId);
  if (!actor)
    return -1;
  UpdateAnimationMessage msg;
  msg.idx = actor->GetIdx();
  msg.data.animEventName = animEventName;
  msg.data.numChanges = ++AnimCounters()[formId];
  actor->SetLastAnimEvent(msg.data);
  return SendToListeners(partOne, *actor, msg, true);
}
