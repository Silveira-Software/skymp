#include "SrpNavMesh.h"
#include "TestUtils.hpp"
#include "libespm/BrowserInfo.h"
#include "libespm/CombineBrowser.h"
#include "libespm/Loader.h"
#include "libespm/RecordHeaderAccess.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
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
               const std::function<bool(int, int)>& blocked, int16_t gx = 0,
               const std::vector<SrpNavMesh::RawDoor>& doors = {},
               const std::function<bool(int, int)>& water = nullptr)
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
      if (water && water(i, j)) {
        a.flags |= 0x200;
        b.flags |= 0x200;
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
  nav.AddMesh(world, true, gx, 0, formId, verts, tris, {}, doors);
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

// ---------------------------------------------------------------------------
// SRP 05/12 (fase 2-base): descarga, interiores, bloqueios, portas, orçamento
namespace {
int16_t TestCellOf(float v)
{
  return int16_t(std::floor(v / 4096.f));
}

// Células de interior com navmesh (formId da célula -> quantas NAVM).
std::map<uint32_t, int> InteriorNavCounts()
{
  auto& br = GetEspmLoader().GetBrowser();
  std::map<uint32_t, int> out;
  const auto perFile = br.GetRecordsByType("NAVM");
  for (size_t i = 0; i < perFile.size(); ++i) {
    const espm::BrowserInfo info(&br, uint8_t(i));
    for (const auto* rec : *perFile[i]) {
      espm::CompressedFieldsCache cache;
      espm::RecordHeaderAccess::IterateFields(
        rec,
        [&](const char* type, uint32_t size, const char* data) {
          if (std::memcmp(type, "NVNM", 4) != 0 || size < 16)
            return;
          uint32_t world, cell;
          std::memcpy(&world, data + 8, 4);
          std::memcpy(&cell, data + 12, 4);
          if (world != 0)
            return;
          const uint32_t id = info.ToGlobalId(cell);
          const auto look = br.LookupById(id);
          if (look.rec && look.rec->GetType() == "CELL")
            ++out[id];
        },
        cache);
    }
  }
  return out;
}
}

TEST_CASE("SrpNavMesh: LRU unload keeps anchors and recent cells (synthetic)",
          "[srp-nav]")
{
  SrpNavMesh nav(nullptr, 1000000);
  for (int16_t gx = 0; gx < 10; ++gx)
    BuildGrid(
      nav, 0x3c, 0x200 + gx, 10, 100.f, 0.f, gx * 4096.f,
      [](int, int) { return false; }, gx);
  REQUIRE(nav.GetStats().triangles == 2000);
  // usa as células em ordem (NavZ toca a célula e as vizinhas)
  for (int gx = 0; gx < 10; ++gx)
    REQUIRE(nav.NavZ(0x3c, gx * 4096.f + 500.f, 500.f, 0.f));
  REQUIRE(nav.NavZ(0x3c, 3 * 4096.f + 500.f, 500.f, 0.f)); // 3 = recente
  nav.SetAnchors({ { 0x3c, 7 * 4096.f + 500.f, 500.f } });
  SrpNavLimits l;
  l.maxTriangles = 1000; // alto 900, baixo 750
  l.keepRadiusCells = 0;
  nav.SetLimits(l);
  const uint32_t n = nav.Maintain();
  const auto st = nav.GetStats();
  REQUIRE(n == 7);
  REQUIRE(st.unloadedCells == 7);
  REQUIRE(st.unloadedTriangles == 1400);
  REQUIRE(st.triangles == 600);
  REQUIRE(st.loadedCells == 3);
  REQUIRE(st.unloadPasses == 1);
  REQUIRE(st.protectedCells == 1);
  REQUIRE(nav.IsCellLoaded(0x3c, 7, 0));  // âncora: nunca sai
  REQUIRE(nav.IsCellLoaded(0x3c, 3, 0));  // usada por último
  REQUIRE(!nav.IsCellLoaded(0x3c, 0, 0)); // mais antiga
  REQUIRE(!nav.IsCellLoaded(0x3c, 1, 0));
  // abaixo do teto: não descarrega mais
  REQUIRE(nav.Maintain() == 0);
  // o que ficou continua achando caminho
  const auto r = nav.FindPath(0x3c, { 3 * 4096.f + 50, 50, 0 },
                              { 3 * 4096.f + 950, 950, 0 }, 5000);
  REQUIRE(r.complete);
  // slot reaproveitado: malha nova entra no lugar de uma descarregada
  BuildGrid(
    nav, 0x3c, 0x300, 10, 100.f, 0.f, 20 * 4096.f,
    [](int, int) { return false; }, 20);
  REQUIRE(nav.GetStats().loadedMeshes == 4);
  REQUIRE(nav
            .FindPath(0x3c, { 20 * 4096.f + 50, 50, 0 },
                      { 20 * 4096.f + 950, 950, 0 }, 5000)
            .complete);
}

TEST_CASE("SrpNavMesh: real map walk stays under the cap and keeps anchors",
          "[srp-nav]")
{
  SrpNavMesh nav(&GetEspmLoader().GetBrowser());
  SrpNavLimits l;
  l.maxTriangles = 60000;
  l.keepRadiusCells = 1;
  nav.SetLimits(l);
  // âncora (um jogador) perto de Whiterun: o primeiro ponto com navmesh
  float ax = 0, ay = 0;
  for (int s = 0; s < 64 && ax == 0; ++s) {
    const float x = 3 * 4096.f + 512.f * (s % 8),
                y = -4 * 4096.f + 512.f * (s / 8);
    if (nav.NavZ(0x3c, x, y, 0.f, 1e6f)) {
      ax = x;
      ay = y;
    }
  }
  REQUIRE(ax != 0);
  nav.SetAnchors({ { 0x3c, ax, ay } });
  const int16_t acx = TestCellOf(ax), acy = TestCellOf(ay);
  REQUIRE(nav.IsCellLoaded(0x3c, acx, acy));

  uint32_t peak = 0;
  int hits = 0, asked = 0;
  const auto t0 = std::chrono::steady_clock::now();
  for (int cx = -30; cx <= 40; cx += 1)
    for (int cy = -20; cy <= 20; cy += 5) {
      ++asked;
      if (nav.NavZ(0x3c, cx * 4096.f + 2048.f, cy * 4096.f + 2048.f, 0.f,
                   1e6f))
        ++hits;
      const auto st = nav.GetStats();
      peak = std::max(peak, st.triangles);
      REQUIRE(nav.IsCellLoaded(0x3c, acx, acy));
    }
  const double ms = std::chrono::duration<double, std::milli>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  const auto st = nav.GetStats();
  std::cout << "[srp-nav] walk: " << asked << " points, hits " << hits
            << ", peak " << peak << " tris, now " << st.triangles << " tris / "
            << st.loadedCells << " cells / " << (st.bytes / 1024) << " KiB ("
            << (st.triangles ? st.bytes / st.triangles : 0)
            << " B/tri), loaded " << st.loadedCellsTotal << " unloaded "
            << st.unloadedCells << " in " << st.unloadPasses << " passes ("
            << st.unloadMs << " ms), protected " << st.protectedCells
            << ", total " << ms << " ms" << std::endl;
  REQUIRE(hits > 100);
  REQUIRE(st.unloadedCells > 50);
  REQUIRE(peak <= l.maxTriangles + 20000); // teto duro + no máximo 1 carga
  REQUIRE(st.badMeshes == 0);

  // depois de descarregar e recarregar: caminhos continuam no chão
  int complete = 0, tried = 0;
  for (int s = 0; s < 12; ++s) {
    const V3 a{ ax - 1500.f + 250.f * s, ay - 1200.f, 0.f };
    const V3 b{ ax + 1500.f - 250.f * s, ay + 1200.f, 0.f };
    auto za = nav.NavZ(0x3c, a[0], a[1], 0.f, 1e6f);
    auto zb = nav.NavZ(0x3c, b[0], b[1], 0.f, 1e6f);
    if (!za || !zb)
      continue;
    ++tried;
    const auto r =
      nav.FindPath(0x3c, { a[0], a[1], za->z }, { b[0], b[1], zb->z }, 3000);
    REQUIRE(r.found);
    if (r.complete)
      ++complete;
    for (const auto& p : r.points)
      REQUIRE(nav.NavZ(0x3c, p[0], p[1], p[2], 2.f));
  }
  std::cout << "[srp-nav] paths after unload: " << complete << "/" << tried
            << std::endl;
  REQUIRE(tried >= 4);
  REQUIRE(complete * 10 >= tried * 7);
}

TEST_CASE("SrpNavMesh: real interior navmesh (cell by formId)", "[srp-nav]")
{
  const auto counts = InteriorNavCounts();
  REQUIRE(counts.size() > 500);
  // 0x25 = NavMeshGenCellDUPLICATE001: 505 NAVM de ferramenta (vértices
  // 0xCCCCCCCC sem uso); ninguém anda nela. Interior de verdade: Dragonsreach
  // (0x165A3, vários andares).
  REQUIRE(counts.count(0x165A3));
  std::vector<std::pair<int, uint32_t>> byCount;
  for (const auto& [c, n] : counts)
    byCount.push_back({ n, c });
  std::sort(byCount.rbegin(), byCount.rend());
  std::cout << "[srp-nav] interior cells with navmesh: " << byCount.size()
            << ", most:";
  for (size_t i = 0; i < 6 && i < byCount.size(); ++i)
    std::cout << " " << std::hex << byCount[i].second << std::dec << "="
              << byCount[i].first;
  std::cout << std::endl;
  SrpNavMesh nav(&GetEspmLoader().GetBrowser());
  const uint32_t cell = 0x165A3;
  const int most = counts.at(cell);
  const auto bounds = nav.CellBounds(cell, 0, 0);
  REQUIRE(bounds);
  REQUIRE(nav.IsCellLoaded(cell, 0, 0));
  const auto [mn, mx] = *bounds;
  auto st = nav.GetStats();
  std::cout << "[srp-nav] interior " << std::hex << cell << std::dec << ": "
            << most << " navmesh records, " << st.loadedMeshes << " loaded, "
            << st.triangles << " tris, " << st.doorTriangles
            << " door tris, box " << mn[0] << "," << mn[1] << "," << mn[2]
            << " .. " << mx[0] << "," << mx[1] << "," << mx[2] << std::endl;
  REQUIRE(st.loadedMeshes >= 1);
  REQUIRE(st.badMeshes == 0);

  // pontos espalhados na caixa, levados para a navmesh mais perto
  std::vector<V3> pts;
  for (int i = 0; i <= 6; ++i)
    for (int j = 0; j <= 6; ++j) {
      const V3 q{ mn[0] + (mx[0] - mn[0]) * i / 6.f,
                  mn[1] + (mx[1] - mn[1]) * j / 6.f, (mn[2] + mx[2]) / 2.f };
      if (auto p = nav.Nearest(cell, q, 1500.f))
        pts.push_back(*p);
    }
  REQUIRE(pts.size() >= 10);
  // altura no ponto (a mesma célula, por formId)
  for (const auto& p : pts)
    REQUIRE(nav.NavZ(cell, p[0], p[1], p[2], 2.f));

  int complete = 0, tried = 0, longest = 0;
  for (size_t i = 0; i < pts.size(); ++i) {
    const auto& a = pts[i];
    const auto& b = pts[pts.size() - 1 - i];
    if (std::hypot(a[0] - b[0], a[1] - b[1]) < 500)
      continue;
    ++tried;
    const auto r = nav.FindPath(cell, a, b, 20000);
    REQUIRE(r.found);
    REQUIRE(r.points.size() >= 2);
    if (r.complete) {
      ++complete;
      longest = std::max(longest, int(std::hypot(a[0] - b[0], a[1] - b[1])));
    }
    for (const auto& p : r.points)
      REQUIRE(nav.NavZ(cell, p[0], p[1], p[2], 2.f));
  }
  std::cout << "[srp-nav] interior paths: " << complete << "/" << tried
            << " complete, longest " << longest << " u" << std::endl;
  REQUIRE(tried >= 5);
  REQUIRE(complete >= 1);
  REQUIRE(longest > 1000);

  // várias casas/cavernas: todas carregam sem malha ruim e acham caminho
  SrpNavMesh nav2(&GetEspmLoader().GetBrowser());
  int cellsOk = 0, cellsTried = 0, withDoors = 0;
  size_t k = 0;
  for (const auto& [c, n] : counts) {
    if (k++ % 40 != 0)
      continue;
    ++cellsTried;
    const auto b = nav2.CellBounds(c, 0, 0);
    if (!b)
      continue;
    if (!nav2.DoorsInCell(c, 0, 0).empty())
      ++withDoors;
    const V3 c0{ (b->first[0] + b->second[0]) / 2,
                 (b->first[1] + b->second[1]) / 2, b->first[2] };
    auto p = nav2.Nearest(c, c0, 4000.f);
    if (!p)
      continue;
    const auto r =
      nav2.FindPath(c, *p, { b->second[0], b->second[1], (*p)[2] }, 5000);
    if (r.found && r.points.size() >= 2)
      ++cellsOk;
  }
  st = nav2.GetStats();
  std::cout << "[srp-nav] interiors sampled: " << cellsOk << "/" << cellsTried
            << " ok, " << withDoors << " with doors, bad " << st.badMeshes
            << std::endl;
  REQUIRE(st.badMeshes == 0);
  REQUIRE(cellsOk * 10 >= cellsTried * 8);
}

TEST_CASE("SrpNavMesh: closed door blocks its triangles", "[srp-nav]")
{
  SrpNavMesh nav(nullptr);
  // grade 10x10; a coluna 5 inteira é "porta" (ref 0xD00)
  std::vector<SrpNavMesh::RawDoor> doors;
  for (int j = 0; j < 10; ++j)
    for (int h = 0; h < 2; ++h)
      doors.push_back({ uint16_t(2 * (j * 10 + 5) + h), 0xD00 });
  BuildGrid(
    nav, 0x3c, 0x100, 10, 100.f, 0.f, 0.f, [](int, int) { return false; }, 0,
    doors);
  REQUIRE(nav.GetStats().doorTriangles == 20);
  auto r = nav.FindPath(0x3c, { 50, 450, 0 }, { 950, 450, 0 }, 5000);
  REQUIRE(r.complete);
  REQUIRE(nav.SetDoorClosed(0xD00, true) == 20);
  REQUIRE(nav.GetStats().blockedTriangles == 20);
  REQUIRE(nav.GetStats().closedDoors == 1);
  r = nav.FindPath(0x3c, { 50, 450, 0 }, { 950, 450, 0 }, 5000);
  REQUIRE(r.found);
  REQUIRE(!r.complete);
  for (const auto& p : r.points)
    REQUIRE(p[0] <= 500.f + 1e-3f); // para antes da porta
  REQUIRE(nav.SetDoorClosed(0xD00, false) == 20);
  REQUIRE(nav.GetStats().blockedTriangles == 0);
  REQUIRE(nav.FindPath(0x3c, { 50, 450, 0 }, { 950, 450, 0 }, 5000).complete);

  // porta fechada antes de a malha carregar também vale
  REQUIRE(nav.SetDoorClosed(0xD01, true) == 0);
  std::vector<SrpNavMesh::RawDoor> doors2;
  for (auto d : doors) {
    d.doorRef = 0xD01;
    doors2.push_back(d);
  }
  BuildGrid(
    nav, 0x777, 0x101, 10, 100.f, 0.f, 0.f, [](int, int) { return false; }, 0,
    doors2);
  REQUIRE(
    !nav.FindPath(0x777, { 50, 450, 0 }, { 950, 450, 0 }, 5000).complete);
}

TEST_CASE("SrpNavMesh: block box removes triangles from paths", "[srp-nav]")
{
  SrpNavMesh nav(nullptr);
  BuildGrid(nav, 0x3c, 0x100, 10, 100.f, 0.f, 0.f,
            [](int, int) { return false; });
  auto r = nav.FindPath(0x3c, { 50, 450, 30 }, { 950, 450, 30 }, 5000);
  REQUIRE(r.complete);
  REQUIRE(r.points.size() == 2); // reta
  // "casa" nas colunas 4-5, linhas 0-7 (como a parede do primeiro teste)
  const uint32_t id = nav.Block(0x3c, { 400, -50, 0 }, { 600, 800, 300 });
  REQUIRE(id > 0);
  REQUIRE(nav.GetStats().blocks == 1);
  REQUIRE(nav.GetStats().blockedTriangles == 32);
  r = nav.FindPath(0x3c, { 50, 450, 30 }, { 950, 450, 30 }, 5000);
  REQUIRE(r.complete);
  bool overTop = false;
  for (const auto& p : r.points)
    if (p[1] >= 800.f - 1e-3f)
      overTop = true;
  REQUIRE(overTop); // deu a volta por cima
  for (size_t i = 0; i + 1 < r.points.size(); ++i) {
    // nenhum trecho atravessa a caixa
    for (int s = 0; s <= 20; ++s) {
      const float x =
        r.points[i][0] + (r.points[i + 1][0] - r.points[i][0]) * s / 20.f;
      const float y =
        r.points[i][1] + (r.points[i + 1][1] - r.points[i][1]) * s / 20.f;
      REQUIRE(!InRect(x, y, 400, 0, 600, 800));
    }
  }
  // destino dentro da caixa: vai até o mais perto, sem entrar
  r = nav.FindPath(0x3c, { 50, 450, 30 }, { 500, 450, 30 }, 5000);
  REQUIRE(r.goalBlocked);
  REQUIRE(!r.complete);
  REQUIRE(r.points.back()[0] <= 400.f + 1e-3f);

  // outra caixa sobreposta: tirar uma não libera a outra
  const uint32_t id2 = nav.Block(0x3c, { 400, 300, 0 }, { 600, 600, 300 });
  REQUIRE(nav.Unblock(id));
  REQUIRE(!nav.Unblock(id));
  REQUIRE(nav.GetStats().blockedTriangles == 12);
  REQUIRE(nav.Unblock(id2));
  REQUIRE(nav.GetStats().blockedTriangles == 0);
  r = nav.FindPath(0x3c, { 50, 450, 30 }, { 950, 450, 30 }, 5000);
  REQUIRE(r.points.size() == 2);

  // caixa em outro andar (z longe) não bloqueia
  nav.Block(0x3c, { 400, -50, 2000 }, { 600, 800, 2300 });
  REQUIRE(nav.GetStats().blockedTriangles == 0);

  // bloqueio antes da carga (navmesh real): vale quando a célula carrega
  SrpNavMesh real(&GetEspmLoader().GetBrowser());
  const float x = 3 * 4096.f + 2048.f, y = -4 * 4096.f + 2048.f;
  real.Block(0x3c, { x - 600, y - 600, -1e5f }, { x + 600, y + 600, 1e5f });
  REQUIRE(real.GetStats().blockedTriangles == 0); // nada carregado ainda
  real.NavZ(0x3c, x, y, 0.f, 1e6f);
  REQUIRE(real.GetStats().blockedTriangles > 0);
}

TEST_CASE("SrpNavMesh: cost budget bucket", "[srp-nav]")
{
  SrpNavMesh nav(nullptr);
  BuildGrid(nav, 0x3c, 0x100, 10, 100.f, 0.f, 0.f,
            [](int i, int j) { return (i == 4 || i == 5) && j <= 7; });
  nav.SetNowForTest(0);
  SrpNavBudgetConfig c;
  c.expandPerSec = 20;
  c.msPerSec = 1000;
  c.burstSec = 1;
  c.enforce = false;
  nav.SetBudget(c);
  // sem enforce: só conta
  auto r = nav.FindPath(0x3c, { 50, 450, 0 }, { 950, 450, 0 }, 5000);
  REQUIRE(r.complete);
  REQUIRE(!r.budgetLimited);
  auto b = nav.GetBudget();
  REQUIRE(b.usedExpandTotal == r.expanded);
  REQUIRE(b.leftExpand == Catch::Approx(20.0 - r.expanded));

  // com enforce: o balde corta o limite e depois nega
  c.enforce = true;
  nav.SetNowForTest(10000); // enche
  nav.SetBudget(c);
  REQUIRE(nav.GetBudget().leftExpand == Catch::Approx(20.0));
  r = nav.FindPath(0x3c, { 50, 450, 0 }, { 950, 450, 0 }, 5000);
  REQUIRE(r.budgetLimited);
  REQUIRE(r.found);
  REQUIRE(!r.complete);
  REQUIRE(r.expanded == 20);
  r = nav.FindPath(0x3c, { 50, 450, 0 }, { 950, 450, 0 }, 5000);
  REQUIRE(r.budgetLimited);
  REQUIRE(!r.found); // balde vazio
  REQUIRE(nav.GetBudget().deniedPaths == 1);
  nav.SetNowForTest(10500); // meio segundo: +10
  REQUIRE(nav.GetBudget().leftExpand == Catch::Approx(10.0));
  r = nav.FindPath(0x3c, { 50, 450, 0 }, { 950, 450, 0 }, 5000);
  REQUIRE(r.budgetLimited);
  REQUIRE(r.expanded == 10);
  // limite pedido menor que o balde: não corta
  nav.SetNowForTest(20000);
  r = nav.FindPath(0x3c, { 50, 450, 0 }, { 950, 450, 0 }, 10);
  REQUIRE(!r.budgetLimited);
  REQUIRE(r.expanded == 10);
  b = nav.GetBudget();
  REQUIRE(b.limitedPaths == 2);
  REQUIRE(b.leftExpand == Catch::Approx(10.0));
}

namespace {
long RssKiB()
{
  long pages = 0, rss = 0;
  if (FILE* f = std::fopen("/proc/self/statm", "r")) {
    if (std::fscanf(f, "%ld %ld", &pages, &rss) != 2)
      rss = 0;
    std::fclose(f);
  }
  return rss * 4;
}

struct WalkResult
{
  uint32_t peakTri = 0;
  uint64_t peakBytes = 0;
  double maxStepMs = 0, totalMs = 0;
  int hits = 0;
  long rssDeltaKiB = 0;
  SrpNavStats st;
};

// Um jogador anda por TODO o Tamriel em zigue-zague, célula por célula: cada
// pergunta carrega a célula nova, e a descarga tira as velhas.
WalkResult WalkTamriel(SrpNavMesh& nav, bool anchorFollows)
{
  WalkResult r;
  const long rss0 = RssKiB();
  const auto t0 = std::chrono::steady_clock::now();
  for (int cy = -50; cy <= 55; ++cy)
    for (int i = 0; i <= 120; ++i) {
      const int cx = (cy % 2) ? 60 - i : -60 + i;
      const float x = cx * 4096.f + 2048.f, y = cy * 4096.f + 2048.f;
      if (anchorFollows)
        nav.SetAnchors({ { 0x3c, x, y } });
      const auto s0 = std::chrono::steady_clock::now();
      if (nav.NavZ(0x3c, x, y, 0.f, 1e6f))
        ++r.hits;
      const double stepMs = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - s0)
                              .count();
      r.maxStepMs = std::max(r.maxStepMs, stepMs);
      const auto st = nav.GetStats();
      r.peakTri = std::max(r.peakTri, st.triangles);
      r.peakBytes = std::max(r.peakBytes, st.bytes);
    }
  r.totalMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - t0)
                .count();
  r.rssDeltaKiB = RssKiB() - rss0;
  r.st = nav.GetStats();
  return r;
}

void Print(const char* name, const WalkResult& r)
{
  std::cout << "[srp-nav-carga] " << name << ": hits " << r.hits << ", peak "
            << r.peakTri << " tris / " << (r.peakBytes >> 20) << " MiB, now "
            << r.st.triangles << " tris / " << r.st.loadedCells
            << " cells, loads " << r.st.loadedCellsTotal << " unloads "
            << r.st.unloadedCells << " in " << r.st.unloadPasses
            << " passes (" << r.st.unloadMs << " ms), refused "
            << r.st.budgetHits << ", worst step " << r.maxStepMs
            << " ms, total " << r.totalMs << " ms, RSS +"
            << (r.rssDeltaKiB >> 10) << " MiB" << std::endl;
}
}

TEST_CASE("SrpNavMesh: walking all of Tamriel stays under the default cap",
          "[srp-nav]")
{
  // teto padrão (800 mil triângulos / 64 MiB), âncora seguindo o jogador
  SrpNavMesh nav(&GetEspmLoader().GetBrowser());
  nav.EnsureIndex();
  const auto r = WalkTamriel(nav, true);
  Print("default cap, 1 player", r);
  REQUIRE(r.hits > 3000);
  REQUIRE(r.st.unloadedCells > 1000);
  REQUIRE(r.peakTri <= SrpNavLimits().maxTriangles + 20000);
  REQUIRE(r.peakBytes <= SrpNavLimits().maxBytes + (2u << 20));
  REQUIRE(r.st.budgetHits == 0);
  REQUIRE(r.st.badMeshes == 0);
}

TEST_CASE("SrpNavMesh: many server animals spread over Tamriel (measure)",
          "[.][srp-nav-carga]")
{
  // Mede quanto as âncoras (bichos do servidor) seguram, espalhadas pelo mapa.
  SrpNavMesh probe(&GetEspmLoader().GetBrowser(), 4000000);
  std::vector<std::array<float, 2>> ground;
  for (int cy = -50; cy <= 55; ++cy)
    for (int cx = -60; cx <= 60; ++cx) {
      const float x = cx * 4096.f + 2048.f, y = cy * 4096.f + 2048.f;
      if (probe.NavZ(0x3c, x, y, 0.f, 1e6f))
        ground.push_back({ x, y });
    }
  std::cout << "[srp-nav-carga] cells with ground: " << ground.size()
            << std::endl;
  {
    SrpNavMesh full(&GetEspmLoader().GetBrowser());
    SrpNavLimits l;
    l.maxTriangles = 3000000;
    l.maxBytes = 512ull << 20;
    full.SetLimits(l);
    full.EnsureIndex();
    Print("cap 3M (all of Tamriel)", WalkTamriel(full, false));
  }
  for (int keep : { 2, 1 })
    for (size_t n : { size_t(50), size_t(100), size_t(200), size_t(400) }) {
      SrpNavMesh nav(&GetEspmLoader().GetBrowser());
      SrpNavLimits l;
      l.keepRadiusCells = keep;
      nav.SetLimits(l);
      std::vector<SrpNavAnchor> anchors;
      for (size_t i = 0; i < n; ++i) {
        const auto& g = ground[(i * 7919) % ground.size()];
        anchors.push_back({ 0x3c, g[0], g[1] });
      }
      nav.SetAnchors(anchors);
      const auto t0 = std::chrono::steady_clock::now();
      int ok = 0;
      for (int round = 0; round < 3; ++round)
        for (const auto& a : anchors)
          for (int d = -1; d <= 1; ++d)
            if (nav.NavZ(0x3c, a.x + d * 4096.f, a.y, 0.f, 1e6f))
              ++ok;
      const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - t0)
                          .count();
      const auto st = nav.GetStats();
      std::cout << "[srp-nav-carga] " << n << " animals, keep " << keep
                << ": " << st.triangles << " tris / " << (st.bytes >> 20)
                << " MiB, protected " << st.protectedCells << " cells, refused "
                << st.budgetHits << ", answered " << ok << ", " << ms << " ms"
                << std::endl;
    }
}

TEST_CASE("SrpNavMesh: avoidWater keeps paths off the water bottom",
          "[srp-nav]")
{
  // faixa de água (0x200) na coluna 4, linhas 0-8; ponte seca na linha 9
  SrpNavMesh nav(nullptr);
  BuildGrid(
    nav, 0x3c, 0x100, 10, 100.f, 0.f, 0.f, [](int, int) { return false; }, 0,
    {}, [](int i, int j) { return i == 4 && j <= 8; });
  const auto dry = nav.NavZ(0x3c, 50, 450, 0);
  const auto wet = nav.NavZ(0x3c, 450, 450, 0);
  REQUIRE(dry);
  REQUIRE(wet);
  REQUIRE_FALSE(dry->water);
  REQUIRE(wet->water);
  REQUIRE((wet->flags & 0x200) != 0);

  // sem avoidWater: atravessa a faixa (custo 3x ainda compensa)
  auto r = nav.FindPath(0x3c, { 50, 450, 0 }, { 950, 450, 0 }, 5000);
  REQUIRE(r.complete);
  REQUIRE(r.points.size() == 2);
  // com avoidWater: dá a volta pela ponte, nenhum trecho passa na água
  r = nav.FindPath(0x3c, { 50, 450, 0 }, { 950, 450, 0 }, 5000, true);
  REQUIRE(r.complete);
  bool bridge = false;
  for (const auto& p : r.points)
    if (p[1] >= 900.f - 1e-3f)
      bridge = true;
  REQUIRE(bridge);
  for (size_t i = 0; i + 1 < r.points.size(); ++i)
    for (int s = 1; s < 20; ++s) {
      const float x =
        r.points[i][0] + (r.points[i + 1][0] - r.points[i][0]) * s / 20.f;
      const float y =
        r.points[i][1] + (r.points[i + 1][1] - r.points[i][1]) * s / 20.f;
      REQUIRE(!InRect(x, y, 400, 0, 500, 900));
    }
  // destino na água: vai até a margem, sem entrar
  r = nav.FindPath(0x3c, { 50, 450, 0 }, { 450, 450, 0 }, 5000, true);
  REQUIRE(r.goalWater);
  REQUIRE(!r.complete);
  REQUIRE(r.points.back()[0] <= 400.f + 1e-3f);
  // começou na água: a regra não vale, ele sai
  r = nav.FindPath(0x3c, { 450, 450, 0 }, { 950, 450, 0 }, 5000, true);
  REQUIRE(r.complete);
  // sem ponte nenhuma: com avoidWater não chega, sem ela chega
  SrpNavMesh lake(nullptr);
  BuildGrid(
    lake, 0x3c, 0x100, 10, 100.f, 0.f, 0.f, [](int, int) { return false; },
    0, {}, [](int i, int) { return i == 4; });
  REQUIRE(lake.FindPath(0x3c, { 50, 450, 0 }, { 950, 450, 0 }, 5000).complete);
  REQUIRE_FALSE(
    lake.FindPath(0x3c, { 50, 450, 0 }, { 950, 450, 0 }, 5000, true)
      .complete);

  // água de verdade: fundo do mar perto de Solitude (células -21..-19,
  // 20..22), como o coelho da 2A
  SrpNavMesh real(&GetEspmLoader().GetBrowser());
  int water = 0, ground = 0;
  for (int cx = -21; cx <= -19; ++cx)
    for (int cy = 20; cy <= 22; ++cy)
      for (int s = 0; s < 64; ++s) {
        const float x = cx * 4096.f + 256.f + 512.f * (s % 8);
        const float y = cy * 4096.f + 256.f + 512.f * (s / 8);
        if (auto z = real.NavZ(0x3c, x, y, -14400.f, 1e6f)) {
          ++ground;
          if (z->water)
            ++water;
        }
      }
  std::cout << "[srp-nav] Solitude sea: " << water << " water / " << ground
            << " points" << std::endl;
  REQUIRE(water > 0);
}

TEST_CASE("SrpNavMesh: other worlds and an interior by cell id (measure)",
          "[.][srp-nav-mundos]")
{
  SrpNavMesh nav(&GetEspmLoader().GetBrowser(), 4000000);
  nav.EnsureIndex();
  struct W { uint32_t id; const char* name; };
  const W worlds[] = { { 0x1ee62, "Blackreach" },
                       { 0x2ee41, "Sovngarde" },
                       { 0x02001408, "SoulCairn (Dawnguard)" },
                       { 0x04000800, "Solstheim (Dragonborn)" },
                       { 0x0401c0b2, "Apocrypha (Dragonborn)" } };
  for (const auto& w : worlds) {
    std::vector<std::array<float, 3>> hits;
    for (int cx = -64; cx <= 64; ++cx)
      for (int cy = -64; cy <= 64; ++cy)
        if (auto z = nav.NavZ(w.id, cx * 4096.f + 2048.f, cy * 4096.f + 2048.f,
                              0.f, 1e6f))
          hits.push_back({ cx * 4096.f + 2048.f, cy * 4096.f + 2048.f, z->z });
    int complete = 0, tried = 0;
    for (size_t i = 0; i + 1 < hits.size() && tried < 20; i += 7) {
      const auto& a = hits[i];
      const auto& b = hits[i + 1];
      if (std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) > 9000)
        continue;
      ++tried;
      if (nav.FindPath(w.id, a, b, 8000).complete)
        ++complete;
    }
    std::cout << "[srp-nav-mundos] " << w.name << " " << std::hex << w.id
              << std::dec << ": " << hits.size() << " cells with ground, paths "
              << complete << "/" << tried << std::endl;
  }
  for (uint32_t cell : { 0x3e908u, 0x165a3u }) {
    const auto box = nav.CellBounds(cell, 0, 0);
    int hits = 0;
    if (box)
      for (int i = 0; i < 20; ++i)
        for (int j = 0; j < 20; ++j) {
          const float x = box->first[0] + (box->second[0] - box->first[0]) * (i + 0.5f) / 20.f;
          const float y = box->first[1] + (box->second[1] - box->first[1]) * (j + 0.5f) / 20.f;
          if (nav.NavZ(cell, x, y, box->first[2], 1e6f))
            ++hits;
        }
    std::cout << "[srp-nav-mundos] interior " << std::hex << cell << std::dec
              << ": " << (box ? "navmesh" : "SEM navmesh") << ", " << hits
              << "/400 points" << std::endl;
  }
}
