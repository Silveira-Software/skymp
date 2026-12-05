#include "SrpNavMesh.h"
#include "TestUtils.hpp"
#include "libespm/Loader.h"
#include <chrono>
#include <cmath>
#include <functional>
#include <iostream>
#include <map>

extern espm::Loader& GetEspmLoader();

// SRP 05/12: navmesh do servidor (IA do servidor, fase 1).
namespace {
using V3 = std::array<float, 3>;
using RawTri = SrpNavMesh::RawTri;

// Grade de quadrados de `step` unidades em z; quadrados com blocked(i, j)
// ficam de fora (parede). Metade dos triângulos em sentido horário, para
// testar os dois sentidos.
void BuildGrid(SrpNavMesh& nav, uint32_t world, uint32_t formId, int n,
               float step, float z, float x0,
               const std::function<bool(int, int)>& blocked)
{
  std::vector<V3> verts;
  for (int j = 0; j <= n; ++j)
    for (int i = 0; i <= n; ++i)
      verts.push_back({ x0 + i * step, j * step, z });
  auto vid = [&](int i, int j) { return int16_t(j * (n + 1) + i); };
  std::vector<RawTri> tris;
  for (int j = 0; j < n; ++j)
    for (int i = 0; i < n; ++i) {
      if (blocked(i, j))
        continue;
      const bool cw = (i + j) % 2;
      RawTri a{ { vid(i, j), vid(i + 1, j), vid(i + 1, j + 1) },
                { -1, -1, -1 },
                0 };
      RawTri b{ { vid(i, j), vid(i + 1, j + 1), vid(i, j + 1) },
                { -1, -1, -1 },
                0 };
      if (cw) {
        std::swap(a.v[1], a.v[2]);
        std::swap(b.v[1], b.v[2]);
      }
      tris.push_back(a);
      tris.push_back(b);
    }
  std::map<std::pair<int, int>, std::pair<int, int>> edges;
  for (int t = 0; t < int(tris.size()); ++t)
    for (int k = 0; k < 3; ++k) {
      int a = tris[t].v[k], b = tris[t].v[(k + 1) % 3];
      auto key = std::make_pair(std::min(a, b), std::max(a, b));
      auto it = edges.find(key);
      if (it == edges.end()) {
        edges[key] = { t, k };
      } else {
        tris[t].edge[k] = int16_t(it->second.first);
        tris[it->second.first].edge[it->second.second] = int16_t(t);
      }
    }
  nav.AddMesh(world, true, 0, 0, formId, verts, tris, {});
}

bool InRect(float x, float y, float x0, float y0, float x1, float y1)
{
  return x > x0 && x < x1 && y > y0 && y < y1;
}
}

TEST_CASE("SrpNavMesh: path goes around a wall (both windings)", "[srp-nav]")
{
  SrpNavMesh nav(nullptr);
  // 10x10 quadrados de 100 u; parede nas colunas 4-5, linhas 0-7 (vão em
  // cima, linhas 8-9).
  BuildGrid(nav, 0x3c, 0x100, 10, 100.f, 0.f, 0.f,
            [](int i, int j) { return (i == 4 || i == 5) && j <= 7; });

  const auto r = nav.FindPath(0x3c, { 50, 450, 30 }, { 950, 450, -20 }, 5000);
  REQUIRE(r.found);
  REQUIRE(r.complete);
  REQUIRE(r.goalOnMesh);
  REQUIRE(r.points.size() >= 4);
  REQUIRE(std::fabs(r.points.front()[0] - 50) < 1e-3);
  REQUIRE(std::fabs(r.points.front()[2]) < 1e-3); // chão, não o z pedido
  REQUIRE(std::fabs(r.points.back()[0] - 950) < 1e-3);
  // nenhum trecho do caminho entra na parede
  for (size_t i = 0; i + 1 < r.points.size(); ++i) {
    const auto& a = r.points[i];
    const auto& b = r.points[i + 1];
    for (int s = 0; s <= 50; ++s) {
      const float x = a[0] + (b[0] - a[0]) * s / 50.f;
      const float y = a[1] + (b[1] - a[1]) * s / 50.f;
      INFO("ponto " << x << "," << y);
      REQUIRE(!InRect(x, y, 401, -1, 599, 799));
    }
  }
  // puxar o fio: as quinas ficam nas pontas da parede (y = 800)
  bool cornerAtTop = false;
  for (const auto& p : r.points)
    if (std::fabs(p[1] - 800) < 1e-3)
      cornerAtTop = true;
  REQUIRE(cornerAtTop);
  // caminho curto: não passa de 1,25x o contorno ideal
  float len = 0;
  for (size_t i = 0; i + 1 < r.points.size(); ++i)
    len += std::hypot(r.points[i + 1][0] - r.points[i][0],
                      r.points[i + 1][1] - r.points[i][1]);
  const float ideal = std::hypot(350.f, 350.f) * 2 + 200.f;
  REQUIRE(len <= ideal * 1.05f);
  REQUIRE(len >= ideal * 0.99f);
}

TEST_CASE("SrpNavMesh: unreachable goal returns the closest reachable point",
          "[srp-nav]")
{
  SrpNavMesh nav(nullptr);
  // parede inteira: o lado direito não tem ligação com o esquerdo
  BuildGrid(nav, 0x3c, 0x100, 10, 100.f, 0.f, 0.f,
            [](int i, int) { return i == 4 || i == 5; });
  const auto r = nav.FindPath(0x3c, { 50, 450, 0 }, { 950, 450, 0 }, 5000);
  REQUIRE(r.found);
  REQUIRE(!r.complete);
  REQUIRE(r.points.size() >= 2);
  REQUIRE(r.points.back()[0] <= 400.f + 1e-3);
  REQUIRE(r.points.back()[0] >= 399.f);

  // destino fora da navmesh (pedra sem navmesh): vai até a borda mais perto
  const auto r2 = nav.FindPath(0x3c, { 50, 450, 0 }, { 470, 450, 0 }, 5000);
  REQUIRE(r2.found);
  REQUIRE(!r2.goalOnMesh);
  REQUIRE(std::fabs(r2.points.back()[0] - 400) < 1e-2);

  // início fora de qualquer navmesh: nada
  const auto r3 = nav.FindPath(0x3c, { 9000, 9000, 0 }, { 50, 50, 0 }, 5000);
  REQUIRE(!r3.found);
  REQUIRE(r3.points.empty());

  // limite de custo: com 3 triângulos abertos não chega, mas volta parcial
  const auto r4 = nav.FindPath(0x3c, { 50, 50, 0 }, { 350, 950, 0 }, 3);
  REQUIRE(r4.found);
  REQUIRE(!r4.complete);
  REQUIRE(r4.expanded == 3);
}

TEST_CASE("SrpNavMesh: NavZ picks the floor closest to the hint (bridge)",
          "[srp-nav]")
{
  SrpNavMesh nav(nullptr);
  BuildGrid(nav, 0x3c, 0x100, 10, 100.f, 0.f, 0.f,
            [](int, int) { return false; });
  // ponte a z=300 sobre x 400..600
  BuildGrid(nav, 0x3c, 0x101, 2, 100.f, 300.f, 400.f,
            [](int, int) { return false; });
  auto z0 = nav.NavZ(0x3c, 450, 150, 10);
  REQUIRE(z0);
  REQUIRE(std::fabs(z0->z - 0) < 1e-3);
  auto z1 = nav.NavZ(0x3c, 450, 150, 280);
  REQUIRE(z1);
  REQUIRE(std::fabs(z1->z - 300) < 1e-3);
  auto z2 = nav.NavZ(0x3c, 100, 150, 300);
  REQUIRE(z2);
  REQUIRE(std::fabs(z2->z - 0) < 1e-3);
  REQUIRE(!nav.NavZ(0x3c, 100, 150, 900)); // longe demais do palpite
  REQUIRE(!nav.NavZ(0x3c, 5000, 5000, 0)); // sem navmesh
  REQUIRE(!nav.NavZ(0x1234, 450, 150, 0)); // outro mundo
  REQUIRE(nav.GetStats().zCalls == 6);
}

TEST_CASE("SrpNavMesh: real Skyrim navmesh around Whiterun", "[srp-nav]")
{
  SrpNavMesh nav(&GetEspmLoader().GetBrowser(), 2000000);
  nav.EnsureIndex();
  auto st = nav.GetStats();
  std::cout << "[srp-nav] index: " << st.indexedMeshes << " navmeshes, "
            << st.indexedCells << " cells, " << st.indexMs << " ms, bad "
            << st.badMeshes << std::endl;
  REQUIRE(st.indexedMeshes > 15000);
  REQUIRE(st.badMeshes == 0);

  // região do mapa de altura de hoje (células x -2..12, y -10..4)
  std::vector<V3> hits;
  const auto t0 = std::chrono::steady_clock::now();
  for (int cx = -2; cx <= 12; ++cx)
    for (int cy = -10; cy <= 4; ++cy)
      for (int s = 0; s < 4; ++s) {
        const float x = cx * 4096.f + 512.f + 1024.f * s;
        const float y = cy * 4096.f + 2048.f;
        // altura ignorada: maxDz enorme
        if (auto z = nav.NavZ(0x3c, x, y, 0.f, 1e6f))
          hits.push_back({ x, y, z->z });
      }
  const double regionMs = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - t0)
                            .count();
  st = nav.GetStats();
  std::cout << "[srp-nav] Whiterun region: " << st.loadedCells << " cells, "
            << st.loadedMeshes << " meshes, " << st.triangles << " triangles, "
            << st.vertices << " vertices, " << (st.bytes / 1024)
            << " KiB, load " << st.loadMs << " ms (total " << regionMs
            << " ms), hits " << hits.size() << "/900" << std::endl;
  REQUIRE(hits.size() > 300);
  REQUIRE(st.budgetHits == 0);

  // caminhos entre pontos vizinhos (~1000-4000 u): todo ponto fica no chão
  int complete = 0, tried = 0;
  double pathMs = 0;
  uint64_t expanded = 0;
  for (size_t i = 0; i + 1 < hits.size() && tried < 60; i += 3) {
    const auto& a = hits[i];
    const auto& b = hits[i + 1];
    if (std::hypot(a[0] - b[0], a[1] - b[1]) > 4500)
      continue;
    ++tried;
    const auto p0 = std::chrono::steady_clock::now();
    const auto r = nav.FindPath(0x3c, a, b, 3000);
    pathMs += std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - p0)
                .count();
    expanded += r.expanded;
    REQUIRE(r.found);
    REQUIRE(r.points.size() >= 2);
    if (r.complete)
      ++complete;
    for (const auto& p : r.points) {
      auto z = nav.NavZ(0x3c, p[0], p[1], p[2], 2.f);
      INFO("ponto " << p[0] << "," << p[1] << "," << p[2]);
      REQUIRE(z);
    }
  }
  std::cout << "[srp-nav] paths: " << complete << "/" << tried << " complete, "
            << expanded << " expanded, " << (tried ? pathMs / tried : 0)
            << " ms/path" << std::endl;
  REQUIRE(tried >= 20);
  REQUIRE(complete * 10 >= tried * 7);
}

TEST_CASE("SrpNavMesh: triangle budget refuses new cells", "[srp-nav]")
{
  SrpNavMesh nav(&GetEspmLoader().GetBrowser(), 1);
  int hits = 0;
  for (int cx = 2; cx <= 6; ++cx)
    if (nav.NavZ(0x3c, cx * 4096.f + 2048.f, -2048.f, 0.f, 1e6f))
      ++hits;
  const auto st = nav.GetStats();
  REQUIRE(st.budgetHits > 0);
  REQUIRE(st.loadedMeshes <= 8);
  REQUIRE(hits <= 2);
}
