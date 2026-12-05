#pragma once
// SRP 05/12: navmesh do Skyrim no servidor (IA do servidor, fase 1).
// Lê os registros NAVM (campo NVNM) dos .esm que o servidor já carrega e
// responde a "altura andável no ponto" e "caminho entre dois pontos" (A* nos
// triângulos + puxar o fio). Carrega por célula, só onde perguntam, com um
// teto de triângulos (sem navmesh carregada = o gamemode volta ao que fazia).
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace espm {
class CombineBrowser;
}

struct SrpNavZResult
{
  float z = 0;
  uint32_t tri = 0;
};

struct SrpNavPathResult
{
  // Do início (já no chão da navmesh) até o ponto alcançável mais perto do
  // destino. Vazio se o início não está em nenhuma navmesh carregável.
  std::vector<std::array<float, 3>> points;
  bool found = false;      // achou o triângulo de início
  bool complete = false;   // chegou ao triângulo do destino
  bool goalOnMesh = false; // o destino estava sobre a navmesh
  uint32_t expanded = 0;   // triângulos abertos pelo A*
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

  SrpNavPathResult FindPath(uint32_t worldOrCell,
                            const std::array<float, 3>& from,
                            const std::array<float, 3>& to,
                            uint32_t maxExpand = 3000);

  SrpNavStats GetStats() const;

  // Testes: põe uma malha pronta (ids de vértice locais) na célula.
  void AddMesh(uint32_t worldOrCell, bool exterior, int16_t gx, int16_t gy,
               uint32_t formId, const std::vector<std::array<float, 3>>& verts,
               const std::vector<RawTri>& tris,
               const std::vector<RawLink>& links);

private:
  struct Impl;
  std::unique_ptr<Impl> pImpl;
};
