#pragma once
// SRP 05/12: navmesh do Skyrim no servidor (IA do servidor).
// Lê os registros NAVM (campo NVNM) dos .esm que o servidor já carrega e
// responde a "altura andável no ponto" e "caminho entre dois pontos" (A* nos
// triângulos + puxar o fio). Carrega por célula, só onde perguntam.
// Fase 2-base: descarrega as células longe (LRU, teto de triângulos e de
// memória, nunca perto de jogador ou de bicho do servidor), bloqueios
// (objetos do SRP e portas fechadas) e orçamento de custo por segundo.
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace espm {
class CombineBrowser;
}

struct SrpNavZResult
{
  float z = 0;
  uint32_t tri = 0;
  uint16_t flags = 0; // flags NVNM do triângulo (0x200 = água)
  bool water = false;
};

struct SrpNavPathResult
{
  // Do início (já no chão da navmesh) até o ponto alcançável mais perto do
  // destino. Vazio se o início não está em nenhuma navmesh carregável.
  std::vector<std::array<float, 3>> points;
  bool found = false;         // achou o triângulo de início
  bool complete = false;      // chegou ao triângulo do destino
  bool goalOnMesh = false;    // o destino estava sobre a navmesh
  uint32_t expanded = 0;      // triângulos abertos pelo A*
  bool budgetLimited = false; // o orçamento (enforce) cortou o limite
  bool goalBlocked = false;   // o destino cai num triângulo bloqueado
  bool goalWater = false;     // avoidWater e o destino cai na água
};

struct SrpNavLimits
{
  uint32_t maxTriangles = 800000;  // teto duro de triângulos carregados
  uint64_t maxBytes = 64ull << 20; // teto duro de memória (estimada)
  int keepRadiusCells = 2;         // células em volta de cada âncora
  float highWater = 0.90f;         // acima disto, descarrega...
  float lowWater = 0.75f;          // ...até ficar abaixo disto
};

struct SrpNavAnchor
{
  uint32_t worldOrCell = 0;
  float x = 0, y = 0;
};

struct SrpNavBudgetConfig
{
  double expandPerSec = 200000; // triângulos abertos pelo A* por segundo
  double msPerSec = 25;         // tempo de CPU da navmesh por segundo
  double burstSec = 0.25;       // quanto acumula (tamanho do balde)
  bool enforce = false;         // true: srpNavPath corta o limite no balde
};

struct SrpNavBudgetState
{
  SrpNavBudgetConfig cfg;
  double leftExpand = 0;
  double leftMs = 0;
  uint64_t usedExpandTotal = 0;
  double usedMsTotal = 0;
  uint64_t limitedPaths = 0; // caminhos cortados pelo orçamento
  uint64_t deniedPaths = 0;  // caminhos negados (balde vazio)
};

struct SrpNavStats
{
  bool indexed = false;
  uint32_t indexedMeshes = 0;
  uint32_t indexedCells = 0;
  double indexMs = 0;
  uint32_t loadedCells = 0;
  uint32_t loadedMeshes = 0;
  uint32_t triangles = 0;
  uint32_t vertices = 0;
  uint64_t bytes = 0;
  double loadMs = 0;
  uint32_t budgetHits = 0;
  uint32_t badMeshes = 0;
  uint32_t maxTriangles = 0;
  uint64_t zCalls = 0;
  uint64_t pathCalls = 0;
  uint64_t pathExpanded = 0;
  // fase 2-base
  uint64_t maxBytes = 0;
  uint64_t loadedCellsTotal = 0;  // cargas de célula desde o boot
  uint64_t unloadedCells = 0;     // descargas de célula desde o boot
  uint64_t unloadedTriangles = 0; // triângulos descarregados desde o boot
  uint32_t unloadPasses = 0;      // vezes que passou do teto e descarregou
  double unloadMs = 0;
  uint32_t protectedCells = 0;   // na última passada de descarga
  uint32_t anchors = 0;          // jogadores + bichos do servidor
  uint32_t blocks = 0;           // caixas de bloqueio ativas
  uint32_t blockedTriangles = 0; // triângulos carregados bloqueados
  uint32_t closedDoors = 0;      // portas marcadas fechadas
  uint32_t doorTriangles = 0;    // triângulos de porta carregados
};

class SrpNavMesh
{
public:
  struct RawTri
  {
    int16_t v[3];
    int16_t edge[3]; // vizinho no mesmo navmesh, ou índice do link externo
    uint16_t flags;  // bit k ligado: edge[k] é índice em links
  };
  struct RawLink
  {
    uint32_t meshFormId = 0; // id global
    uint16_t tri = 0;
  };
  struct RawDoor
  {
    uint16_t tri = 0;     // triângulo da porta (antes da porta)
    uint32_t doorRef = 0; // REFR da porta (id global)
  };

  // browser == nullptr: só malhas adicionadas por AddMesh (testes).
  explicit SrpNavMesh(const espm::CombineBrowser* browser,
                      uint32_t maxTriangles = 800000);
  ~SrpNavMesh();

  // Monta o índice célula -> NAVM (uma vez; ~centenas de ms).
  void EnsureIndex();

  // Altura andável em (x, y): o triângulo cuja altura fica mais perto de
  // zHint, até maxDz de distância. Carrega a célula se preciso.
  std::optional<SrpNavZResult> NavZ(uint32_t worldOrCell, float x, float y,
                                    float zHint, float maxDz = 512.f);

  // Ponto da navmesh mais perto de p (até radius no plano).
  std::optional<std::array<float, 3>> Nearest(uint32_t worldOrCell,
                                              const std::array<float, 3>& p,
                                              float radius);

  // avoidWater: triângulo de água (0x200, o fundo do rio/lago) vira
  // intransitável. Se o início já está na água, a regra não vale nesse
  // pedido (o caminho sai da água pelo custo 3x de sempre).
  SrpNavPathResult FindPath(uint32_t worldOrCell,
                            const std::array<float, 3>& from,
                            const std::array<float, 3>& to,
                            uint32_t maxExpand = 3000,
                            bool avoidWater = false);

  SrpNavStats GetStats() const;

  // --- fase 2-base ---
  void SetLimits(const SrpNavLimits& limits);
  SrpNavLimits GetLimits() const;

  // Âncoras (jogadores e bichos do servidor): a célula da âncora e as
  // keepRadiusCells em volta nunca são descarregadas. Troca a lista toda.
  void SetAnchors(const std::vector<SrpNavAnchor>& anchors);

  // Descarrega agora, se passou do teto (também roda no início de cada
  // NavZ/Nearest/FindPath). Devolve quantas células saíram.
  uint32_t Maintain();

  // A célula está carregada? (exterior: grade gx, gy; interior: 0, 0)
  bool IsCellLoaded(uint32_t worldOrCell, int16_t gx, int16_t gy) const;

  // Caixa (min/max) das navmeshes da célula; carrega se preciso.
  std::optional<std::pair<std::array<float, 3>, std::array<float, 3>>>
  CellBounds(uint32_t worldOrCell, int16_t gx, int16_t gy);

  // Portas listadas nas navmeshes da célula (carrega se preciso).
  std::vector<uint32_t> DoorsInCell(uint32_t worldOrCell, int16_t gx,
                                    int16_t gy);

  // Bloqueio: os triângulos sob a caixa ficam fora do A* (casas de
  // jogador, bancadas). Vale para células carregadas depois também.
  // Devolve o id (> 0) do bloqueio.
  uint32_t Block(uint32_t worldOrCell, const std::array<float, 3>& min,
                 const std::array<float, 3>& max);
  bool Unblock(uint32_t blockId);

  // Porta fechada = os triângulos de porta dela ficam fora do A*.
  // Devolve quantos triângulos carregados mudaram.
  uint32_t SetDoorClosed(uint32_t doorRef, bool closed);

  // Orçamento de custo (balde que enche por segundo).
  void SetBudget(const SrpNavBudgetConfig& cfg);
  SrpNavBudgetState GetBudget();
  // Testes: relógio em ms (negativo = relógio de verdade).
  void SetNowForTest(double ms);

  // Testes: põe uma malha pronta (ids de vértice locais) na célula.
  void AddMesh(uint32_t worldOrCell, bool exterior, int16_t gx, int16_t gy,
               uint32_t formId, const std::vector<std::array<float, 3>>& verts,
               const std::vector<RawTri>& tris,
               const std::vector<RawLink>& links,
               const std::vector<RawDoor>& doors = {});

private:
  struct Impl;
  std::unique_ptr<Impl> pImpl;
};
