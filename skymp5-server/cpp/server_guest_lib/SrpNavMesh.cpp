#include "SrpNavMesh.h"

#include "libespm/BrowserInfo.h"
#include "libespm/CombineBrowser.h"
#include "libespm/RecordFlags.h"
#include "libespm/RecordHeaderAccess.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace {
constexpr float kCell = 4096.f;
constexpr float kBucket = 512.f;
constexpr uint16_t kFlagWater = 0x0200;
constexpr uint32_t kNoTri = std::numeric_limits<uint32_t>::max();
constexpr uint32_t kMaxSlots = 65536; // id do triângulo = slot << 16 | local
constexpr uint32_t kMaxLocal = 65536;
constexpr uint8_t kBlkBox = 1;  // sob uma caixa de bloqueio
constexpr uint8_t kBlkDoor = 2; // triângulo de porta fechada
using V3 = std::array<float, 3>;

uint64_t CellKey(uint32_t w, int16_t gx, int16_t gy)
{
  return (uint64_t(w) << 32) | (uint64_t(uint16_t(gx)) << 16) |
    uint64_t(uint16_t(gy));
}

uint64_t BucketKey(int32_t bx, int32_t by)
{
  return (uint64_t(uint32_t(bx)) << 32) | uint64_t(uint32_t(by));
}

int32_t BucketOf(float v)
{
  return int32_t(std::floor(v / kBucket));
}

int16_t CellOf(float v)
{
  const float c = std::floor(v / kCell);
  return int16_t(std::clamp(c, -32000.f, 32000.f));
}

float Cross2(float ax, float ay, float bx, float by)
{
  return ax * by - ay * bx;
}

// Mononen: área com sinal trocado (positivo = c à direita de a->b).
float TriArea2(const V3& a, const V3& b, const V3& c)
{
  return -Cross2(b[0] - a[0], b[1] - a[1], c[0] - a[0], c[1] - a[1]);
}

bool VEqual(const V3& a, const V3& b)
{
  const float dx = a[0] - b[0], dy = a[1] - b[1];
  return dx * dx + dy * dy < 1e-4f;
}

float Dist3(const V3& a, const V3& b)
{
  const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

template <class T>
T ReadAt(const char* data, uint32_t size, uint64_t off)
{
  if (off + sizeof(T) > size)
    throw std::runtime_error("navmesh: truncated NVNM");
  T v;
  std::memcpy(&v, data + off, sizeof(T));
  return v;
}

double MsSince(std::chrono::steady_clock::time_point t0)
{
  return std::chrono::duration<double, std::milli>(
           std::chrono::steady_clock::now() - t0)
    .count();
}

// Varre os campos do NAVM e chama f(data, size) no NVNM.
void ForNvnm(const espm::RecordHeader* rec,
             const std::function<void(const char*, uint32_t)>& f)
{
  espm::CompressedFieldsCache cache; // local: não engorda o cache do servidor
  bool done = false;
  espm::RecordHeaderAccess::IterateFields(
    rec,
    [&](const char* type, uint32_t size, const char* data) {
      if (done || std::memcmp(type, "NVNM", 4) != 0)
        return;
      done = true;
      f(data, size);
    },
    cache);
}
}

struct SrpNavMesh::Impl
{
  struct RecRef
  {
    const espm::RecordHeader* rec = nullptr;
    uint8_t fileIdx = 0;
    uint32_t formId = 0;
  };
  struct Tri
  {
    uint16_t v[3]; // vértice local da malha
    int32_t nb[3]; // >=0 triângulo local; -1 nada; <=-2 link -(nb+2)
    uint16_t flags;
    uint8_t blk; // kBlkBox | kBlkDoor
  };
  // Uma navmesh carregada. Fica num "slot"; ao descarregar, o slot volta
  // para a lista livre. Nada guarda id de triângulo de outra malha (os links
  // são resolvidos pelo formId a cada uso), então descarregar é seguro.
  struct Mesh
  {
    bool live = false;
    uint32_t formId = 0;
    uint32_t world = 0;
    uint64_t cell = 0;
    uint64_t lastUse = 0;
    std::vector<V3> verts;
    std::vector<Tri> tris;
    std::vector<RawLink> links;
    std::vector<RawDoor> doors;
    std::vector<uint64_t> bucketKeys;
    uint32_t bucketEntries = 0;
    V3 bmin{ 0, 0, 0 }, bmax{ 0, 0, 0 };
    uint64_t bytes = 0;
    uint32_t blocked = 0;
    uint32_t doorTris = 0;
  };
  struct Cell
  {
    std::vector<uint32_t> slots;
    uint64_t lastUse = 0;
  };
  struct World
  {
    bool exterior = true;
    std::unordered_map<uint64_t, std::vector<uint32_t>> buckets;
  };
  struct Hit
  {
    V3 p;
    uint32_t tri = kNoTri;
  };
  struct Box
  {
    uint32_t id = 0;
    uint32_t world = 0;
    V3 mn{ 0, 0, 0 }, mx{ 0, 0, 0 };
  };

  const espm::CombineBrowser* br = nullptr;
  SrpNavLimits lim;
  bool indexed = false;
  std::unordered_map<uint64_t, std::vector<RecRef>> index;
  std::unordered_map<uint32_t, uint64_t> cellOfMesh;
  std::unordered_set<uint32_t> exteriorWorlds;
  std::unordered_map<uint64_t, Cell> cells;
  std::unordered_map<uint32_t, uint32_t> meshByFormId; // formId -> slot
  std::deque<Mesh> meshes; // deque: referências estáveis ao crescer
  std::vector<uint32_t> freeSlots;
  std::unordered_map<uint32_t, World> worlds;
  std::vector<SrpNavAnchor> anchors;
  std::vector<Box> boxes;
  uint32_t nextBoxId = 1;
  std::unordered_set<uint32_t> closedDoors;
  uint64_t clock = 0;
  uint64_t totTris = 0, totVerts = 0, totBytes = 0, liveMeshes = 0;
  uint64_t totBlocked = 0, totDoorTris = 0;
  SrpNavStats st;

  // orçamento
  SrpNavBudgetState bud;
  double lastRefill = -1;
  double testNow = -1;
  std::chrono::steady_clock::time_point t0Clock =
    std::chrono::steady_clock::now();

  static uint32_t Id(uint32_t slot, uint32_t local)
  {
    return (slot << 16) | local;
  }
  const Tri& T(uint32_t t) const { return meshes[t >> 16].tris[t & 0xffff]; }
  Tri& T(uint32_t t) { return meshes[t >> 16].tris[t & 0xffff]; }
  const V3& Vt(uint32_t t, int k) const
  {
    const Mesh& m = meshes[t >> 16];
    return m.verts[m.tris[t & 0xffff].v[k]];
  }

  void EnsureIndex()
  {
    if (indexed)
      return;
    indexed = true;
    st.indexed = true;
    if (!br)
      return;
    const auto t0 = std::chrono::steady_clock::now();
    const auto perFile = br->GetRecordsByType("NAVM");
    std::unordered_set<uint32_t> seen;
    for (size_t i = perFile.size(); i-- > 0;) {
      const espm::BrowserInfo info(br, uint8_t(i));
      for (const auto* rec : *perFile[i]) {
        const uint32_t formId = info.ToGlobalId(rec->GetId());
        if (!seen.insert(formId).second)
          continue; // o último arquivo da ordem vence
        if (rec->GetFlags() & espm::RecordFlags::Deleted)
          continue;
        try {
          bool ok = false;
          uint64_t key = 0;
          uint32_t world = 0;
          ForNvnm(rec, [&](const char* d, uint32_t size) {
            if (ReadAt<uint32_t>(d, size, 0) != 12)
              return; // versão do Skyrim
            const uint32_t rawWorld = ReadAt<uint32_t>(d, size, 8);
            if (rawWorld) {
              world = info.ToGlobalId(rawWorld);
              key = CellKey(world, ReadAt<int16_t>(d, size, 14),
                            ReadAt<int16_t>(d, size, 12));
            } else {
              key =
                CellKey(info.ToGlobalId(ReadAt<uint32_t>(d, size, 12)), 0, 0);
            }
            ok = true;
          });
          if (!ok) {
            ++st.badMeshes;
            continue;
          }
          if (world)
            exteriorWorlds.insert(world);
          index[key].push_back({ rec, uint8_t(i), formId });
          cellOfMesh[formId] = key;
          ++st.indexedMeshes;
        } catch (const std::exception&) {
          ++st.badMeshes;
        }
      }
    }
    st.indexedCells = uint32_t(index.size());
    st.indexMs = MsSince(t0);
  }

  bool IsExterior(uint32_t world)
  {
    auto w = worlds.find(world);
    if (w != worlds.end())
      return w->second.exterior;
    return exteriorWorlds.count(world) > 0;
  }

  // ---------- bloqueios ----------
  static bool Overlap2(const V3& amn, const V3& amx, const V3& bmn,
                       const V3& bmx)
  {
    return amn[0] <= bmx[0] && amx[0] >= bmn[0] && amn[1] <= bmx[1] &&
      amx[1] >= bmn[1];
  }

  // Triângulo "sob" a caixa: altura dele na faixa da caixa (com folga de
  // 128 u para baixo) e o centro dele dentro da caixa, ou o centro da caixa
  // dentro dele (objeto pequeno sobre triângulo grande).
  bool TriUnderBox(const Mesh& m, const Tri& t, const Box& b) const
  {
    const V3& a = m.verts[t.v[0]];
    const V3& c = m.verts[t.v[1]];
    const V3& d = m.verts[t.v[2]];
    const float zmin = std::min({ a[2], c[2], d[2] });
    const float zmax = std::max({ a[2], c[2], d[2] });
    if (zmax < b.mn[2] - 128.f || zmin > b.mx[2])
      return false;
    const float cx = (a[0] + c[0] + d[0]) / 3.f;
    const float cy = (a[1] + c[1] + d[1]) / 3.f;
    if (cx >= b.mn[0] && cx <= b.mx[0] && cy >= b.mn[1] && cy <= b.mx[1])
      return true;
    const float px = (b.mn[0] + b.mx[0]) / 2.f;
    const float py = (b.mn[1] + b.mx[1]) / 2.f;
    const float area =
      Cross2(c[0] - a[0], c[1] - a[1], d[0] - a[0], d[1] - a[1]);
    if (std::fabs(area) < 1e-3f)
      return false;
    const float u = Cross2(c[0] - px, c[1] - py, d[0] - px, d[1] - py) / area;
    const float v = Cross2(d[0] - px, d[1] - py, a[0] - px, a[1] - py) / area;
    return u >= 0 && v >= 0 && 1.f - u - v >= 0;
  }

  void SetBlk(Mesh& m, Tri& t, uint8_t value)
  {
    if (bool(t.blk) != bool(value)) {
      if (value) {
        ++m.blocked;
        ++totBlocked;
      } else {
        --m.blocked;
        --totBlocked;
      }
    }
    t.blk = value;
  }

  bool BoxBlocks(const Mesh& m, const Tri& t) const
  {
    for (const auto& b : boxes)
      if (b.world == m.world && Overlap2(m.bmin, m.bmax, b.mn, b.mx) &&
          TriUnderBox(m, t, b))
        return true;
    return false;
  }

  bool DoorClosedOn(const Mesh& m, uint32_t local) const
  {
    for (const auto& d : m.doors)
      if (d.tri == local && closedDoors.count(d.doorRef))
        return true;
    return false;
  }

  // ---------- carga / descarga ----------
  // Devolve o slot, ou -1 (malha inválida ou sem slot).
  int64_t AddMeshInternal(uint32_t world, bool exterior, uint64_t cellKey,
                          uint32_t formId, const std::vector<V3>& v,
                          const std::vector<RawTri>& t,
                          const std::vector<RawLink>& l,
                          const std::vector<RawDoor>& d)
  {
    if (t.size() > kMaxLocal || v.size() > 65535)
      return -1;
    for (const auto& tri : t) {
      for (int k = 0; k < 3; ++k) {
        if (tri.v[k] < 0 || size_t(tri.v[k]) >= v.size())
          return -1;
        // vértice absurdo (há NAVM com 0xCCCCCCCC no Skyrim.esm): malha ruim
        for (float c : v[size_t(tri.v[k])])
          if (!std::isfinite(c) || std::fabs(c) > 4e6f)
            return -1;
        const bool linked = tri.flags & (1 << k);
        if (linked ? (tri.edge[k] < 0 || size_t(tri.edge[k]) >= l.size())
                   : (tri.edge[k] < -1 || tri.edge[k] >= int(t.size())))
          return -1;
      }
    }
    uint32_t slot;
    if (!freeSlots.empty()) {
      slot = freeSlots.back();
      freeSlots.pop_back();
    } else {
      if (meshes.size() >= kMaxSlots)
        return -1;
      slot = uint32_t(meshes.size());
      meshes.emplace_back();
    }
    Mesh& m = meshes[slot];
    m = Mesh{};
    m.live = true;
    m.formId = formId;
    m.world = world;
    m.cell = cellKey;
    m.lastUse = clock;
    m.verts = v;
    m.links = l;
    for (const auto& door : d)
      if (door.tri < t.size())
        m.doors.push_back(door);
    m.tris.reserve(t.size());
    for (const auto& raw : t) {
      Tri tri{};
      tri.flags = raw.flags;
      for (int k = 0; k < 3; ++k) {
        tri.v[k] = uint16_t(raw.v[k]);
        if (raw.flags & (1 << k))
          tri.nb[k] = -(int32_t(raw.edge[k]) + 2);
        else
          tri.nb[k] = raw.edge[k] >= 0 ? int32_t(raw.edge[k]) : -1;
      }
      m.tris.push_back(tri);
    }
    // caixa só dos vértices usados por triângulos
    bool first = true;
    for (const auto& tri : t)
      for (int k = 0; k < 3; ++k) {
        const V3& p = v[size_t(tri.v[k])];
        if (first) {
          m.bmin = m.bmax = p;
          first = false;
        }
        for (int c = 0; c < 3; ++c) {
          m.bmin[c] = std::min(m.bmin[c], p[c]);
          m.bmax[c] = std::max(m.bmax[c], p[c]);
        }
      }
    World& w = worlds[world];
    w.exterior = exterior;
    for (uint32_t i = 0; i < m.tris.size(); ++i) {
      const Tri& tri = m.tris[i];
      float x0 = v[tri.v[0]][0], x1 = x0, y0 = v[tri.v[0]][1], y1 = y0;
      for (int k = 1; k < 3; ++k) {
        x0 = std::min(x0, v[tri.v[k]][0]);
        x1 = std::max(x1, v[tri.v[k]][0]);
        y0 = std::min(y0, v[tri.v[k]][1]);
        y1 = std::max(y1, v[tri.v[k]][1]);
      }
      for (int32_t bx = BucketOf(x0); bx <= BucketOf(x1); ++bx)
        for (int32_t by = BucketOf(y0); by <= BucketOf(y1); ++by) {
          const uint64_t key = BucketKey(bx, by);
          w.buckets[key].push_back(Id(slot, i));
          m.bucketKeys.push_back(key);
          ++m.bucketEntries;
        }
    }
    std::sort(m.bucketKeys.begin(), m.bucketKeys.end());
    m.bucketKeys.erase(std::unique(m.bucketKeys.begin(), m.bucketKeys.end()),
                       m.bucketKeys.end());
    m.bucketKeys.shrink_to_fit();
    m.doors.shrink_to_fit();

    // bloqueios que já existiam
    for (uint32_t i = 0; i < m.tris.size(); ++i) {
      uint8_t blk = 0;
      if (!boxes.empty() && BoxBlocks(m, m.tris[i]))
        blk |= kBlkBox;
      if (!closedDoors.empty() && DoorClosedOn(m, i))
        blk |= kBlkDoor;
      SetBlk(m, m.tris[i], blk);
    }
    m.doorTris = uint32_t(m.doors.size());
    totDoorTris += m.doorTris;

    m.bytes = sizeof(Mesh) + 64 + m.verts.capacity() * sizeof(V3) +
      m.tris.capacity() * sizeof(Tri) + m.links.capacity() * sizeof(RawLink) +
      m.doors.capacity() * sizeof(RawDoor) +
      m.bucketKeys.capacity() * (sizeof(uint64_t) + 16) +
      uint64_t(m.bucketEntries) * sizeof(uint32_t);
    totTris += m.tris.size();
    totVerts += m.verts.size();
    totBytes += m.bytes;
    ++liveMeshes;
    meshByFormId[formId] = slot;
    return slot;
  }

  void UnloadMesh(uint32_t slot)
  {
    Mesh& m = meshes[slot];
    if (!m.live)
      return;
    auto w = worlds.find(m.world);
    if (w != worlds.end()) {
      for (uint64_t key : m.bucketKeys) {
        auto b = w->second.buckets.find(key);
        if (b == w->second.buckets.end())
          continue;
        auto& vec = b->second;
        vec.erase(
          std::remove_if(vec.begin(), vec.end(),
                         [&](uint32_t id) { return (id >> 16) == slot; }),
          vec.end());
        if (vec.empty())
          w->second.buckets.erase(b);
      }
    }
    auto f = meshByFormId.find(m.formId);
    if (f != meshByFormId.end() && f->second == slot)
      meshByFormId.erase(f);
    totTris -= m.tris.size();
    totVerts -= m.verts.size();
    totBytes -= m.bytes;
    totBlocked -= m.blocked;
    totDoorTris -= m.doorTris;
    --liveMeshes;
    st.unloadedTriangles += m.tris.size();
    m = Mesh{}; // solta a memória
    freeSlots.push_back(slot);
  }

  void UnloadCell(uint64_t key)
  {
    auto c = cells.find(key);
    if (c == cells.end())
      return;
    for (uint32_t s : c->second.slots)
      UnloadMesh(s);
    cells.erase(c);
    ++st.unloadedCells;
  }

  bool OverHard() const
  {
    return totTris >= lim.maxTriangles || totBytes >= lim.maxBytes;
  }

  // false = teto (a célula fica para depois)
  bool LoadCell(uint64_t key)
  {
    auto c = cells.find(key);
    if (c != cells.end()) {
      c->second.lastUse = clock;
      return true;
    }
    EnsureIndex();
    auto it = index.find(key);
    if (it == index.end())
      return true; // célula sem navmesh: nada a guardar
    if (OverHard()) {
      ++st.budgetHits;
      return false;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const uint32_t world = uint32_t(key >> 32);
    const bool exterior = exteriorWorlds.count(world) > 0;
    std::vector<uint32_t> slots;
    for (const auto& r : it->second) {
      if (meshByFormId.count(r.formId))
        continue;
      const espm::BrowserInfo info(br, r.fileIdx);
      std::vector<V3> v;
      std::vector<RawTri> t;
      std::vector<RawLink> l;
      std::vector<RawDoor> d;
      try {
        ForNvnm(r.rec, [&](const char* data, uint32_t size) {
          uint64_t p = 16;
          const int32_t nv = ReadAt<int32_t>(data, size, p);
          p += 4;
          if (nv < 0 || uint64_t(nv) * 12 > size)
            throw std::runtime_error("navmesh: bad vertex count");
          v.resize(size_t(nv));
          for (auto& x : v) {
            for (int k = 0; k < 3; ++k)
              x[k] = ReadAt<float>(data, size, p + 4 * k);
            p += 12;
          }
          const int32_t nt = ReadAt<int32_t>(data, size, p);
          p += 4;
          if (nt < 0 || uint64_t(nt) * 16 > size)
            throw std::runtime_error("navmesh: bad triangle count");
          t.resize(size_t(nt));
          for (auto& x : t) {
            for (int k = 0; k < 3; ++k) {
              x.v[k] = ReadAt<int16_t>(data, size, p + 2 * k);
              x.edge[k] = ReadAt<int16_t>(data, size, p + 6 + 2 * k);
            }
            x.flags = ReadAt<uint16_t>(data, size, p + 12);
            p += 16;
          }
          const int32_t ne = ReadAt<int32_t>(data, size, p);
          p += 4;
          if (ne < 0 || uint64_t(ne) * 10 > size)
            throw std::runtime_error("navmesh: bad link count");
          l.resize(size_t(ne));
          for (auto& x : l) {
            x.meshFormId =
              info.ToGlobalId(ReadAt<uint32_t>(data, size, p + 4));
            x.tri = ReadAt<uint16_t>(data, size, p + 8);
            p += 10;
          }
          // portas: tri (u16), desconhecido (u32), REFR da porta (u32)
          const int32_t nd = ReadAt<int32_t>(data, size, p);
          p += 4;
          if (nd < 0 || uint64_t(nd) * 10 > size)
            throw std::runtime_error("navmesh: bad door count");
          d.resize(size_t(nd));
          for (auto& x : d) {
            x.tri = ReadAt<uint16_t>(data, size, p);
            x.doorRef = info.ToGlobalId(ReadAt<uint32_t>(data, size, p + 6));
            p += 10;
          }
        });
      } catch (const std::exception&) {
        ++st.badMeshes;
        continue;
      }
      const int64_t slot =
        AddMeshInternal(world, exterior, key, r.formId, v, t, l, d);
      if (slot < 0)
        ++st.badMeshes;
      else
        slots.push_back(uint32_t(slot));
    }
    Cell& cell = cells[key];
    cell.slots = std::move(slots);
    cell.lastUse = clock;
    ++st.loadedCellsTotal;
    st.loadMs += MsSince(t0);
    return true;
  }

  // Passou do teto: descarrega as células usadas há mais tempo, menos as
  // protegidas (perto de âncora), até ficar abaixo de lowWater.
  uint32_t Maintain()
  {
    const double hiT = double(lim.maxTriangles) * lim.highWater;
    const double hiB = double(lim.maxBytes) * lim.highWater;
    if (double(totTris) <= hiT && double(totBytes) <= hiB)
      return 0;
    const auto t0 = std::chrono::steady_clock::now();
    std::unordered_set<uint64_t> keep;
    const int r = std::max(0, lim.keepRadiusCells);
    for (const auto& a : anchors) {
      if (exteriorWorlds.count(a.worldOrCell) ||
          (worlds.count(a.worldOrCell) && worlds[a.worldOrCell].exterior)) {
        const int16_t cx = CellOf(a.x), cy = CellOf(a.y);
        for (int dx = -r; dx <= r; ++dx)
          for (int dy = -r; dy <= r; ++dy)
            keep.insert(
              CellKey(a.worldOrCell, int16_t(cx + dx), int16_t(cy + dy)));
      } else {
        keep.insert(CellKey(a.worldOrCell, 0, 0));
      }
    }
    std::vector<std::pair<uint64_t, uint64_t>> cand; // (uso, célula)
    uint32_t protectedLoaded = 0;
    for (const auto& [key, cell] : cells) {
      if (keep.count(key)) {
        ++protectedLoaded;
        continue;
      }
      uint64_t use = cell.lastUse;
      for (uint32_t s : cell.slots)
        use = std::max(use, meshes[s].lastUse);
      cand.push_back({ use, key });
    }
    std::sort(cand.begin(), cand.end());
    const double loT = double(lim.maxTriangles) * lim.lowWater;
    const double loB = double(lim.maxBytes) * lim.lowWater;
    uint32_t n = 0;
    for (const auto& [use, key] : cand) {
      if (double(totTris) <= loT && double(totBytes) <= loB)
        break;
      UnloadCell(key);
      ++n;
    }
    ++st.unloadPasses;
    st.protectedCells = protectedLoaded;
    st.unloadMs += MsSince(t0);
    return n;
  }

  void EnsureAround(uint32_t world, float x, float y, int radiusCells)
  {
    EnsureIndex();
    if (!IsExterior(world)) {
      LoadCell(CellKey(world, 0, 0));
      return;
    }
    const int16_t cx = CellOf(x), cy = CellOf(y);
    for (int dx = -radiusCells; dx <= radiusCells; ++dx)
      for (int dy = -radiusCells; dy <= radiusCells; ++dy)
        LoadCell(CellKey(world, int16_t(cx + dx), int16_t(cy + dy)));
  }

  const std::vector<uint32_t>* Bucket(uint32_t world, int32_t bx, int32_t by)
  {
    auto w = worlds.find(world);
    if (w == worlds.end())
      return nullptr;
    auto b = w->second.buckets.find(BucketKey(bx, by));
    return b == w->second.buckets.end() ? nullptr : &b->second;
  }

  // Coordenadas baricêntricas de (x, y) no triângulo (no plano).
  bool Bary(uint32_t t, float x, float y, float& u, float& v, float& w)
  {
    const V3& a = Vt(t, 0);
    const V3& b = Vt(t, 1);
    const V3& c = Vt(t, 2);
    const float area =
      Cross2(b[0] - a[0], b[1] - a[1], c[0] - a[0], c[1] - a[1]);
    if (std::fabs(area) < 1e-3f)
      return false;
    u = Cross2(b[0] - x, b[1] - y, c[0] - x, c[1] - y) / area;
    v = Cross2(c[0] - x, c[1] - y, a[0] - x, a[1] - y) / area;
    w = 1.f - u - v;
    return true;
  }

  float ZAt(uint32_t t, float u, float v, float w)
  {
    return u * Vt(t, 0)[2] + v * Vt(t, 1)[2] + w * Vt(t, 2)[2];
  }

  std::optional<SrpNavZResult> Locate(uint32_t world, float x, float y,
                                      float zHint, float maxDz)
  {
    const auto* b = Bucket(world, BucketOf(x), BucketOf(y));
    if (!b)
      return std::nullopt;
    constexpr float kEps = -1e-4f;
    std::optional<SrpNavZResult> best;
    float bestDz = maxDz;
    for (uint32_t t : *b) {
      float u, v, w;
      if (!Bary(t, x, y, u, v, w) || u < kEps || v < kEps || w < kEps)
        continue;
      const float z = ZAt(t, u, v, w);
      const float dz = std::fabs(z - zHint);
      if (dz <= bestDz) {
        bestDz = dz;
        best = SrpNavZResult{ z, t };
      }
    }
    if (best)
      meshes[best->tri >> 16].lastUse = clock;
    return best;
  }

  // Ponto do triângulo mais perto de (x, y) no plano, com a altura dele.
  V3 ClosestOnTri(uint32_t t, float x, float y)
  {
    float u, v, w;
    if (Bary(t, x, y, u, v, w) && u >= 0 && v >= 0 && w >= 0)
      return { x, y, ZAt(t, u, v, w) };
    V3 best{ 0, 0, 0 };
    float bestD = std::numeric_limits<float>::max();
    for (int k = 0; k < 3; ++k) {
      const V3& a = Vt(t, k);
      const V3& b = Vt(t, (k + 1) % 3);
      const float ex = b[0] - a[0], ey = b[1] - a[1];
      const float len2 = ex * ex + ey * ey;
      float s = len2 > 0 ? ((x - a[0]) * ex + (y - a[1]) * ey) / len2 : 0.f;
      s = std::clamp(s, 0.f, 1.f);
      const V3 q{ a[0] + ex * s, a[1] + ey * s, a[2] + (b[2] - a[2]) * s };
      const float d = (q[0] - x) * (q[0] - x) + (q[1] - y) * (q[1] - y);
      if (d < bestD) {
        bestD = d;
        best = q;
      }
    }
    return best;
  }

  std::optional<Hit> NearestHit(uint32_t world, const V3& p, float radius)
  {
    if (IsExterior(world)) {
      for (int16_t cx = CellOf(p[0] - radius); cx <= CellOf(p[0] + radius);
           ++cx)
        for (int16_t cy = CellOf(p[1] - radius); cy <= CellOf(p[1] + radius);
             ++cy)
          LoadCell(CellKey(world, cx, cy));
    } else {
      LoadCell(CellKey(world, 0, 0));
    }
    std::unordered_set<uint32_t> seen;
    std::optional<Hit> best;
    float bestScore = std::numeric_limits<float>::max();
    for (int32_t bx = BucketOf(p[0] - radius); bx <= BucketOf(p[0] + radius);
         ++bx)
      for (int32_t by = BucketOf(p[1] - radius); by <= BucketOf(p[1] + radius);
           ++by) {
        const auto* b = Bucket(world, bx, by);
        if (!b)
          continue;
        for (uint32_t t : *b) {
          if (!seen.insert(t).second)
            continue;
          const V3 q = ClosestOnTri(t, p[0], p[1]);
          const float d2 =
            (q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]);
          if (d2 > radius * radius)
            continue;
          const float dz = q[2] - p[2];
          const float score = d2 + dz * dz;
          if (score < bestScore) {
            bestScore = score;
            best = Hit{ q, t };
          }
        }
      }
    return best;
  }

  // Vizinho do triângulo t pela aresta k (carrega a célula do vizinho de
  // outro navmesh, se ainda houver carga sobrando nesta busca).
  int64_t Neighbor(uint32_t t, int k, int& loadsLeft)
  {
    const uint32_t slot = t >> 16;
    const int32_t nb = T(t).nb[k];
    if (nb >= 0)
      return Id(slot, uint32_t(nb));
    if (nb == -1)
      return -1;
    // cópia: LoadCell pode criar malhas (o deque não move, mas fica claro)
    const RawLink l = meshes[slot].links[size_t(-(nb + 2))];
    auto m = meshByFormId.find(l.meshFormId);
    if (m == meshByFormId.end()) {
      auto c = cellOfMesh.find(l.meshFormId);
      if (c == cellOfMesh.end())
        return -1;
      if (loadsLeft <= 0 || cells.count(c->second))
        return -1;
      --loadsLeft;
      LoadCell(c->second);
      m = meshByFormId.find(l.meshFormId);
      if (m == meshByFormId.end())
        return -1;
    }
    const Mesh& mesh = meshes[m->second];
    if (l.tri >= mesh.tris.size())
      return -1;
    return Id(m->second, l.tri);
  }

  SrpNavPathResult FindPath(uint32_t world, const V3& from, const V3& to,
                            uint32_t maxExpand, bool avoidWater)
  {
    ++st.pathCalls;
    SrpNavPathResult res;
    EnsureAround(world, from[0], from[1], 1);
    EnsureAround(world, to[0], to[1], 1);

    V3 sp;
    uint32_t stri;
    if (auto s = Locate(world, from[0], from[1], from[2], 400.f)) {
      sp = { from[0], from[1], s->z };
      stri = s->tri;
    } else if (auto n = NearestHit(world, from, 256.f)) {
      sp = n->p;
      stri = n->tri;
    } else {
      return res;
    }
    res.found = true;
    if (avoidWater && (T(stri).flags & kFlagWater))
      avoidWater = false; // já está na água: deixa sair pelo caminho normal

    V3 gp = to;
    uint32_t gtri = kNoTri;
    if (auto g = Locate(world, to[0], to[1], to[2], 200.f)) {
      gp = { to[0], to[1], g->z };
      gtri = g->tri;
      res.goalOnMesh = true;
    } else if (auto n = NearestHit(world, to, 1024.f)) {
      gp = n->p;
      gtri = n->tri;
    }
    if (gtri != kNoTri && T(gtri).blk && gtri != stri) {
      res.goalBlocked = true; // dentro de casa/objeto: vai até o mais perto
      gtri = kNoTri;
    }
    if (avoidWater && gtri != kNoTri && (T(gtri).flags & kFlagWater) &&
        gtri != stri) {
      res.goalWater = true; // destino na água: vai até a margem mais perto
      gtri = kNoTri;
    }

    if (stri == gtri) {
      res.complete = true;
      res.points = { sp, gp };
      return res;
    }

    struct Node
    {
      float g = 0;
      uint32_t parent = kNoTri;
      int8_t edge = -1;
      bool closed = false;
      V3 pos{ 0, 0, 0 };
    };
    std::unordered_map<uint32_t, Node> nodes;
    using QE = std::pair<float, uint32_t>;
    std::priority_queue<QE, std::vector<QE>, std::greater<QE>> open;
    nodes[stri] = Node{ 0.f, kNoTri, -1, false, sp };
    open.push({ Dist3(sp, gp), stri });
    uint32_t best = stri;
    float bestH = Dist3(sp, gp);
    bool reached = false;
    int loadsLeft = 16;
    uint32_t expanded = 0;
    uint32_t lastSlot = kNoTri;
    while (!open.empty() && expanded < maxExpand) {
      const uint32_t cur = open.top().second;
      open.pop();
      Node& n = nodes[cur];
      if (n.closed)
        continue;
      n.closed = true;
      ++expanded;
      if ((cur >> 16) != lastSlot) {
        lastSlot = cur >> 16;
        meshes[lastSlot].lastUse = clock;
      }
      const float h = Dist3(n.pos, gp);
      if (h < bestH) {
        bestH = h;
        best = cur;
      }
      if (cur == gtri) {
        best = cur;
        reached = true;
        break;
      }
      const float curG = n.g;
      const V3 curPos = n.pos;
      for (int k = 0; k < 3; ++k) {
        const int64_t nb = Neighbor(cur, k, loadsLeft);
        if (nb < 0)
          continue;
        const Tri& nt = T(uint32_t(nb));
        if (nt.blk)
          continue; // objeto do SRP ou porta fechada
        if (avoidWater && (nt.flags & kFlagWater))
          continue; // fundo de rio/lago
        const V3& a = Vt(cur, k);
        const V3& b = Vt(cur, (k + 1) % 3);
        const V3 mid{ (a[0] + b[0]) / 2, (a[1] + b[1]) / 2,
                      (a[2] + b[2]) / 2 };
        const float mult = (nt.flags & kFlagWater) ? 3.f : 1.f;
        const float ng = curG + Dist3(curPos, mid) * mult;
        auto it = nodes.find(uint32_t(nb));
        if (it != nodes.end() && (it->second.closed || it->second.g <= ng))
          continue;
        nodes[uint32_t(nb)] = Node{ ng, cur, int8_t(k), false, mid };
        open.push({ ng + Dist3(mid, gp), uint32_t(nb) });
      }
    }
    res.expanded = expanded;
    st.pathExpanded += expanded;
    res.complete = reached;
    const V3 ep = reached ? gp : ClosestOnTri(best, gp[0], gp[1]);

    // corredor de triângulos -> portais (esquerda/direita de quem atravessa)
    std::vector<std::pair<uint32_t, int8_t>> chain; // (pai, aresta do pai)
    for (uint32_t t = best; nodes[t].parent != kNoTri; t = nodes[t].parent)
      chain.push_back({ nodes[t].parent, nodes[t].edge });
    std::reverse(chain.begin(), chain.end());
    std::vector<std::pair<V3, V3>> portals; // (esquerda, direita)
    portals.push_back({ sp, sp });
    for (const auto& [p, k] : chain) {
      const V3& v0 = Vt(p, 0);
      const V3& v1 = Vt(p, 1);
      const V3& v2 = Vt(p, 2);
      const bool ccw =
        Cross2(v1[0] - v0[0], v1[1] - v0[1], v2[0] - v0[0], v2[1] - v0[1]) > 0;
      const V3& a = Vt(p, k);
      const V3& b = Vt(p, (k + 1) % 3);
      portals.push_back(ccw ? std::make_pair(b, a) : std::make_pair(a, b));
    }
    portals.push_back({ ep, ep });

    // puxar o fio (funnel)
    std::vector<V3> pts{ sp };
    V3 apex = portals[0].first, left = portals[0].first,
       right = portals[0].second;
    size_t apexIdx = 0, leftIdx = 0, rightIdx = 0;
    for (size_t i = 1; i < portals.size(); ++i) {
      const V3& L = portals[i].first;
      const V3& R = portals[i].second;
      if (TriArea2(apex, right, R) <= 0.f) {
        if (VEqual(apex, right) || TriArea2(apex, left, R) > 0.f) {
          right = R;
          rightIdx = i;
        } else {
          pts.push_back(left);
          apex = left;
          apexIdx = leftIdx;
          right = left = apex;
          rightIdx = leftIdx = apexIdx;
          i = apexIdx;
          continue;
        }
      }
      if (TriArea2(apex, left, L) >= 0.f) {
        if (VEqual(apex, left) || TriArea2(apex, right, L) < 0.f) {
          left = L;
          leftIdx = i;
        } else {
          pts.push_back(right);
          apex = right;
          apexIdx = rightIdx;
          left = right = apex;
          leftIdx = rightIdx = apexIdx;
          i = apexIdx;
          continue;
        }
      }
    }
    pts.push_back(ep);
    for (const auto& q : pts)
      if (res.points.empty() || !VEqual(res.points.back(), q))
        res.points.push_back(q);
    if (res.points.size() == 1)
      res.points.push_back(res.points[0]);
    return res;
  }

  // ---------- orçamento ----------
  double NowMs() const
  {
    if (testNow >= 0)
      return testNow;
    return MsSince(t0Clock);
  }

  void Refill()
  {
    const double now = NowMs();
    if (lastRefill < 0) {
      lastRefill = now;
      bud.leftExpand = bud.cfg.expandPerSec * bud.cfg.burstSec;
      bud.leftMs = bud.cfg.msPerSec * bud.cfg.burstSec;
      return;
    }
    const double dt = std::max(0.0, now - lastRefill) / 1000.0;
    lastRefill = now;
    bud.leftExpand = std::min(bud.cfg.expandPerSec * bud.cfg.burstSec,
                              bud.leftExpand + bud.cfg.expandPerSec * dt);
    bud.leftMs = std::min(bud.cfg.msPerSec * bud.cfg.burstSec,
                          bud.leftMs + bud.cfg.msPerSec * dt);
  }

  void Spend(double ms, uint32_t expanded)
  {
    Refill();
    bud.leftMs -= ms;
    bud.leftExpand -= expanded;
    bud.usedMsTotal += ms;
    bud.usedExpandTotal += expanded;
  }

  // começo de cada pergunta pública
  void Begin()
  {
    ++clock;
    Maintain();
  }
};

SrpNavMesh::SrpNavMesh(const espm::CombineBrowser* browser,
                       uint32_t maxTriangles)
  : pImpl(new Impl)
{
  pImpl->br = browser;
  pImpl->lim.maxTriangles = maxTriangles;
}

SrpNavMesh::~SrpNavMesh() = default;

void SrpNavMesh::EnsureIndex()
{
  pImpl->EnsureIndex();
}

std::optional<SrpNavZResult> SrpNavMesh::NavZ(uint32_t worldOrCell, float x,
                                              float y, float zHint,
                                              float maxDz)
{
  const auto t0 = std::chrono::steady_clock::now();
  ++pImpl->st.zCalls;
  pImpl->Begin();
  pImpl->EnsureAround(worldOrCell, x, y, 1);
  auto r = pImpl->Locate(worldOrCell, x, y, zHint, maxDz);
  if (r) {
    r->flags = pImpl->T(r->tri).flags;
    r->water = (r->flags & kFlagWater) != 0;
  }
  pImpl->Spend(MsSince(t0), 0);
  return r;
}

std::optional<std::array<float, 3>> SrpNavMesh::Nearest(
  uint32_t worldOrCell, const std::array<float, 3>& p, float radius)
{
  const auto t0 = std::chrono::steady_clock::now();
  pImpl->Begin();
  pImpl->EnsureIndex();
  auto h = pImpl->NearestHit(worldOrCell, p, radius);
  pImpl->Spend(MsSince(t0), 0);
  if (!h)
    return std::nullopt;
  return h->p;
}

SrpNavPathResult SrpNavMesh::FindPath(uint32_t worldOrCell,
                                      const std::array<float, 3>& from,
                                      const std::array<float, 3>& to,
                                      uint32_t maxExpand, bool avoidWater)
{
  const auto t0 = std::chrono::steady_clock::now();
  auto& im = *pImpl;
  bool limited = false;
  if (im.bud.cfg.enforce) {
    im.Refill();
    if (im.bud.leftExpand < 1 || im.bud.leftMs <= 0) {
      ++im.bud.deniedPaths;
      SrpNavPathResult r;
      r.budgetLimited = true;
      return r;
    }
    if (double(maxExpand) > im.bud.leftExpand) {
      maxExpand = std::max<uint32_t>(1, uint32_t(im.bud.leftExpand));
      limited = true;
      ++im.bud.limitedPaths;
    }
  }
  im.Begin();
  auto r = im.FindPath(worldOrCell, from, to, maxExpand, avoidWater);
  r.budgetLimited = limited;
  im.Spend(MsSince(t0), r.expanded);
  return r;
}

SrpNavStats SrpNavMesh::GetStats() const
{
  const auto& im = *pImpl;
  SrpNavStats s = im.st;
  s.loadedCells = uint32_t(im.cells.size());
  s.loadedMeshes = uint32_t(im.liveMeshes);
  s.triangles = uint32_t(im.totTris);
  s.vertices = uint32_t(im.totVerts);
  s.maxTriangles = im.lim.maxTriangles;
  s.maxBytes = im.lim.maxBytes;
  uint64_t bytes = im.totBytes;
  for (const auto& [_, w] : im.worlds)
    bytes += w.buckets.size() * 48;
  s.bytes = bytes;
  s.anchors = uint32_t(im.anchors.size());
  s.blocks = uint32_t(im.boxes.size());
  s.blockedTriangles = uint32_t(im.totBlocked);
  s.closedDoors = uint32_t(im.closedDoors.size());
  s.doorTriangles = uint32_t(im.totDoorTris);
  return s;
}

void SrpNavMesh::SetLimits(const SrpNavLimits& limits)
{
  SrpNavLimits l = limits;
  l.lowWater = std::clamp(l.lowWater, 0.f, 1.f);
  l.highWater = std::clamp(l.highWater, l.lowWater, 1.f);
  l.keepRadiusCells = std::clamp(l.keepRadiusCells, 0, 8);
  pImpl->lim = l;
}

SrpNavLimits SrpNavMesh::GetLimits() const
{
  return pImpl->lim;
}

void SrpNavMesh::SetAnchors(const std::vector<SrpNavAnchor>& anchors)
{
  pImpl->anchors = anchors;
}

uint32_t SrpNavMesh::Maintain()
{
  return pImpl->Maintain();
}

bool SrpNavMesh::IsCellLoaded(uint32_t worldOrCell, int16_t gx,
                              int16_t gy) const
{
  return pImpl->cells.count(CellKey(worldOrCell, gx, gy)) > 0;
}

std::optional<std::pair<std::array<float, 3>, std::array<float, 3>>>
SrpNavMesh::CellBounds(uint32_t worldOrCell, int16_t gx, int16_t gy)
{
  auto& im = *pImpl;
  im.EnsureIndex();
  const uint64_t key = CellKey(worldOrCell, gx, gy);
  im.LoadCell(key);
  auto c = im.cells.find(key);
  if (c == im.cells.end() || c->second.slots.empty())
    return std::nullopt;
  V3 mn = im.meshes[c->second.slots[0]].bmin;
  V3 mx = im.meshes[c->second.slots[0]].bmax;
  for (uint32_t s : c->second.slots)
    for (int k = 0; k < 3; ++k) {
      mn[k] = std::min(mn[k], im.meshes[s].bmin[k]);
      mx[k] = std::max(mx[k], im.meshes[s].bmax[k]);
    }
  return std::make_pair(mn, mx);
}

std::vector<uint32_t> SrpNavMesh::DoorsInCell(uint32_t worldOrCell, int16_t gx,
                                              int16_t gy)
{
  auto& im = *pImpl;
  im.EnsureIndex();
  const uint64_t key = CellKey(worldOrCell, gx, gy);
  im.LoadCell(key);
  std::vector<uint32_t> out;
  auto c = im.cells.find(key);
  if (c == im.cells.end())
    return out;
  for (uint32_t s : c->second.slots)
    for (const auto& d : im.meshes[s].doors)
      out.push_back(d.doorRef);
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

uint32_t SrpNavMesh::Block(uint32_t worldOrCell,
                           const std::array<float, 3>& min,
                           const std::array<float, 3>& max)
{
  auto& im = *pImpl;
  Impl::Box b;
  b.id = im.nextBoxId++;
  b.world = worldOrCell;
  for (int k = 0; k < 3; ++k) {
    b.mn[k] = std::min(min[k], max[k]);
    b.mx[k] = std::max(min[k], max[k]);
  }
  im.boxes.push_back(b);
  for (auto& m : im.meshes) {
    if (!m.live || m.world != worldOrCell ||
        !Impl::Overlap2(m.bmin, m.bmax, b.mn, b.mx))
      continue;
    for (auto& t : m.tris)
      if (im.TriUnderBox(m, t, b))
        im.SetBlk(m, t, uint8_t(t.blk | kBlkBox));
  }
  return b.id;
}

bool SrpNavMesh::Unblock(uint32_t blockId)
{
  auto& im = *pImpl;
  auto it = std::find_if(im.boxes.begin(), im.boxes.end(),
                         [&](const Impl::Box& b) { return b.id == blockId; });
  if (it == im.boxes.end())
    return false;
  const Impl::Box b = *it;
  im.boxes.erase(it);
  for (auto& m : im.meshes) {
    if (!m.live || m.world != b.world ||
        !Impl::Overlap2(m.bmin, m.bmax, b.mn, b.mx))
      continue;
    for (auto& t : m.tris)
      if ((t.blk & kBlkBox) && !im.BoxBlocks(m, t))
        im.SetBlk(m, t, uint8_t(t.blk & ~kBlkBox));
  }
  return true;
}

uint32_t SrpNavMesh::SetDoorClosed(uint32_t doorRef, bool closed)
{
  auto& im = *pImpl;
  if (closed)
    im.closedDoors.insert(doorRef);
  else
    im.closedDoors.erase(doorRef);
  uint32_t changed = 0;
  for (auto& m : im.meshes) {
    if (!m.live)
      continue;
    for (const auto& d : m.doors) {
      if (d.doorRef != doorRef)
        continue;
      auto& t = m.tris[d.tri];
      const uint8_t want = im.DoorClosedOn(m, d.tri)
        ? uint8_t(t.blk | kBlkDoor)
        : uint8_t(t.blk & ~kBlkDoor);
      if (want != t.blk) {
        im.SetBlk(m, t, want);
        ++changed;
      }
    }
  }
  return changed;
}

void SrpNavMesh::SetBudget(const SrpNavBudgetConfig& cfg)
{
  auto& im = *pImpl;
  im.Refill();
  SrpNavBudgetConfig c = cfg;
  c.expandPerSec = std::clamp(c.expandPerSec, 1.0, 1e9);
  c.msPerSec = std::clamp(c.msPerSec, 0.01, 1000.0);
  c.burstSec = std::clamp(c.burstSec, 0.01, 10.0);
  im.bud.cfg = c;
  im.bud.leftExpand = std::min(im.bud.leftExpand, c.expandPerSec * c.burstSec);
  im.bud.leftMs = std::min(im.bud.leftMs, c.msPerSec * c.burstSec);
}

SrpNavBudgetState SrpNavMesh::GetBudget()
{
  pImpl->Refill();
  return pImpl->bud;
}

void SrpNavMesh::SetNowForTest(double ms)
{
  pImpl->testNow = ms;
}

void SrpNavMesh::AddMesh(uint32_t worldOrCell, bool exterior, int16_t gx,
                         int16_t gy, uint32_t formId,
                         const std::vector<std::array<float, 3>>& verts,
                         const std::vector<RawTri>& tris,
                         const std::vector<RawLink>& links,
                         const std::vector<RawDoor>& doors)
{
  auto& im = *pImpl;
  im.EnsureIndex();
  const uint64_t key =
    exterior ? CellKey(worldOrCell, gx, gy) : CellKey(worldOrCell, 0, 0);
  im.cellOfMesh[formId] = key;
  if (exterior)
    im.exteriorWorlds.insert(worldOrCell);
  const int64_t slot = im.AddMeshInternal(worldOrCell, exterior, key, formId,
                                          verts, tris, links, doors);
  if (slot < 0)
    throw std::runtime_error("SrpNavMesh::AddMesh: malha inválida");
  auto& cell = im.cells[key];
  cell.slots.push_back(uint32_t(slot));
  cell.lastUse = im.clock;
}
