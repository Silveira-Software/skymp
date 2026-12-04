#pragma once
// SRP 04/12: criaturas guiadas pelo servidor (IA do servidor, protótipo).
// O gamemode decide posição/animação; o servidor manda o mesmo pacote de
// movimento/animação a TODOS os jogadores que veem o ator. Nenhum cliente
// hospeda um ator guiado: todos veem o bicho no mesmo lugar.
#include <array>
#include <cstdint>
#include <optional>
#include <string>

class PartOne;

struct SrpServerMoveData
{
  std::array<float, 3> pos{ 0, 0, 0 };
  std::array<float, 3> rot{ 0, 0, 0 };
  float direction = 0;
  float speed = 0;
  std::string runMode = "Standing";
  bool isInJumpState = false;
  bool isWeapDrawn = false;
  std::optional<float> healthPercentage; // vazio = a vida atual do ator
  std::optional<std::array<float, 3>> lookAt;
};

// Hoster sentinela: nenhum MpActor tem esse id.
constexpr uint32_t kSrpServerHoster = 0xFFFFFFFEu;

// Liga/desliga o controle pelo servidor. Ligar revoga o host atual (HostStop)
// e avisa os ouvintes que o ator é "hospedado por outro". Retorna false se o
// ator não existe ou é um jogador.
bool SrpServerDrive(PartOne& partOne, uint32_t formId, bool on);

// Move o ator guiado e repassa o movimento (não confiável, como o do host)
// a cada ouvinte com usuário. Retorna o número de jogadores que receberam,
// ou -1 se o ator não é guiado/não existe.
int SrpServerMove(PartOne& partOne, uint32_t formId,
                  const SrpServerMoveData& data);

// Evento de animação (ex.: "attackStart"), confiável, a cada ouvinte com
// usuário. Retorna o número de jogadores ou -1.
int SrpServerAnim(PartOne& partOne, uint32_t formId,
                  const std::string& animEventName);

bool SrpIsServerDriven(const PartOne& partOne, uint32_t formId);
