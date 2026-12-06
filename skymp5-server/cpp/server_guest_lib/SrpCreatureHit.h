#pragma once
// SRP 06/12: golpe da IA do servidor (lobo do /iaservidor, fauna 2A, chefe
// 2B, humanos 2C). Antes o gamemode tirava uma fracao fixa da vida direto em
// "percentages"; agora o native calcula a mordida pela regra do combate
// (srpCombatBalanceV1: dano da tabela por porte x armadura do alvo x forte x
// fator de nivel) e aplica na vida com o agressor como autor do golpe.
#include <cstdint>
#include <string>

class PartOne;

struct SrpCreatureHitResult
{
  bool applied = false;
  // "rule": regra do combate; "fraction": fracao fixa (sem a regra ou bicho
  // fora da tabela, igual ao gamemode de antes); "skip:<motivo>": nada mudou.
  std::string mode;
  float damage = 0.f;    // vida tirada (pontos)
  float maxHealth = 0.f; // vida maxima do alvo
  float before = 0.f;    // vida do alvo antes (0..1)
  float after = 0.f;     // vida do alvo depois (0..1)
};

// fallbackFraction: a fracao que o gamemode usava (0..1). Usada quando a regra
// esta desligada ou o agressor nao tem nivel na tabela (ex.: bandido).
SrpCreatureHitResult SrpCreatureHit(PartOne& partOne, uint32_t aggressorId,
                                    uint32_t targetId, bool powerAttack,
                                    float fallbackFraction);
